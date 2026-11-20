#pragma once

#include "types.hpp"

namespace equili
{
	struct Trade
	{
		TradeId id{};
		Price price{};
		Quantity quantity{};
		Side takerSide{};
		OrderId makerOrderId{};
		OrderId takerOrderId{};
		Address makerAccount{};
		Address takerAccount{};
	};
}
