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

		bool operator==(const Initialized&) const = default;
	};

	struct AssetAdded
	{
		AssetId assetId{};
		std::string symbol{};
		std::uint8_t decimals{};

		bool operator==(const AssetAdded&) const = default;
	};

	struct MarketAdded
	{
		MarketConfig market{};

		bool operator==(const MarketAdded&) const = default;
	};

	struct MarketStatusChanged
	{
		MarketId marketId{};
		MarketStatus status{};

		bool operator==(const MarketStatusChanged&) const = default;
	};

	struct MarketFeesChanged
	{
		MarketId marketId{};
		Bps takerFeeBps{};
		Bps makerFeeBps{};

		bool operator==(const MarketFeesChanged&) const = default;
	};

	struct AdminRejected
	{
		CommandType commandType{};
		RejectReason reason{};

		bool operator==(const AdminRejected&) const = default;
	};

	struct DepositCredited
	{
		ChainEventId chainEventId{};
		Address account{};
		AssetId asset{};
		Amount amount{};

		bool operator==(const DepositCredited&) const = default;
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

		bool operator==(const OrderAccepted&) const = default;
	};

	struct OrderRejected
	{
		Address account{};
		MarketId marketId{};
		Hash orderHash{};
		std::uint64_t clientOrderId{};
		RejectReason reason{};

		bool operator==(const OrderRejected&) const = default;
	};

	struct OrderRested
	{
		OrderId orderId{};
		Price price{};
		Quantity remaining{};

		bool operator==(const OrderRested&) const = default;
	};

	struct OrderDone
	{
		OrderId orderId{};
		Address account{};
		MarketId marketId{};
		DoneReason reason{};
		Quantity filled{};
		Quantity remaining{};

		bool operator==(const OrderDone&) const = default;
	};

	struct CancelRejected
	{
		Address account{};
		OrderId orderId{};
		RejectReason reason{};

		bool operator==(const CancelRejected&) const = default;
	};

	struct ChainCancelApplied
	{
		ChainEventId chainEventId{};
		Address account{};
		Hash orderHash{};
		OrderId cancelledOrderId{};

		bool operator==(const ChainCancelApplied&) const = default;
	};

	struct CancelAllDone
	{
		Address account{};
		MarketId marketId{};
		std::uint32_t cancelledCount{};

		bool operator==(const CancelAllDone&) const = default;
	};

	struct WithdrawalApproved
	{
		WithdrawalId withdrawalId{};
		Address account{};
		AssetId asset{};
		Amount amount{};
		bool forced{};

		bool operator==(const WithdrawalApproved&) const = default;
	};

	struct WithdrawalRejected
	{
		Address account{};
		AssetId asset{};
		Amount amount{};
		std::uint64_t requestId{};
		RejectReason reason{};

		bool operator==(const WithdrawalRejected&) const = default;
	};

	struct LevelChanged
	{
		MarketId marketId{};
		Side side{};
		Price price{};
		Quantity totalQuantity{};
		std::uint32_t orderCount{};

		bool operator==(const LevelChanged&) const = default;
	};

	struct BalanceChanged
	{
		Address account{};
		AssetId asset{};
		Amount available{};
		Amount locked{};

		bool operator==(const BalanceChanged&) const = default;
	};

	using EventBody = std::variant<Initialized, AssetAdded, MarketAdded, MarketStatusChanged, MarketFeesChanged, AdminRejected, DepositCredited, OrderAccepted, OrderRejected, Trade, OrderRested, OrderDone, CancelRejected, CancelAllDone, ChainCancelApplied, WithdrawalApproved, WithdrawalRejected, LevelChanged, BalanceChanged>;

	struct Event
	{
		std::uint64_t seq{};
		EventBody body{};

		bool operator==(const Event&) const = default;
	};

	const char* Name(RejectReason);
	const char* Name(DoneReason);
	const char* Name(MarketStatus);
	const char* Name(CommandType);
}
