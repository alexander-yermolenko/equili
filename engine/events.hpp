#pragma once

#include "trade.hpp"
#include "types.hpp"

#include <cstdint>
#include <string>
#include <variant>

namespace equili
{
	struct Initialized
	{
		std::uint32_t engineVersion{};
	};

	struct AssetAdded
	{
		AssetId assetId{};
		std::string symbol{};
		std::uint8_t decimals{};
	};

	struct MarketAdded
	{
		MarketConfig market{};
	};

	struct MarketStatusChanged
	{
		MarketId marketId{};
		MarketStatus status{};
	};

	struct MarketFeesChanged
	{
		MarketId marketId{};
		Bps takerFeeBps{};
		Bps makerFeeBps{};
	};

	struct AdminRejected
	{
		CommandType commandType{};
		RejectReason reason{};
	};

	struct DepositCredited
	{
		ChainEventId chainEventId{};
		Address account{};
		AssetId asset{};
		Amount amount{};
	};

	struct OrderAccepted
	{
		OrderId orderId{};
		Address account{};
		MarketId marketId{};
		Side side{};
		TimeInForce timeInForce{};
		Price price{};
		Quantity quantity{};
		Bps maxFeeBps{};
		Time expiresAt{};
		Hash orderHash{};
		std::uint64_t clientOrderId{};
	};

	struct OrderRejected
	{
		Address account{};
		MarketId marketId{};
		Hash orderHash{};
		std::uint64_t clientOrderId{};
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
		MarketId marketId{};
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

	struct ChainCancelApplied
	{
		ChainEventId chainEventId{};
		Address account{};
		Hash orderHash{};
		OrderId cancelledOrderId{};
	};

	struct CancelAllDone
	{
		Address account{};
		MarketId marketId{};
		std::uint32_t cancelledCount{};
	};

	struct WithdrawalApproved
	{
		WithdrawalId withdrawalId{};
		Address account{};
		AssetId asset{};
		Amount amount{};
		bool forced{};
	};

	struct WithdrawalRejected
	{
		Address account{};
		AssetId asset{};
		Amount amount{};
		std::uint64_t requestId{};
		RejectReason reason{};
	};

	struct LevelChanged
	{
		MarketId marketId{};
		Side side{};
		Price price{};
		Quantity totalQuantity{};
		std::uint32_t orderCount{};
	};

	struct BalanceChanged
	{
		Address account{};
		AssetId asset{};
		Amount available{};
		Amount locked{};
	};

	using Event = std::variant<Initialized, AssetAdded, MarketAdded, MarketStatusChanged, MarketFeesChanged, AdminRejected, DepositCredited, OrderAccepted, OrderRejected, Trade, OrderRested, OrderDone, CancelRejected, CancelAllDone, ChainCancelApplied, WithdrawalApproved, WithdrawalRejected, LevelChanged, BalanceChanged>;

	const char* Name(RejectReason);
	const char* Name(DoneReason);
	const char* Name(MarketStatus);
	const char* Name(CommandType);
}
