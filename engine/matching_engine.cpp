#include "matching_engine.hpp"
#include "events.hpp"
#include "fatal.hpp"
#include "ledger.hpp"
#include "types.hpp"
#include "units.hpp"

#include <algorithm>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

namespace equili
{
	namespace
	{
		constexpr Bps maxAllowedFeeBps{1'000};
		constexpr Quantity maxAllowedQuantity{1'000'000'000'000};

		Side Opposite(const Side side)
		{
			return side == Side::Buy ? Side::Sell : Side::Buy;
		}

		bool Crosses(const Order& taker, const Price makerPrice)
		{
			return taker.side == Side::Buy ? makerPrice <= taker.price : makerPrice >= taker.price;
		}

		AssetId LockAsset(const MarketConfig& market, const Side side)
		{
			return side == Side::Buy ? market.quoteAsset : market.baseAsset;
		}

		Amount LockRequirement(const MarketConfig& market, const Order& order)
		{
			return order.side == Side::Buy ? BuyLock(market, order.price, order.remaining, order.maxFeeBps) : BaseAmount(market, order.remaining);
		}

		Quantity FillableQuantity(const OrderBook& book, const Order& taker)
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

		const Order* FindByHash(const OrderBook& book, const Address& account, const Hash& orderHash)
		{
			const Order* found{};
			const auto match{[&](const Order& order)
			{
				if (order.account == account && order.orderHash == orderHash) found = &order;
				return found == nullptr;
			}};
			book.ForEachOrder(Side::Buy, match);
			if (found == nullptr) book.ForEachOrder(Side::Sell, match);
			return found;
		}

		bool ValidSymbol(const std::string& symbol)
		{
			if (symbol.empty() || symbol.size() > 16) return false;
			for (const char c : symbol)
			{
				const bool letter{(c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')};
				const bool digit{c >= '0' && c <= '9'};
				if (!letter && !digit && c != '.' && c != '-' && c != '_') return false;
			}

			return true;
		}
	}

	MatchingEngine::MatchingEngine(const EngineState& state) : config{state.config}, initialized{true}, lastSeq{state.lastSeq}, now{state.now}, assets{state.assets}, seenHashes{state.seenHashes}, ledger{state.accounts}, nextOrderId{state.nextOrderId}, nextTradeId{state.nextTradeId}, nextWithdrawalId{state.nextWithdrawalId}, lastChainEventId{state.lastChainEventId}
	{
		if (config.engineVersion != EngineVersion) Fatal("the state is from another engine version");
		for (const auto& [hash, expiresAt] : seenHashes) seenByExpiry.emplace(expiresAt, hash);
		for (const auto& [id, saved] : state.markets)
		{
			Market& market{markets[id]};
			market.config = saved.config;
			market.status = saved.status;
			for (const Order& order : saved.orders)
			{
				if (!market.book.Add(order)) Fatal("the state has an order the book can't take");
				Track(id, order);
			}
			market.book.TakeChanges();
		}
	}

	void MatchingEngine::Apply(const Command& command)
	{
		if (command.seq != lastSeq + 1) Fatal("commands must arrive in seq order, without gaps");
		lastSeq = command.seq;
		const bool isInit{std::holds_alternative<Init>(command.body)};
		if (!initialized && !isInit) Fatal("the first command must be Init");
		if (initialized && isInit) Fatal("Init can only come once");
		initialized = true;

		AdvanceTime(command.timestamp);
		std::visit([this](const auto& body) { Handle(body); }, command.body);
		EmitChanges();
	}

	void MatchingEngine::Handle(const Init& init)
	{
		if (init.engineVersion != EngineVersion) Fatal("Init is for a different engine version");
		if (init.expiryMarginMs < 0 || init.maxOrderLifetimeMs < 1 || init.maxOpenOrders < 1) Fatal("Init needs expiryMarginMs >= 0, maxOrderLifetimeMs >= 1 and maxOpenOrders >= 1");

		config = init;
		ledger.Open(config.feeAccount);
		Emit(Initialized{.engineVersion = init.engineVersion});
	}

	void MatchingEngine::Handle(const AddAsset& command)
	{
		const auto& [id, symbol, decimals]{command};
		const CommandType type{CommandType::AddAsset};
		if (assets.contains(id)) return AdminReject(type, RejectReason::DuplicateAsset);
		if (id == 0 || !ValidSymbol(symbol) || decimals > 36) return AdminReject(type, RejectReason::InvalidAsset);

		assets[id] = Asset{.id = id, .symbol = symbol, .decimals = decimals};
		Emit(AssetAdded{.assetId = id, .symbol = symbol, .decimals = decimals});
	}

	void MatchingEngine::Handle(const AddMarket& command)
	{
		const MarketConfig& config{command.market};
		const CommandType type{CommandType::AddMarket};
		if (markets.contains(config.id)) return AdminReject(type, RejectReason::DuplicateMarket);
		if (!assets.contains(config.baseAsset) || !assets.contains(config.quoteAsset)) return AdminReject(type, RejectReason::UnknownAsset);

		const std::optional<Amount> k{UnitFactor(config.lotSize, config.tickSize, assets.at(config.baseAsset).decimals)};
		const bool rangesValid{config.minQuantity >= 1 && config.minQuantity <= config.maxQuantity && config.maxQuantity <= maxAllowedQuantity && config.minPrice >= 1 && config.minPrice <= config.maxPrice};
		const bool productFits{rangesValid && static_cast<Amount>(config.maxPrice) * static_cast<Amount>(config.maxQuantity) <= Pow10(18)};
		const bool baseFits{rangesValid && config.lotSize <= ~Amount{} / static_cast<Amount>(config.maxQuantity)};
		const bool feesValid{config.takerFeeBps <= maxAllowedFeeBps && config.makerFeeBps <= maxAllowedFeeBps};
		if (config.id == 0 || config.baseAsset == config.quoteAsset || !k.has_value() || !rangesValid || !productFits || !baseFits || !feesValid) return AdminReject(type, RejectReason::InvalidMarket);

		Market& market{markets[config.id]};
		market.config = config;
		market.config.k = *k;
		Emit(MarketAdded{.market = market.config});
	}

	void MatchingEngine::Handle(const SetMarketStatus& command)
	{
		const auto& [id, status]{command};
		const auto found{markets.find(id)};
		if (found == markets.end()) return AdminReject(CommandType::SetMarketStatus, RejectReason::UnknownMarket);

		found->second.status = status;
		Emit(MarketStatusChanged{.marketId = id, .status = status});
	}

	void MatchingEngine::Handle(const SetMarketFees& command)
	{
		const auto& [id, takerFeeBps, makerFeeBps]{command};
		const CommandType type{CommandType::SetMarketFees};
		const auto found{markets.find(id)};
		if (found == markets.end()) return AdminReject(type, RejectReason::UnknownMarket);
		if (takerFeeBps > maxAllowedFeeBps || makerFeeBps > maxAllowedFeeBps) return AdminReject(type, RejectReason::InvalidMarket);

		found->second.config.takerFeeBps = takerFeeBps;
		found->second.config.makerFeeBps = makerFeeBps;
		Emit(MarketFeesChanged{.marketId = id, .takerFeeBps = takerFeeBps, .makerFeeBps = makerFeeBps});
	}

	void MatchingEngine::AdvanceTime(const Time timestamp)
	{
		if (timestamp < now) Fatal("time can't go backwards");
		now = timestamp;
		while (!expiryQueue.empty() && expiryQueue.begin()->at <= now)
		{
			const Expiry expiry{*expiryQueue.begin()};
			Market& market{markets.at(expiry.marketId)};
			const Order* order{market.book.Find(expiry.orderId)};
			if (order == nullptr) Fatal("the expiry queue has an order that isn't in its book");
			Remove(market, *order, DoneReason::Expired);
		}
		while (!seenByExpiry.empty() && seenByExpiry.begin()->first <= now)
		{
			seenHashes.erase(seenByExpiry.begin()->second);
			seenByExpiry.erase(seenByExpiry.begin());
		}
	}

	void MatchingEngine::Handle(const Deposit& command)
	{
		const auto& [chainEventId, account, asset, amount]{command};
		CheckChainEvent(chainEventId);
		if (!assets.contains(asset) || amount == 0) Fatal("a deposit must be of a listed asset and more than 0");
		ledger.Credit(account, asset, amount);
		Emit(DepositCredited{.chainEventId = chainEventId, .account = account, .asset = asset, .amount = amount});
	}

	void MatchingEngine::Handle(const NewOrder& request)
	{
		const auto found{markets.find(request.marketId)};
		if (found == markets.end()) return Reject(request, RejectReason::UnknownMarket);
		if (found->second.status != MarketStatus::Open) return Reject(request, RejectReason::MarketHalted);
		const MarketConfig& market{found->second.config};
		OrderBook& book{found->second.book};

		Order taker
		{
			.account = request.account,
			.side = request.side,
			.price = request.price,
			.quantity = request.quantity,
			.remaining = request.quantity,
			.maxFeeBps = request.maxFeeBps,
			.expiresAt = request.expiresAt,
			.orderHash = request.orderHash,
			.clientOrderId = request.clientOrderId
		};
		const Side makerSide{Opposite(taker.side)};
		const AssetId lockAsset{LockAsset(market, taker.side)};

		if (!ledger.HasAccount(taker.account)) return Reject(request, RejectReason::UnknownAccount);
		if (taker.price < market.minPrice || taker.price > market.maxPrice) return Reject(request, RejectReason::InvalidPrice);
		if (taker.quantity < market.minQuantity || taker.quantity > market.maxQuantity) return Reject(request, RejectReason::InvalidQuantity);
		if (taker.maxFeeBps < market.takerFeeBps) return Reject(request, RejectReason::FeeLimitTooLow);
		if (taker.maxFeeBps > maxAllowedFeeBps) return Reject(request, RejectReason::FeeLimitTooHigh);
		if (taker.expiresAt <= now || taker.expiresAt - now <= config.expiryMarginMs) return Reject(request, RejectReason::Expired);
		if (taker.expiresAt - now > config.maxOrderLifetimeMs) return Reject(request, RejectReason::ExpiryTooFar);
		if (seenHashes.contains(taker.orderHash)) return Reject(request, RejectReason::DuplicateOrder);
		const bool mayRest{request.timeInForce == TimeInForce::Gtc || request.timeInForce == TimeInForce::PostOnly};
		if (mayRest && OpenOrders(taker.account) >= config.maxOpenOrders) return Reject(request, RejectReason::TooManyOpenOrders);
		const Amount lock{LockRequirement(market, taker)};
		if (ledger.Get(taker.account, lockAsset).available < lock) return Reject(request, RejectReason::InsufficientBalance);
		if (request.timeInForce == TimeInForce::PostOnly)
		{
			const Order* best{book.BestOrder(makerSide)};
			if (best != nullptr && Crosses(taker, best->price)) return Reject(request, RejectReason::PostOnlyWouldTake);
		}
		if (request.timeInForce == TimeInForce::Fok && FillableQuantity(book, taker) < taker.quantity) return Reject(request, RejectReason::FokNotFillable);

		taker.id = nextOrderId++;
		RememberHash(taker.orderHash, taker.expiresAt);
		Emit(OrderAccepted{.orderId = taker.id, .account = taker.account, .marketId = market.id, .side = taker.side, .timeInForce = request.timeInForce, .price = taker.price, .quantity = taker.quantity, .maxFeeBps = taker.maxFeeBps, .expiresAt = taker.expiresAt, .orderHash = taker.orderHash, .clientOrderId = taker.clientOrderId});
		ledger.Lock(taker.account, lockAsset, lock);
		Amount takerLocked{lock};

		bool selfTrade{};
		while (taker.remaining > 0)
		{
			const Order* maker{book.BestOrder(makerSide)};
			if (maker == nullptr || !Crosses(taker, maker->price))
			{
				break;
			}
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
				.marketId = market.id,
				.price = maker->price,
				.quantity = quantity,
				.quoteAmount = notional,
				.takerSide = taker.side,
				.makerOrderId = maker->id,
				.takerOrderId = taker.id,
				.makerAccount = maker->account,
				.takerAccount = taker.account,
				.makerFee = Fee(notional, std::min(market.makerFeeBps, maker->maxFeeBps)),
				.takerFee = Fee(notional, std::min(market.takerFeeBps, taker.maxFeeBps)),
				.makerOrderHash = maker->orderHash,
				.takerOrderHash = taker.orderHash
			};
			Emit(trade);
			Settle(market, trade);

			const Amount takerPaid{taker.side == Side::Buy ? notional + trade.takerFee : base};
			const Amount makerPaid{maker->side == Side::Buy ? notional + trade.makerFee : base};
			takerLocked -= takerPaid;

			Order makerAfter{*maker};
			makerAfter.remaining -= quantity;
			const Amount makerExcess{LockRequirement(market, *maker) - makerPaid - LockRequirement(market, makerAfter)};
			ledger.Unlock(maker->account, LockAsset(market, maker->side), makerExcess);

			if (makerAfter.remaining == 0)
			{
				Emit(OrderDone{.orderId = maker->id, .account = maker->account, .marketId = market.id, .reason = DoneReason::Filled, .filled = maker->quantity, .remaining = 0});
				Untrack(market.id, *maker);
			}
			taker.remaining -= quantity;
			book.FillBest(makerSide, quantity);
		}

		const bool rests{taker.remaining > 0 && !selfTrade && (request.timeInForce == TimeInForce::Gtc || request.timeInForce == TimeInForce::PostOnly)};
		if (rests)
		{
			book.Add(taker);
			Track(market.id, taker);
			Emit(OrderRested{.orderId = taker.id, .price = taker.price, .remaining = taker.remaining});
		}
		else
		{
			DoneReason reason{DoneReason::IocRemainderCancelled};
			if (taker.remaining == 0) reason = DoneReason::Filled;
			else if (selfTrade) reason = DoneReason::SelfTradePrevented;
			Emit(OrderDone{.orderId = taker.id, .account = taker.account, .marketId = market.id, .reason = reason, .filled = taker.quantity - taker.remaining, .remaining = taker.remaining});
		}

		const Amount keep{rests ? LockRequirement(market, taker) : 0};
		ledger.Unlock(taker.account, lockAsset, takerLocked - keep);
	}

	void MatchingEngine::Handle(const CancelOrder& command)
	{
		const auto& [account, id]{command};
		for (auto& [marketId, market] : markets)
		{
			const Order* order{market.book.Find(id)};
			if (order == nullptr || order->account != account) continue;

			Remove(market, *order, DoneReason::Cancelled);
			return;
		}

		Emit(CancelRejected{.account = account, .orderId = id, .reason = RejectReason::UnknownOrder});
	}

	void MatchingEngine::Handle(const ChainCancel& command)
	{
		const auto& [chainEventId, account, orderHash, expiresAt]{command};
		CheckChainEvent(chainEventId);
		RememberHash(orderHash, expiresAt);

		OrderId cancelledId{};
		for (auto& [marketId, market] : markets)
		{
			const Order* order{FindByHash(market.book, account, orderHash)};
			if (order == nullptr) continue;

			cancelledId = order->id;
			Remove(market, *order, DoneReason::ChainCancelled);
			break;
		}
		Emit(ChainCancelApplied{.chainEventId = chainEventId, .account = account, .orderHash = orderHash, .cancelledOrderId = cancelledId});
	}

	void MatchingEngine::Handle(const ChainWithdrawal& command)
	{
		const auto& [chainEventId, account, asset, amount]{command};
		CheckChainEvent(chainEventId);
		if (!assets.contains(asset)) Fatal("a chain withdrawal must be of a listed asset");

		RemoveAll(account, 0, DoneReason::ForcedExit);
		const Amount approved{std::min(amount, ledger.Get(account, asset).available)};
		if (approved > 0) ledger.Debit(account, asset, approved);
		Emit(WithdrawalApproved{.withdrawalId = nextWithdrawalId++, .account = account, .asset = asset, .amount = approved, .forced = true});
	}

	void MatchingEngine::Handle(const CancelAll& command)
	{
		const auto& [account, marketId]{command};
		const std::uint32_t count{RemoveAll(account, marketId, DoneReason::Cancelled)};
		Emit(CancelAllDone{.account = account, .marketId = marketId, .cancelledCount = count});
	}

	void MatchingEngine::Handle(const WithdrawRequest& request)
	{
		if (!ledger.HasAccount(request.account)) return Reject(request, RejectReason::UnknownAccount);
		if (!assets.contains(request.asset)) return Reject(request, RejectReason::UnknownAsset);
		if (request.amount == 0) return Reject(request, RejectReason::InvalidAmount);
		if (ledger.Get(request.account, request.asset).available < request.amount) return Reject(request, RejectReason::InsufficientBalance);

		ledger.Debit(request.account, request.asset, request.amount);
		Emit(WithdrawalApproved{.withdrawalId = nextWithdrawalId++, .account = request.account, .asset = request.asset, .amount = request.amount, .forced = false});
	}

	void MatchingEngine::Handle(const TimeAdvance&)
	{
	}

	const OrderBook* MatchingEngine::Book(const MarketId id) const
	{
		const auto found{markets.find(id)};
		return found == markets.end() ? nullptr : &found->second.book;
	}

	const Ledger& MatchingEngine::Balances() const
	{
		return ledger;
	}

	std::uint32_t MatchingEngine::OpenOrders(const Address& account) const
	{
		const auto found{openOrders.find(account)};
		return found == openOrders.end() ? 0 : found->second;
	}

	void MatchingEngine::Settle(const MarketConfig& market, const Trade& trade)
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
		ledger.Credit(config.feeAccount, market.quoteAsset, trade.makerFee + trade.takerFee);
	}

