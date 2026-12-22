#pragma once

#include "types.hpp"

#include <cstdint>
#include <string>
#include <variant>

namespace equili
{
	struct Init
	{
		std::uint32_t engineVersion{};
		Address feeAccount{};
		Time expiryMarginMs{};
		Time maxOrderLifetimeMs{};
		std::uint32_t maxOpenOrders{};
	};

	struct AddAsset
	{
		AssetId assetId{};
		std::string symbol{};
		std::uint8_t decimals{};
	};

	struct AddMarket
	{
		MarketConfig market{};
	};

	struct SetMarketStatus
	{
		MarketId marketId{};
		MarketStatus status{};
	};

	struct SetMarketFees
	{
		MarketId marketId{};
		Bps takerFeeBps{};
		Bps makerFeeBps{};
	};

	struct Deposit
	{
		ChainEventId chainEventId{};
		Address account{};
		AssetId asset{};
		Amount amount{};
	};

	struct ChainCancel
	{
		ChainEventId chainEventId{};
		Address account{};
		Hash orderHash{};
		Time expiresAt{};
	};

	struct ChainWithdrawal
	{
		ChainEventId chainEventId{};
		Address account{};
		AssetId asset{};
		Amount amount{};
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
		Hash orderHash{};
		std::uint64_t clientOrderId{};
	};

	struct CancelOrder
	{
		Address account{};
		OrderId orderId{};
	};

	struct CancelAll
	{
		Address account{};
		MarketId marketId{};
	};

	struct WithdrawRequest
	{
		Address account{};
		AssetId asset{};
		Amount amount{};
		std::uint64_t requestId{};
	};

	struct TimeAdvance
	{
	};

	using CommandBody = std::variant<Init, AddAsset, AddMarket, SetMarketStatus, SetMarketFees, Deposit, ChainCancel, ChainWithdrawal, NewOrder, CancelOrder, CancelAll, WithdrawRequest, TimeAdvance>;

	struct Command
	{
		std::uint64_t seq{};
		Time timestamp{};
		CommandBody body{};
	};
}
