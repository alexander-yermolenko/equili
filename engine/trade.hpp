#pragma once

#include "types.hpp"

namespace equili
{
	struct Trade
	{
		TradeId id{};
		MarketId marketId{};
		Price price{};
		Quantity quantity{};
		Amount quoteAmount{};
		Side takerSide{};
		OrderId makerOrderId{};
		OrderId takerOrderId{};
		Address makerAccount{};
		Address takerAccount{};
		Amount makerFee{};
		Amount takerFee{};
		Hash makerOrderHash{};
		Hash takerOrderHash{};

		bool operator==(const Trade&) const = default;
	};
}