	MatchingEngine::Expiry MatchingEngine::ExpiryOf(const MarketId marketId, const Order& order) const
	{
		return Expiry{.at = order.expiresAt - config.expiryMarginMs, .orderId = order.id, .marketId = marketId};
	}

	void MatchingEngine::Track(const MarketId marketId, const Order& order)
	{
		expiryQueue.insert(ExpiryOf(marketId, order));
		++openOrders[order.account];
	}

	void MatchingEngine::Untrack(const MarketId marketId, const Order& order)
	{
		expiryQueue.erase(ExpiryOf(marketId, order));
		std::uint32_t& open{openOrders.at(order.account)};
		if (--open == 0) openOrders.erase(order.account);
	}

	void MatchingEngine::Remove(Market& market, const Order& order, const DoneReason reason)
	{
		const OrderId id{order.id};
		const Address account{order.account};
		const AssetId asset{LockAsset(market.config, order.side)};
		const Amount lock{LockRequirement(market.config, order)};
		Emit(OrderDone{.orderId = id, .account = account, .marketId = market.config.id, .reason = reason, .filled = order.quantity - order.remaining, .remaining = order.remaining});
		Untrack(market.config.id, order);
		market.book.Cancel(id);
		ledger.Unlock(account, asset, lock);
	}

	std::uint32_t MatchingEngine::RemoveAll(const Address& account, const MarketId marketId, const DoneReason reason)
	{
		std::vector<std::pair<OrderId, MarketId>> found{};
		for (const auto& [id, market] : markets)
		{
			if (marketId != 0 && id != marketId) continue;
			const auto collect{[&](const Order& order)
			{
				if (order.account == account) found.emplace_back(order.id, id);
				return true;
			}};
			market.book.ForEachOrder(Side::Buy, collect);
			market.book.ForEachOrder(Side::Sell, collect);
		}
		std::sort(found.begin(), found.end());

		for (const auto& [orderId, id] : found)
		{
			Market& market{markets.at(id)};
			Remove(market, *market.book.Find(orderId), reason);
		}
		return static_cast<std::uint32_t>(found.size());
	}

