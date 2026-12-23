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

		bool operator==(const Init&) const = default;
	};

	struct AddAsset
	{
		AssetId assetId{};
		std::string symbol{};
		std::uint8_t decimals{};

		bool operator==(const AddAsset&) const = default;
	};

	struct AddMarket
	{
		MarketConfig market{};

		bool operator==(const AddMarket&) const = default;
	};

	struct SetMarketStatus
	{
		MarketId marketId{};
		MarketStatus status{};

		bool operator==(const SetMarketStatus&) const = default;
	};

	struct SetMarketFees
	{
		MarketId marketId{};
		Bps takerFeeBps{};
		Bps makerFeeBps{};

		bool operator==(const SetMarketFees&) const = default;
	};

	struct Deposit
	{
		ChainEventId chainEventId{};
		Address account{};
		AssetId asset{};
		Amount amount{};

		bool operator==(const Deposit&) const = default;
	};

	struct ChainCancel
	{
		ChainEventId chainEventId{};
		Address account{};
		Hash orderHash{};
		Time expiresAt{};

		bool operator==(const ChainCancel&) const = default;
	};

	struct ChainWithdrawal
	{
		ChainEventId chainEventId{};
		Address account{};
		AssetId asset{};
		Amount amount{};

		bool operator==(const ChainWithdrawal&) const = default;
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

		bool operator==(const NewOrder&) const = default;
	};

	struct CancelOrder
	{
		Address account{};
		OrderId orderId{};

		bool operator==(const CancelOrder&) const = default;
	};

	struct CancelAll
	{
		Address account{};
		MarketId marketId{};

		bool operator==(const CancelAll&) const = default;
	};

	struct WithdrawRequest
	{
		Address account{};
		AssetId asset{};
		Amount amount{};
		std::uint64_t requestId{};

		bool operator==(const WithdrawRequest&) const = default;
	};

	struct TimeAdvance
	{
		bool operator==(const TimeAdvance&) const = default;
	};

	using CommandBody = std::variant<Init, AddAsset, AddMarket, SetMarketStatus, SetMarketFees, Deposit, ChainCancel, ChainWithdrawal, NewOrder, CancelOrder, CancelAll, WithdrawRequest, TimeAdvance>;

	struct Command
	{
		std::uint64_t seq{};
		Time timestamp{};
		CommandBody body{};

		bool operator==(const Command&) const = default;
	};
}
