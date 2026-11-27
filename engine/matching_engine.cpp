#include "matching_engine.hpp"
#include "ledger.hpp"
#include "types.hpp"
#include "units.hpp"

#include <algorithm>

namespace equili
{
	namespace
	{
		constexpr Bps maxAllowedFeeBps{1'000};

		Side Opposite(const Side side)
		{
			return side == Side::Buy ? Side::Sell : Side::Buy;
		}

		bool Crosses(const Order& taker, const Price makerPrice)
		{
			return taker.side == Side::Buy ? makerPrice <= taker.price : makerPrice >= taker.price;
		}
	}

	MatchingEngine::MatchingEngine(const MarketConfig& config, const Address& feeAddress) : market{config}, feeAccount{feeAddress}
	{
	}

	void MatchingEngine::Deposit(const Address & account, const AssetId asset, const Amount amount)
	{
		ledger.Credit(account, asset, amount);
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
			.remaining = request.quantity,
			.maxFeeBps = request.maxFeeBps
		};
		const Side makerSide{Opposite(taker.side)};
		const AssetId lockAsset{LockAsset(taker.side)};

		if (!ledger.HasAccount(taker.account))
		{
			result.rejectReason = RejectReason::UnknownAccount;
			return result;
		}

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

		if (taker.maxFeeBps < market.takerFeeBps)
		{
			result.rejectReason = RejectReason::FeeLimitTooLow;
			return result;
		}

		if (taker.maxFeeBps > maxAllowedFeeBps)
		{
			result.rejectReason = RejectReason::FeeLimitTooHigh;
			return result;
		}

		const Amount lock{LockRequirement(taker)};
		if (ledger.Get(taker.account, lockAsset).available < lock)
		{
			result.rejectReason = RejectReason::InsufficientBalance;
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
		ledger.Lock(taker.account, lockAsset, lock);
		Amount takerLocked{lock};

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
			const Amount notional{Notional(market, maker->price, quantity)};
			const Amount base{BaseAmount(market, quantity)};
			const Trade trade
			{
				.id = nextTradeId++,
				.price = maker->price,
				.quantity = quantity,
				.quoteAmount = notional,
				.takerSide = taker.side,
				.makerOrderId = maker->id,
				.takerOrderId = taker.id,
				.makerAccount = maker->account,
				.takerAccount = taker.account,
				.makerFee = Fee(notional, std::min(market.makerFeeBps, maker->maxFeeBps)),
				.takerFee = Fee(notional, std::min(market.takerFeeBps, taker.maxFeeBps))
			};
			result.trades.push_back(trade);
			Settle(trade);

			const Amount takerPaid{taker.side == Side::Buy ? notional + trade.takerFee : base};
			const Amount makerPaid{maker->side == Side::Buy ? notional + trade.makerFee : base};
			takerLocked -= takerPaid;

			Order makerAfter{*maker};
			makerAfter.remaining -= quantity;
			const Amount makerExcess{LockRequirement(*maker) - makerPaid - LockRequirement(makerAfter)};
			ledger.Unlock(maker->account, LockAsset(maker->side), makerExcess);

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

		const Amount keep{result.rested > 0 ? LockRequirement(taker) : 0};
		ledger.Unlock(taker.account, lockAsset, takerLocked - keep);
		return result;
	}

	bool MatchingEngine::Cancel(const Address& account, const OrderId id)
	{
		const Order* order{book.Find(id)};
		if (order == nullptr || order->account != account) return false;
		const AssetId asset{LockAsset(order->side)};
		const Amount lock{LockRequirement(*order)};
		book.Cancel(id);
		ledger.Unlock(account, asset, lock);
		return true;
	}

	const OrderBook& MatchingEngine::Book() const
	{
		return book;
	}

	const Ledger& MatchingEngine::Balances() const
	{
		return ledger;
	}

	AssetId MatchingEngine::LockAsset(const Side side) const
	{
		return side == Side::Buy ? market.quoteAsset : market.baseAsset;
	}

	Amount MatchingEngine::LockRequirement(const Order& order) const
	{
		return order.side == Side::Buy ? BuyLock(market, order.price, order.remaining, order.maxFeeBps) : BaseAmount(market, order.remaining);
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

	void MatchingEngine::Settle(const Trade& trade)
	{
		const bool takerBuys{trade.takerSide == Side::Buy};
		const Address& buyer{takerBuys ? trade.takerAccount : trade.makerAccount};
		const Address& seller{takerBuys ? trade.makerAccount : trade.takerAccount};
		const Amount buyerFee{takerBuys ? trade.takerFee : trade.makerFee};
		const Amount sellerFee{takerBuys ? trade.makerFee : trade.takerFee};
		const Amount base{BaseAmount(market, trade.quantity)};

		ledger.SpendLocked(buyer, market.quoteAsset, trade.quoteAmount + buyerFee);
		ledger.Credit(buyer, market.baseAsset, base);
		ledger.SpendLocked(seller, market.baseAsset, base);
		ledger.Credit(seller, market.quoteAsset, trade.quoteAmount - sellerFee);
		ledger.Credit(feeAccount, market.quoteAsset, trade.makerFee + trade.takerFee);
	}
}