	void MatchingEngine::RememberHash(const Hash& hash, const Time expiresAt)
	{
		const auto [entry, added]{seenHashes.try_emplace(hash, expiresAt)};
		if (!added)
		{
			if (entry->second >= expiresAt) return;
			seenByExpiry.erase({entry->second, hash});
			entry->second = expiresAt;
		}
		seenByExpiry.insert({expiresAt, hash});
	}

	void MatchingEngine::CheckChainEvent(const ChainEventId chainEventId)
	{
		if (chainEventId != lastChainEventId + 1) Fatal("chain events must arrive in order, without gaps");
		lastChainEventId = chainEventId;
	}

	void MatchingEngine::Emit(EventBody body)
	{
		events.push_back(Event{.seq = lastSeq, .body = std::move(body)});
	}

	void MatchingEngine::EmitChanges()
	{
		for (auto& [id, market] : markets)
		{
			for (const LevelChange& change : market.book.TakeChanges())
			{
				Emit(LevelChanged{.marketId = id, .side = change.side, .price = change.price, .totalQuantity = change.totalQuantity, .orderCount = change.orderCount});
			}
		}
		for (const BalanceChange& change : ledger.TakeChanges())
		{
			Emit(BalanceChanged{.account = change.account, .asset = change.asset, .available = change.balance.available, .locked = change.balance.locked});
		}
	}

