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
#include <vector>

namespace equili
{
	struct EngineConfig
	{
		Address feeAccount{};
		Time expiryMarginMs{};
		Time maxOrderLifetimeMs{};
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
	};

	class MatchingEngine
	{
	public:
		explicit MatchingEngine(const EngineConfig&);

		void AddAsset(AssetId, const std::string&, std::uint8_t);
		void AddMarket(const MarketConfig&);
		void SetMarketStatus(MarketId, MarketStatus);
		void AdvanceTime(Time);
		void Deposit(const Address&, AssetId, Amount);
		void Submit(const NewOrder&);
		void Cancel(const Address&, OrderId);
		const OrderBook* Book(MarketId) const;
		const Ledger& Balances() const;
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
		void AdminReject(CommandType, RejectReason);
		void Settle(const MarketConfig&, const Trade&);
		Expiry ExpiryOf(MarketId, const Order&) const;
		void Remove(Market&, const Order&, DoneReason);

		EngineConfig config{};
		Time now{};
		std::map<AssetId, Asset> assets{};
		std::map<MarketId, Market> markets{};
		std::set<Expiry> expiryQueue{};
		Ledger ledger{};
		OrderId nextOrderId{1};
		TradeId nextTradeId{1};
		std::vector<Event> events{};
	};
}
