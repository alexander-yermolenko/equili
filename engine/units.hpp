#pragma once

#include "types.hpp"

#include <optional>
#include <string>

namespace equili
{
	constexpr Amount Pow10(const int exponent)
	{
		Amount result{1};
		for (int i{}; i < exponent; ++i) result *= 10;
		return result;
	}

	constexpr std::optional<Amount> UnitFactor(const Amount lotSize, const Amount tickSize, const int baseDecimals)
	{
		const Amount fullSize{lotSize * tickSize};
		const Amount scale{Pow10(baseDecimals)};
		const Amount k{fullSize / scale};
		if (fullSize % scale) return std::nullopt;
		if (k < 1 || k > Pow10(12)) return std::nullopt;
		else return k;
	}

	constexpr Amount Notional(const MarketConfig& market, const Price price, const Quantity quantity)
	{
		return static_cast<Amount>(price * quantity) * market.k;
	}

	constexpr Amount BaseAmount(const MarketConfig& market, const Quantity quantity)
	{
		return static_cast<Amount>(quantity) * market.lotSize;
	}

	constexpr Amount Fee(const Amount notional, const Bps rate)
	{
		return notional * rate / 10'000;
	}

	constexpr Amount BuyLock(const MarketConfig& market, const Price price, const Quantity quantity, const Bps maxFeeBps)
	{
		const Amount notional{Notional(market, price, quantity)};
		return notional + Fee(notional, maxFeeBps);
	}

	inline std::string ToString(const Amount value)
	{
		if (value == 0) return "0";
		Amount rest{value};
		std::string digits{};
		while (rest > 0)
		{
			digits.push_back(static_cast<char>('0' + static_cast<int>(rest % 10)));
			rest /= 10;
		}
		return {digits.rbegin(), digits.rend()};
	}

}
