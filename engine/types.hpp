#pragma once

#include <array>
#include <cstdint>

namespace equili
{
	using Price = std::int64_t;
	using Quantity = std::int64_t;
	using Amount = unsigned __int128;
	using Bps = std::uint16_t;
	using AssetId = std::uint16_t;
	using MarketId = std::uint16_t;
	using OrderId = std::uint64_t;
	using TradeId = std::uint64_t;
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
		UnknownAccount,
		InvalidPrice,
		InvalidQuantity,
		FeeLimitTooLow,
		FeeLimitTooHigh,
		InsufficientBalance,
		PostOnlyWouldTake,
		FokNotFillable,
		UnknownOrder
	};

	enum class DoneReason : std::uint8_t
	{
		Filled,
		Cancelled,
		IocRemainderCancelled,
		SelfTradePrevented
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
	};

}