	std::vector<Event> MatchingEngine::TakeEvents()
	{
		return std::exchange(events, {});
	}

	EngineState MatchingEngine::State() const
	{
		if (!initialized) Fatal("there's no state to save before Init");
		EngineState state{.config = config, .lastSeq = lastSeq, .now = now, .nextOrderId = nextOrderId, .nextTradeId = nextTradeId, .nextWithdrawalId = nextWithdrawalId, .lastChainEventId = lastChainEventId, .assets = assets, .accounts = ledger.Accounts(), .seenHashes = seenHashes};
		for (const auto& [id, market] : markets)
		{
			MarketState& saved{state.markets[id]};
			saved.config = market.config;
			saved.status = market.status;
			for (const Side side : {Side::Buy, Side::Sell})
			{
				market.book.ForEachOrder(side, [&](const Order& order)
				{
					saved.orders.push_back(order);
					return true;
				});
			}
		}
		return state;
	}

	void MatchingEngine::Reject(const NewOrder& request, const RejectReason reason)
	{
		Emit(OrderRejected{.account = request.account, .marketId = request.marketId, .orderHash = request.orderHash, .clientOrderId = request.clientOrderId, .reason = reason});
	}

	void MatchingEngine::Reject(const WithdrawRequest& request, const RejectReason reason)
	{
		Emit(WithdrawalRejected{.account = request.account, .asset = request.asset, .amount = request.amount, .requestId = request.requestId, .reason = reason});
	}

	void MatchingEngine::AdminReject(const CommandType command, const RejectReason reason)
	{
		Emit(AdminRejected{.commandType = command, .reason = reason});
	}
}
