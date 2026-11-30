#pragma once

#include "trade.hpp"
#include "types.hpp"

#include <variant>

namespace equili
{
	struct DepositCredited
	{
		Address account{};
		AssetId asset{};
		Amount amount{};
	};

	struct OrderAccepted
	{
		OrderId orderId{};
		Address account{};
		Side side{};
		TimeInForce timeInForce{};
		Price price{};
		Quantity quantity{};
		Bps maxFeeBps{};
	};

	struct OrderRejected
	{
		Address account{};
		RejectReason reason{};
	};

	struct OrderRested
	{
		OrderId orderId{};
		Price price{};
		Quantity remaining{};
	};

	struct OrderDone
	{
		OrderId orderId{};
		Address account{};
		DoneReason reason{};
		Quantity filled{};
		Quantity remaining{};
	};

	struct CancelRejected
	{
		Address account{};
		OrderId orderId{};
		RejectReason reason{};
	};

	using Event = std::variant<DepositCredited, OrderAccepted, OrderRejected, Trade, OrderRested, OrderDone, CancelRejected>;

	const char* Name(RejectReason);
	const char* Name(DoneReason);
}
