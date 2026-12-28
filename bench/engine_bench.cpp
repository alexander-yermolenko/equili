#include "matching_engine.hpp"
#include "units.hpp"

#include <benchmark/benchmark.h>

#include <cstddef>
#include <cstdint>
#include <random>
#include <variant>
#include <vector>

namespace
{
	constexpr equili::Time TwoMinutes{120'000};
	constexpr equili::Time Day{86'400'000};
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
		explicit Exchange(const std::uint8_t accounts = 2)
		{
			Send(equili::Init{.engineVersion = equili::EngineVersion, .feeAccount = AddressOf(255), .expiryMarginMs = 60'000, .maxOrderLifetimeMs = 2'592'000'000, .maxOpenOrders = 1'000'000});
			Send(equili::AddAsset{.assetId = 1, .symbol = "ETH", .decimals = 18});
			Send(equili::AddAsset{.assetId = 2, .symbol = "USDC", .decimals = 6});
			Send(equili::AddMarket{.market = {.id = 1, .baseAsset = 1, .quoteAsset = 2, .lotSize = equili::Pow10(14), .tickSize = equili::Pow10(4), .minQuantity = 1, .maxQuantity = 1'000'000'000, .minPrice = 1, .maxPrice = 1'000'000'000, .takerFeeBps = 10}});
			Send(equili::SetMarketStatus{.marketId = 1, .status = equili::MarketStatus::Open});

			equili::ChainEventId deposits{};
			for (std::uint8_t account{1}; account <= accounts; ++account)
			{
				Send(equili::Deposit{.chainEventId = ++deposits, .account = AddressOf(account), .asset = 1, .amount = equili::Pow10(36)});
				Send(equili::Deposit{.chainEventId = ++deposits, .account = AddressOf(account), .asset = 2, .amount = equili::Pow10(36)});
			}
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

	struct Placed
	{
		std::uint8_t account{};
		equili::OrderId id{};
	};

	std::vector<equili::CommandBody> RandomCommands(const int count)
	{
		std::mt19937_64 random{42};
		std::vector<equili::CommandBody> commands{};
		std::vector<Placed> waiting{};
		equili::OrderId lastId{};

		for (int i{}; i < count; ++i)
		{
			const std::uint64_t dice{random() % 100};
			if (dice < 40 && !waiting.empty()) // 40%: cancel a random order
			{
				const std::size_t which{random() % waiting.size()};
				commands.push_back(equili::CancelOrder{.account = AddressOf(waiting[which].account), .orderId = waiting[which].id});
				waiting[which] = waiting.back();
				waiting.pop_back();
				continue;
			}

			const bool takes{dice >= 90}; // 10%: an order that trades at once
			const bool buys{random() % 2 == 0};
			const std::uint8_t account{static_cast<std::uint8_t>(1 + random() % 100)};
			const equili::Price away{static_cast<equili::Price>(random() % 200)};
			const equili::Quantity quantity{static_cast<equili::Quantity>(1 + random() % 20'000)};
			equili::Price price{buys ? 299'999 - away : 300'000 + away};
			if (takes) price = buys ? 300'010 : 299'989;

			commands.push_back(equili::NewOrder{.account = AddressOf(account), .marketId = 1, .side = buys ? equili::Side::Buy : equili::Side::Sell, .timeInForce = takes ? equili::TimeInForce::Ioc : equili::TimeInForce::Gtc, .price = price, .quantity = quantity, .maxFeeBps = 10, .expiresAt = Day, .orderHash = HashOf(++lastId)});
			if (!takes) waiting.push_back({.account = account, .id = lastId});
		}
		return commands;
	}

	void Mix(benchmark::State& state)
	{
		const std::vector<equili::CommandBody> commands{RandomCommands(200'000)};
		std::int64_t trades{};
		std::int64_t rejected{};

		for (auto _ : state)
		{
			Exchange exchange{100};
			trades = 0;
			for (const equili::CommandBody& command : commands)
			{
				const std::vector<equili::Event> events{exchange.Send(command)};
				for (const equili::Event& event : events)
				{
					if (std::holds_alternative<equili::Trade>(event.body)) ++trades;
					if (std::holds_alternative<equili::OrderRejected>(event.body)) ++rejected;
				}
			}
		}

		if (rejected != 0) state.SkipWithError("some orders were rejected");
		state.counters["trades"] = static_cast<double>(trades);
		state.SetItemsProcessed(state.iterations() * std::ssize(commands));
	}
	BENCHMARK(Mix)->Unit(benchmark::kMillisecond);
}
