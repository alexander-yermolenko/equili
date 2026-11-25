#include "matching_engine.hpp"
#include "types.hpp"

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
		Order taker
		{
			.account = request.account,
			.side = request.side,
			.price = request.price,
			.quantity = request.quantity,
			.remaining = request.quantity
		};
		const Side makerSide{Opposite(taker.side)};

		if (taker.price < market.minPrice || taker.price > market.maxPrice)
		{
			result.rejectReason = RejectReason::InvalidPrice;
			return result;
		}

		if (taker.quantity < market.minQuantity || taker.quantity > market.maxQuantity)
		{
			result.rejectReason = RejectReason::InvalidQuantity;
			return result;
		}

		if (request.timeInForce == TimeInForce::PostOnly)
		{
			const Order* best{book.BestOrder(makerSide)};
			if (best != nullptr && Crosses(taker, best->price))
			{
				result.rejectReason = RejectReason::PostOnlyWouldTake;
				return result;
			}
		}

		if (request.timeInForce == TimeInForce::Fok && FillableQuantity(taker) < taker.quantity)
		{
			result.rejectReason = RejectReason::FokNotFillable;
			return result;
		}

		taker.id = nextOrderId++;
		result.orderId = taker.id;

		bool selfTrade{};
		while (taker.remaining > 0)
		{
			const Order* maker{book.BestOrder(makerSide)};
			if (maker == nullptr || !Crosses(taker, maker->price)) break;

			if (maker->account == taker.account)
			{
				selfTrade = true;
				break;
			}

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

		if (taker.remaining == 0) result.doneReason = DoneReason::Filled;
		else if (selfTrade) result.doneReason = DoneReason::SelfTradePrevented;
		else if (request.timeInForce == TimeInForce::Gtc || request.timeInForce == TimeInForce::PostOnly)
		{
			book.Add(taker);
			result.rested = taker.remaining;
		}
		else result.doneReason = DoneReason::IocRemainderCancelled;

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

	Quantity MatchingEngine::FillableQuantity(const Order& taker) const
	{
		Quantity fillable{};
		book.ForEachOrder(Opposite(taker.side), [&](const Order& maker)
		{
			if (!Crosses(taker, maker.price) || maker.account == taker.account) return false;
			fillable += maker.remaining;
			return fillable < taker.quantity;
		});

		return fillable;
	}
}
