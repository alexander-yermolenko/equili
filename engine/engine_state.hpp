#pragma once

#include "commands.hpp"
#include "ledger.hpp"
#include "order.hpp"
#include "types.hpp"

#include <cstdint>
#include <map>
#include <vector>

namespace equili
{
	struct MarketState
	{
		MarketConfig config{};
		MarketStatus status{};
		std::vector<Order> orders{};

		bool operator==(const MarketState&) const = default;
	};

	struct EngineState
	{
		Init config{};
		std::uint64_t lastSeq{};
		Time now{};
		OrderId nextOrderId{};
		TradeId nextTradeId{};
		WithdrawalId nextWithdrawalId{};
		ChainEventId lastChainEventId{};
		std::map<AssetId, Asset> assets{};
		std::map<MarketId, MarketState> markets{};
		AccountBalances accounts{};
		std::map<Hash, Time> seenHashes{};

		bool operator==(const EngineState&) const = default;
	};
}
