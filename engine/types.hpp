#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace equili
{
	constexpr std::uint32_t EngineVersion{1};

	using Price = std::int64_t;
	using Quantity = std::int64_t;
	using Amount = unsigned __int128;
	using Bps = std::uint16_t;
	using AssetId = std::uint16_t;
	using MarketId = std::uint16_t;
	using OrderId = std::uint64_t;
	using TradeId = std::uint64_t;
	using WithdrawalId = std::uint64_t;
	using ChainEventId = std::uint64_t;
	using Time = std::int64_t;
	using Address = std::array<std::uint8_t, 20>;
	using Hash = std::array<std::uint8_t, 32>;

	enum class Side : std::uint8_t
	{
		Buy,
		Sell
	};

	enum class TimeInForce : std::uint8_t
	{
		Gtc,
		Ioc,
		Fok,
		PostOnly
	};

	enum class RejectReason : std::uint8_t
	{
		UnknownMarket,
		MarketHalted,
		UnknownAccount,
		UnknownAsset,
		InvalidPrice,
		InvalidQuantity,
		InvalidAmount,
		FeeLimitTooLow,
		FeeLimitTooHigh,
		Expired,
		ExpiryTooFar,
		DuplicateOrder,
		TooManyOpenOrders,
		InsufficientBalance,
		PostOnlyWouldTake,
		FokNotFillable,
		UnknownOrder,
		DuplicateAsset,
		InvalidAsset,
		DuplicateMarket,
		InvalidMarket
	};

	enum class DoneReason : std::uint8_t
	{
		Filled,
		Cancelled,
		Expired,
		IocRemainderCancelled,
		SelfTradePrevented,
		ChainCancelled,
		ForcedExit
	};

	enum class MarketStatus : std::uint8_t
	{
		Open,
		Halted
	};

	enum class CommandType : std::uint8_t
	{
		AddAsset,
		AddMarket,
		SetMarketStatus,
		SetMarketFees
	};

	struct Asset
	{
		AssetId id{};
		std::string symbol{};
		std::uint8_t decimals{};

		bool operator==(const Asset&) const = default;
	};

	struct MarketConfig
	{
		MarketId id{};
		AssetId baseAsset{};
		AssetId quoteAsset{};
		Amount lotSize{};
		Amount tickSize{};
		Amount k{};
		Quantity minQuantity{};
		Quantity maxQuantity{};
		Price minPrice{};
		Price maxPrice{};
		Bps takerFeeBps{};
		Bps makerFeeBps{};

		bool operator==(const MarketConfig&) const = default;
	};
}
