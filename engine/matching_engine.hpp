#pragma once

#include "events.hpp"
#include "ledger.hpp"
#include "order_book.hpp"
#include "trade.hpp"
#include "types.hpp"

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace equili
{
	struct EngineConfig
	{
		Address feeAccount{};
		Time expiryMarginMs{};
		Time maxOrderLifetimeMs{};
		std::uint32_t maxOpenOrders{};
	};

	struct NewOrder
	{
		Address account{};
		MarketId marketId{};
		Side side{};
		TimeInForce timeInForce{};
		Price price{};
		Quantity quantity{};
		Bps maxFeeBps{};
		Time expiresAt{};
		Hash orderHash{};
		std::uint64_t clientOrderId{};
	};

	struct WithdrawRequest
	{
		Address account{};
		AssetId asset{};
		Amount amount{};
		std::uint64_t requestId{};
	};

	class MatchingEngine
	{
	public:
		explicit MatchingEngine(const EngineConfig&);

		void AddAsset(AssetId, const std::string&, std::uint8_t);
		void AddMarket(const MarketConfig&);
		void SetMarketStatus(MarketId, MarketStatus);
		void SetMarketFees(MarketId, Bps, Bps);
		void AdvanceTime(Time);
		void Deposit(ChainEventId, const Address&, AssetId, Amount);
		void ChainCancel(ChainEventId, const Address&, const Hash&, Time);
		void ChainWithdraw(ChainEventId, const Address&, AssetId, Amount);
		void Submit(const NewOrder&);
		void Cancel(const Address&, OrderId);
		void CancelAll(const Address&, MarketId);
		void Withdraw(const WithdrawRequest&);
		const OrderBook* Book(MarketId) const;
		const Ledger& Balances() const;
		std::uint32_t OpenOrders(const Address&) const;
		std::vector<Event> TakeEvents();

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

		EngineConfig config{};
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
