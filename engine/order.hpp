#pragma once

#include "types.hpp"

namespace equili
{
	struct Order
	{
		OrderId id{};
		Address account{};
		Side side{};
		Price price{};
		Quantity quantity{};
		Quantity remaining{};
		Bps maxFeeBps{};
		Time expiresAt{};
		Hash orderHash{};
		std::uint64_t clientOrderId{};

		bool operator==(const Order&) const = default;
	};
}
