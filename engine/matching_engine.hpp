#pragma once

#include "order_book.hpp"
#include "trade.hpp"
#include "types.hpp"

#include <optional>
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
	};

	struct SubmitResult
	{
		std::optional<RejectReason> rejectReason{};
		OrderId orderId{};
		std::vector<Trade> trades{};
		std::optional<DoneReason> doneReason{};
		Quantity rested{};

		bool Accepted() const
		{
			return !rejectReason.has_value();
		}
	};

	class MatchingEngine
	{
	public:
		explicit MatchingEngine(const MarketConfig&);

		SubmitResult Submit(const NewOrder&);
		bool Cancel(OrderId);
		const OrderBook& Book() const;

	private:
		Quantity FillableQuantity(const Order&) const;

		MarketConfig market{};
		OrderBook book{};
		OrderId nextOrderId{1};
		TradeId nextTradeId{1};
	};
}
