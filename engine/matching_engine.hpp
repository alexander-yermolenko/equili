#pragma once

#include "commands.hpp"
#include "engine_state.hpp"
#include "events.hpp"
#include "ledger.hpp"
#include "order_book.hpp"
#include "trade.hpp"
#include "types.hpp"

#include <cstdint>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace equili
{
	class MatchingEngine
	{
	public:
		MatchingEngine() = default;
		explicit MatchingEngine(const EngineState&);

		void Apply(const Command&);
		const OrderBook* Book(MarketId) const;
		const Ledger& Balances() const;
		std::uint32_t OpenOrders(const Address&) const;
		std::vector<Event> TakeEvents();
		EngineState State() const;

	private:
		struct Market
		{
			MarketConfig config{};
			MarketStatus status{MarketStatus::Halted};
			OrderBook book{};
		};

		struct Expiry
		{
			Time at{};
			OrderId orderId{};
			MarketId marketId{};

			auto operator<=>(const Expiry&) const = default;
		};

		void Handle(const Init&);
		void Handle(const AddAsset&);
		void Handle(const AddMarket&);
		void Handle(const SetMarketStatus&);
		void Handle(const SetMarketFees&);
		void Handle(const Deposit&);
		void Handle(const ChainCancel&);
		void Handle(const ChainWithdrawal&);
		void Handle(const NewOrder&);
		void Handle(const CancelOrder&);
		void Handle(const CancelAll&);
		void Handle(const WithdrawRequest&);
		void Handle(const TimeAdvance&);
		void AdvanceTime(Time);
		void Reject(const NewOrder&, RejectReason);
		void Reject(const WithdrawRequest&, RejectReason);
		void AdminReject(CommandType, RejectReason);
		void Settle(const MarketConfig&, const Trade&);
		Expiry ExpiryOf(MarketId, const Order&) const;
		void Track(MarketId, const Order&);
		void Untrack(MarketId, const Order&);
		void Remove(Market&, const Order&, DoneReason);
		std::uint32_t RemoveAll(const Address&, MarketId, DoneReason);
		void CheckChainEvent(ChainEventId);
		void RememberHash(const Hash&, Time);
		void Emit(EventBody);
		void EmitChanges();

		Init config{};
		bool initialized{};
		std::uint64_t lastSeq{};
		Time now{};
		std::map<AssetId, Asset> assets{};
		std::map<MarketId, Market> markets{};
		std::set<Expiry> expiryQueue{};
		std::map<Address, std::uint32_t> openOrders{};
		std::map<Hash, Time> seenHashes{};
		std::set<std::pair<Time, Hash>> seenByExpiry{};
		Ledger ledger{};
		OrderId nextOrderId{1};
		TradeId nextTradeId{1};
		WithdrawalId nextWithdrawalId{1};
		ChainEventId lastChainEventId{};
		std::vector<Event> events{};
	};
}
