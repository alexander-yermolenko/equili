#include "snapshot.hpp"
#include "codec.hpp"
#include "engine_state.hpp"
#include "journal.hpp"
#include "ledger.hpp"
#include "order.hpp"
#include "types.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <utility>

namespace equili
{
	namespace
	{
		template <typename Key, typename Value>
		bool PutNext(std::map<Key, Value>& map, const Key& key, Value value) // keys must come in increasing order, so one state has exactly one snapshot
		{
			if (!map.empty() && !(map.rbegin()->first < key)) return false;
			map.emplace_hint(map.end(), key, std::move(value));
			return true;
		}

		Writer& operator<<(Writer& out, const Asset& asset)
		{
			return out << asset.id << asset.symbol << asset.decimals;
		}

		Reader& operator>>(Reader& in, Asset& asset)
		{
			return in >> asset.id >> asset.symbol >> asset.decimals;
		}

		Writer& operator<<(Writer& out, const Order& order)
		{
			return out << order.id << order.account << order.side << order.price << order.quantity << order.remaining << order.maxFeeBps << order.expiresAt << order.orderHash << order.clientOrderId;
		}

		Reader& operator>>(Reader& in, Order& order)
		{
			return in >> order.id >> order.account >> order.side >> order.price >> order.quantity >> order.remaining >> order.maxFeeBps >> order.expiresAt >> order.orderHash >> order.clientOrderId;
		}

		Writer& operator<<(Writer& out, const Balance& balance)
		{
			return out << balance.available << balance.locked;
		}

		Reader& operator>>(Reader& in, Balance& balance)
		{
			return in >> balance.available >> balance.locked;
		}

		Writer& operator<<(Writer& out, const MarketState& market) // unlike AddMarket, a snapshot holds the k the engine worked out
		{
			out << market.config << market.config.k << market.status << static_cast<std::uint32_t>(market.orders.size());
			for (const Order& order : market.orders) out << order;
			return out;
		}

		Reader& operator>>(Reader& in, MarketState& market)
		{
			std::uint32_t count{};
			in >> market.config >> market.config.k >> market.status >> count;
			for (std::uint32_t i{}; i < count && !in.Failed(); ++i) in >> market.orders.emplace_back();
			return in;
		}

				Writer& operator<<(Writer& out, const EngineState& state)
		{
			out << state.config << state.lastSeq << state.now << state.nextOrderId << state.nextTradeId << state.nextWithdrawalId << state.lastChainEventId;
			out << static_cast<std::uint32_t>(state.assets.size());
			for (const auto& [id, asset] : state.assets) out << asset;
			out << static_cast<std::uint32_t>(state.markets.size());
			for (const auto& [id, market] : state.markets) out << market;
			out << static_cast<std::uint32_t>(state.accounts.size());
			for (const auto& [account, balances] : state.accounts)
			{
				out << account << static_cast<std::uint32_t>(balances.size());
				for (const auto& [asset, balance] : balances) out << asset << balance;
			}
			out << static_cast<std::uint32_t>(state.seenHashes.size());
			for (const auto& [hash, expiresAt] : state.seenHashes) out << hash << expiresAt;
			return out;
		}

		Reader& operator>>(Reader& in, EngineState& state) // every count is checked against what's left as it's read: a failed read ends each loop at once
		{
			std::uint32_t count{};
			in >> state.config >> state.lastSeq >> state.now >> state.nextOrderId >> state.nextTradeId >> state.nextWithdrawalId >> state.lastChainEventId >> count;
			for (std::uint32_t i{}; i < count && !in.Failed(); ++i)
			{
				Asset asset{};
				in >> asset;
				if (!PutNext(state.assets, asset.id, asset)) in.Fail();
			}
			in >> count;
			for (std::uint32_t i{}; i < count && !in.Failed(); ++i)
			{
				MarketState market{};
				in >> market;
				const MarketId id{market.config.id};
				if (!PutNext(state.markets, id, std::move(market))) in.Fail();
			}
			in >> count;
			for (std::uint32_t i{}; i < count && !in.Failed(); ++i)
			{
				Address account{};
				std::uint32_t assets{};
				in >> account >> assets;
				std::map<AssetId, Balance> balances{};
				for (std::uint32_t j{}; j < assets && !in.Failed(); ++j)
				{
					AssetId asset{};
					Balance balance{};
					in >> asset >> balance;
					if (!PutNext(balances, asset, balance)) in.Fail();
				}
				if (!PutNext(state.accounts, account, std::move(balances))) in.Fail();
			}
			in >> count;
			for (std::uint32_t i{}; i < count && !in.Failed(); ++i)
			{
				Hash hash{};
				Time expiresAt{};
				in >> hash >> expiresAt;
				if (!PutNext(state.seenHashes, hash, expiresAt)) in.Fail();
			}
			return in;
		}
	}

	Bytes EncodeSnapshot(const EngineState& state)
	{
		Writer out{};
		out << state;
		const Bytes body{out.Take()};
		Bytes snapshot{SnapshotHeader.begin(), SnapshotHeader.end()};
		snapshot.insert(snapshot.end(), body.begin(), body.end());
		out << Crc32c(snapshot); // one checksum over everything before it, header included
		const Bytes check{out.Take()};
		snapshot.insert(snapshot.end(), check.begin(), check.end());
		return snapshot;
	}

	std::optional<EngineState> DecodeSnapshot(const std::span<const std::uint8_t> bytes)
	{
		if (bytes.size() < SnapshotHeader.size() + sizeof(std::uint32_t)) return std::nullopt;
		const std::span<const std::uint8_t> checked{bytes.first(bytes.size() - sizeof(std::uint32_t))};
		std::uint32_t check{};
		Reader trailer{bytes.last(sizeof(std::uint32_t))};
		trailer >> check;
		if (!std::ranges::equal(checked.first(SnapshotHeader.size()), SnapshotHeader) || Crc32c(checked) != check) return std::nullopt;
		Reader in{checked.subspan(SnapshotHeader.size())};
		EngineState state{};
		in >> state;
		if (in.Failed() || !in.AtEnd()) return std::nullopt;
		return state;
	}
}
