#include "codec.hpp"
#include "commands.hpp"
#include "types.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>

namespace equili
{
	namespace
	{
		template <typename Enum>
		Reader& ReadEnum(Reader& in, Enum& value, const Enum last)
		{
			std::uint8_t raw{};
			in >> raw;
			if (raw > std::to_underlying(last)) in.Fail();
			value = static_cast<Enum>(raw);
			return in;
		}

		Writer& operator<<(Writer& out, const MarketConfig& market)
		{
			return out << market.id << market.baseAsset << market.quoteAsset << market.lotSize << market.tickSize << market.minQuantity << market.maxQuantity << market.minPrice << market.maxPrice << market.takerFeeBps << market.makerFeeBps;
		}

		Reader& operator>>(Reader& in, MarketConfig& market)
		{
			return in >> market.id >> market.baseAsset >> market.quoteAsset >> market.lotSize >> market.tickSize >> market.minQuantity >> market.maxQuantity >> market.minPrice >> market.maxPrice >> market.takerFeeBps >> market.makerFeeBps;
		}

		Writer& operator<<(Writer& out, const Init& command)
		{
			return out << command.engineVersion << command.feeAccount << command.expiryMarginMs << command.maxOrderLifetimeMs << command.maxOpenOrders;
		}

		Reader& operator>>(Reader& in, Init& command)
		{
			return in >> command.engineVersion >> command.feeAccount >> command.expiryMarginMs >> command.maxOrderLifetimeMs >> command.maxOpenOrders;
		}

		Writer& operator<<(Writer& out, const AddAsset& command)
		{
			return out << command.assetId << command.symbol << command.decimals;
		}

		Reader& operator>>(Reader& in, AddAsset& command)
		{
			return in >> command.assetId >> command.symbol >> command.decimals;
		}

		Writer& operator<<(Writer& out, const AddMarket& command)
		{
			return out << command.market;
		}

		Reader& operator>>(Reader& in, AddMarket& command)
		{
			return in >> command.market;
		}

		Writer& operator<<(Writer& out, const SetMarketStatus& command)
		{
			return out << command.marketId << command.status;
		}

		Reader& operator>>(Reader& in, SetMarketStatus& command)
		{
			return in >> command.marketId >> command.status;
		}

		Writer& operator<<(Writer& out, const SetMarketFees& command)
		{
			return out << command.marketId << command.takerFeeBps << command.makerFeeBps;
		}

		Reader& operator>>(Reader& in, SetMarketFees& command)
		{
			return in >> command.marketId >> command.takerFeeBps >> command.makerFeeBps;
		}

		Writer& operator<<(Writer& out, const Deposit& command)
		{
			return out << command.chainEventId << command.account << command.asset << command.amount;
		}

		Reader& operator>>(Reader& in, Deposit& command)
		{
			return in >> command.chainEventId >> command.account >> command.asset >> command.amount;
		}

		Writer& operator<<(Writer& out, const ChainCancel& command)
		{
			return out << command.chainEventId << command.account << command.orderHash << command.expiresAt;
		}

		Reader& operator>>(Reader& in, ChainCancel& command)
		{
			return in >> command.chainEventId >> command.account >> command.orderHash >> command.expiresAt;
		}

		Writer& operator<<(Writer& out, const ChainWithdrawal& command)
		{
			return out << command.chainEventId << command.account << command.asset << command.amount;
		}

		Reader& operator>>(Reader& in, ChainWithdrawal& command)
		{
			return in >> command.chainEventId >> command.account >> command.asset >> command.amount;
		}

		Writer& operator<<(Writer& out, const NewOrder& command)
		{
			return out << command.account << command.marketId << command.side << command.timeInForce << command.price << command.quantity << command.maxFeeBps << command.expiresAt << command.orderHash << command.clientOrderId;
		}

		Reader& operator>>(Reader& in, NewOrder& command)
		{
			return in >> command.account >> command.marketId >> command.side >> command.timeInForce >> command.price >> command.quantity >> command.maxFeeBps >> command.expiresAt >> command.orderHash >> command.clientOrderId;
		}

		Writer& operator<<(Writer& out, const CancelOrder& command)
		{
			return out << command.account << command.orderId;
		}

		Reader& operator>>(Reader& in, CancelOrder& command)
		{
			return in >> command.account >> command.orderId;
		}

		Writer& operator<<(Writer& out, const CancelAll& command)
		{
			return out << command.account << command.marketId;
		}

		Reader& operator>>(Reader& in, CancelAll& command)
		{
			return in >> command.account >> command.marketId;
		}

