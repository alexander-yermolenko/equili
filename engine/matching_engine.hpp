#pragma once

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
		Price price{};
		Quantity quantity{};
	};

	struct SubmitResult
	{
		bool accepted{};
		OrderId orderId{};
		std::vector<Trade> trades{};
		Quantity rested{};
	};

	class MatchingEngine
	{
	public:
		explicit MatchingEngine(const MarketConfig&);

		SubmitResult Submit(const NewOrder&);
		bool Cancel(OrderId);
		const OrderBook& Book() const;

	private:
		MarketConfig market{};
		OrderBook book{};
		OrderId nextOrderId{1};
		TradeId nextTradeId{1};
	};
}
