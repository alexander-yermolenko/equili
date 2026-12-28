#include "matching_engine.hpp"
#include "units.hpp"

#include <benchmark/benchmark.h>

#include <cstddef>
#include <cstdint>
#include <variant>
#include <vector>

namespace
{
	constexpr equili::Time TwoMinutes{120'000};
	constexpr equili::Time Month{2'500'000'000};

	equili::Address AddressOf(const std::uint8_t number)
	{
		equili::Address address{};
		address[19] = number;
		return address;
	}

	equili::Hash HashOf(std::uint64_t number)
	{
		equili::Hash hash{};
		for (std::size_t i{}; i < 8; ++i)
		{
			hash[i] = static_cast<std::uint8_t>(number);
			number >>= 8;
		}
		return hash;
	}

	class Exchange
	{
	public:
		Exchange()
		{
			Send(equili::Init{.engineVersion = equili::EngineVersion, .feeAccount = AddressOf(255), .expiryMarginMs = 60'000, .maxOrderLifetimeMs = 2'592'000'000, .maxOpenOrders = 1'000'000});
			Send(equili::AddAsset{.assetId = 1, .symbol = "ETH", .decimals = 18});
			Send(equili::AddAsset{.assetId = 2, .symbol = "USDC", .decimals = 6});
			Send(equili::AddMarket{.market = {.id = 1, .baseAsset = 1, .quoteAsset = 2, .lotSize = equili::Pow10(14), .tickSize = equili::Pow10(4), .minQuantity = 1, .maxQuantity = 1'000'000'000, .minPrice = 1, .maxPrice = 1'000'000'000, .takerFeeBps = 10}});
			Send(equili::SetMarketStatus{.marketId = 1, .status = equili::MarketStatus::Open});
			Send(equili::Deposit{.chainEventId = 1, .account = AddressOf(1), .asset = 1, .amount = equili::Pow10(36)});
			Send(equili::Deposit{.chainEventId = 2, .account = AddressOf(1), .asset = 2, .amount = equili::Pow10(36)});
			Send(equili::Deposit{.chainEventId = 3, .account = AddressOf(2), .asset = 1, .amount = equili::Pow10(36)});
			Send(equili::Deposit{.chainEventId = 4, .account = AddressOf(2), .asset = 2, .amount = equili::Pow10(36)});
		}

		std::vector<equili::Event> Send(const equili::CommandBody& body)
		{
			++now;
			engine.Apply({.seq = ++seq, .timestamp = now, .body = body});
			return engine.TakeEvents();
		}

		std::vector<equili::Event> Order(const std::uint8_t account, const equili::Side side, const equili::TimeInForce timeInForce, const equili::Price price, const equili::Time life)
		{
			return Send(equili::NewOrder{.account = AddressOf(account), .marketId = 1, .side = side, .timeInForce = timeInForce, .price = price, .quantity = 10'000, .maxFeeBps = 10, .expiresAt = now + life, .orderHash = HashOf(++orders)});
		}

	private:
		equili::MatchingEngine engine{};
		equili::Time now{};
		std::uint64_t seq{};
		std::uint64_t orders{};
	};

	void PlaceAndCancel(benchmark::State& state)
	{
		Exchange exchange{};
		for (std::int64_t i{}; i < state.range(0); ++i) exchange.Order(1, equili::Side::Buy, equili::TimeInForce::Gtc, 299'900 + i % 100, Month);

		for (auto _ : state)
		{
			const std::vector<equili::Event> placed{exchange.Order(2, equili::Side::Buy, equili::TimeInForce::Gtc, 299'950, TwoMinutes)};
			const equili::OrderId id{std::get<equili::OrderAccepted>(placed.front().body).orderId};
			benchmark::DoNotOptimize(exchange.Send(equili::CancelOrder{.account = AddressOf(2), .orderId = id}));
		}

		state.SetItemsProcessed(state.iterations() * 2);
	}
	BENCHMARK(PlaceAndCancel)->Arg(100)->Arg(10'000)->Arg(100'000);

	void Trade(benchmark::State& state)
	{
		Exchange exchange{};
		std::int64_t trades{};

		for (auto _ : state)
		{
			exchange.Order(1, equili::Side::Sell, equili::TimeInForce::Gtc, 300'000, TwoMinutes);
			const std::vector<equili::Event> events{exchange.Order(2, equili::Side::Buy, equili::TimeInForce::Ioc, 300'000, TwoMinutes)};
			for (const equili::Event& event : events)
			{
				if (std::holds_alternative<equili::Trade>(event.body)) ++trades;
			}
		}

		if (trades != state.iterations()) state.SkipWithError("some orders didn't trade");
		state.SetItemsProcessed(state.iterations() * 2);
	}
	BENCHMARK(Trade);
}