		Writer& operator<<(Writer& out, const WithdrawRequest& command)
		{
			return out << command.account << command.asset << command.amount << command.requestId;
		}

		Reader& operator>>(Reader& in, WithdrawRequest& command)
		{
			return in >> command.account >> command.asset >> command.amount >> command.requestId;
		}

		Writer& operator<<(Writer& out, const TimeAdvance&)
		{
			return out;
		}

		Reader& operator>>(Reader& in, TimeAdvance&)
		{
			return in;
		}

		template <std::size_t index = 0>
		bool Emplace(CommandBody& body, const std::size_t type)
		{
			if constexpr (index < std::variant_size_v<CommandBody>)
			{
				if (type == index)
				{
					body.emplace<index>();
					return true;
				}
				return Emplace<index + 1>(body, type);
			}
			else
			{
				return false;
			}
		}
	}

		Writer& Writer::operator<<(const Address& address)
	{
		bytes.insert(bytes.end(), address.begin(), address.end());
		return *this;
	}

	Writer& Writer::operator<<(const Hash& hash)
	{
		bytes.insert(bytes.end(), hash.begin(), hash.end());
		return *this;
	}

	Writer& Writer::operator<<(const std::string& text)
	{
		*this << static_cast<std::uint32_t>(text.size());
		bytes.insert(bytes.end(), text.begin(), text.end());
		return *this;
	}

	Writer& Writer::operator<<(const Side side)
	{
		return *this << std::to_underlying(side);
	}

	Writer& Writer::operator<<(const TimeInForce timeInForce)
	{
		return *this << std::to_underlying(timeInForce);
	}

	Writer& Writer::operator<<(const MarketStatus status)
	{
		return *this << std::to_underlying(status);
	}

	Bytes Writer::Take()
	{
		return std::exchange(bytes, {});
	}

	Writer& Writer::Number(const Amount value, const std::size_t size)
	{
		for (std::size_t i{}; i < size; ++i) bytes.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
		return *this;
	}

	Reader::Reader(const std::span<const std::uint8_t> bytes) : data{bytes}
	{
	}

	Reader& Reader::operator>>(Address& address)
	{
		std::ranges::copy(Take(address.size()), address.begin());
		return *this;
	}

	Reader& Reader::operator>>(Hash& hash)
	{
		std::ranges::copy(Take(hash.size()), hash.begin());
		return *this;
	}

	Reader& Reader::operator>>(std::string& text)
	{
		std::uint32_t size{};
		*this >> size;
		const std::span<const std::uint8_t> part{Take(size)};
		text.assign(part.begin(), part.end());
		return *this;
	}

	Reader& Reader::operator>>(Side& side)
	{
		return ReadEnum(*this, side, Side::Sell);
	}

	Reader& Reader::operator>>(TimeInForce& timeInForce)
	{
		return ReadEnum(*this, timeInForce, TimeInForce::PostOnly);
	}

	Reader& Reader::operator>>(MarketStatus& status)
	{
		return ReadEnum(*this, status, MarketStatus::Halted);
	}

	void Reader::Fail()
	{
		failed = true;
	}

	bool Reader::Failed() const
	{
		return failed;
	}

	bool Reader::AtEnd() const
	{
		return position == data.size();
	}

	std::span<const std::uint8_t> Reader::Take(const std::size_t size)
	{
		if (failed || data.size() - position < size)
		{
			failed = true;
			return {};
		}
		const std::span<const std::uint8_t> part{data.subspan(position, size)};
		position += size;
		return part;
	}

	Amount Reader::Number(const std::size_t size)
	{
		Amount value{};
		const std::span<const std::uint8_t> part{Take(size)};
		for (std::size_t i{}; i < part.size(); ++i) value |= static_cast<Amount>(part[i]) << (8 * i);
		return value;
	}

	Bytes Encode(const Command& command)
	{
		Writer out{};
		out << command.seq << command.timestamp << static_cast<std::uint8_t>(command.body.index());
		std::visit([&](const auto& body) { out << body; }, command.body);
		return out.Take();
	}

	std::optional<Command> Decode(const std::span<const std::uint8_t> bytes)
	{
		Reader in{bytes};
		Command command{};
		std::uint8_t type{};
		in >> command.seq >> command.timestamp >> type;
		if (!Emplace(command.body, type)) in.Fail();
		std::visit([&](auto& body) { in >> body; }, command.body);
		if (in.Failed() || !in.AtEnd()) return std::nullopt;
		return command;
	}
}
