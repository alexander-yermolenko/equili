#pragma once

#include "events.hpp"
#include "ledger.hpp"
#include "order_book.hpp"
#include "trade.hpp"
#include "types.hpp"

#include <vector>

namespace equili
{
	struct NewOrder
	{
		Address account{};
		Side side{};
		TimeInForce timeInForce{};
		Price price{};
		Quantity quantity{};
		Bps maxFeeBps{};
	};

	class MatchingEngine
	{
	public:
		MatchingEngine(const MarketConfig&, const Address&);

		void Deposit(const Address&, AssetId, Amount);
		void Submit(const NewOrder&);
		void Cancel(const Address&, OrderId);
		const OrderBook& Book() const;
		const Ledger& Balances() const;
		std::vector<Event> TakeEvents();

	private:
		AssetId LockAsset(Side) const;
		Amount LockRequirement(const Order&) const;
		void Reject(const Address&, RejectReason);
		Quantity FillableQuantity(const Order&) const;
		void Settle(const Trade&);

		MarketConfig market{};
		Address feeAccount{};
		OrderBook book{};
		Ledger ledger{};
		OrderId nextOrderId{1};
		TradeId nextTradeId{1};
		std::vector<Event> events{};
	};
}
