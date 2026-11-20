#include "matching_engine.hpp"

#include <algorithm>

namespace equili
{
	namespace
	{
		Side Opposite(const Side side)
		{
			return side == Side::Buy ? Side::Sell : Side::Buy;
		}

		bool Crosses(const Order& taker, const Price makerPrice)
		{
			return taker.side == Side::Buy ? makerPrice <= taker.price : makerPrice >= taker.price;
		}
	}

	MatchingEngine::MatchingEngine(const MarketConfig& config) : market{config}
	{
	}

	SubmitResult MatchingEngine::Submit(const NewOrder& request)
	{
		SubmitResult result{};
		if (request.price < market.minPrice || request.price > market.maxPrice) return result;
		if (request.quantity < market.minQuantity || request.quantity > market.maxQuantity) return result;

		Order taker
		{
			.id = nextOrderId++,
			.account = request.account,
			.side = request.side,
			.price = request.price,
			.quantity = request.quantity,
			.remaining = request.quantity
		};
		result.accepted = true;
		result.orderId = taker.id;

		const Side makerSide{Opposite(taker.side)};
		while (taker.remaining > 0)
		{
			const Order* maker{book.BestOrder(makerSide)};
			if (maker == nullptr || !Crosses(taker, maker->price)) break;
			const Quantity quantity{std::min(taker.remaining, maker->remaining)};
			const Trade trade
			{
				.id = nextTradeId++,
				.price = maker->price,
				.quantity = quantity,
				.takerSide = taker.side,
				.makerOrderId = maker->id,
				.takerOrderId = taker.id,
				.makerAccount = maker->account,
				.takerAccount = taker.account
			};
			result.trades.push_back(trade);
			taker.remaining -= quantity;
			book.FillBest(makerSide, quantity);
		}

		if (taker.remaining > 0)
		{
			book.Add(taker);
			result.rested = taker.remaining;
		}
		return result;
	}

	bool MatchingEngine::Cancel(const OrderId id)
	{
		return book.Cancel(id);
	}

	const OrderBook& MatchingEngine::Book() const
	{
		return book;
	}
}
