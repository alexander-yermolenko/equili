#include "codec.hpp"
#include "files.hpp"
#include "journal.hpp"
#include "matching_engine.hpp"
#include "sequencer.hpp"
#include "snapshot.hpp"
#include "units.hpp"

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

#include <sys/wait.h>
#include <unistd.h>

namespace
{
	int checks{};
	int failures{};

	void Check(const bool passed, const std::string& what)
	{
		++checks;
		if (passed) return;
		++failures;
		std::cout << "FAIL: " << what << '\n';
	}

	equili::Address AddressOf(const std::uint8_t number) // 0x00...01, 0x00...02 and so on, like the scenario runner
	{
		equili::Address address{};
		address[19] = number;
		return address;
	}

	equili::Hash HashOf(const std::uint8_t number) // a different order hash for every number
	{
		equili::Hash hash{};
		hash[0] = number;
		return hash;
	}

	equili::Address FeeAccount()
	{
		equili::Address fee{};
		fee.fill(0xFF);
		return fee;
	}

	equili::Init StandardInit() // the Init of the standard fixture (spec 4.4)
	{
		return {.engineVersion = equili::EngineVersion, .feeAccount = FeeAccount(), .expiryMarginMs = 60'000, .maxOrderLifetimeMs = 2'592'000'000, .maxOpenOrders = 1'000};
	}

	class TestEngine // one call per command, like the engine had before Apply: each call sends a command with the next seq
	{
	public:
		explicit TestEngine(const equili::Init& init = StandardInit())
		{
			Send(init);
			engine.TakeEvents(); // Initialized, which the tests don't look at
		}

		void AddAsset(const equili::AssetId id, const std::string& symbol, const std::uint8_t decimals) { Send(equili::AddAsset{.assetId = id, .symbol = symbol, .decimals = decimals}); }
		void AddMarket(const equili::MarketConfig& config) { Send(equili::AddMarket{.market = config}); }
		void SetMarketStatus(const equili::MarketId id, const equili::MarketStatus status) { Send(equili::SetMarketStatus{.marketId = id, .status = status}); }
		void SetMarketFees(const equili::MarketId id, const equili::Bps taker, const equili::Bps maker) { Send(equili::SetMarketFees{.marketId = id, .takerFeeBps = taker, .makerFeeBps = maker}); }
		void Deposit(const equili::ChainEventId id, const equili::Address& account, const equili::AssetId asset, const equili::Amount amount) { Send(equili::Deposit{.chainEventId = id, .account = account, .asset = asset, .amount = amount}); }
		void ChainCancel(const equili::ChainEventId id, const equili::Address& account, const equili::Hash& hash, const equili::Time expiresAt) { Send(equili::ChainCancel{.chainEventId = id, .account = account, .orderHash = hash, .expiresAt = expiresAt}); }
		void ChainWithdraw(const equili::ChainEventId id, const equili::Address& account, const equili::AssetId asset, const equili::Amount amount) { Send(equili::ChainWithdrawal{.chainEventId = id, .account = account, .asset = asset, .amount = amount}); }
		void Submit(const equili::NewOrder& order) { Send(order); }
		void Cancel(const equili::Address& account, const equili::OrderId id) { Send(equili::CancelOrder{.account = account, .orderId = id}); }
		void CancelAll(const equili::Address& account, const equili::MarketId marketId) { Send(equili::CancelAll{.account = account, .marketId = marketId}); }
		void Withdraw(const equili::WithdrawRequest& request) { Send(request); }
		void AdvanceTime(const equili::Time time)
		{
			now = time;
			Send(equili::TimeAdvance{});
		}

		std::vector<equili::Event> TakeEvents() // without LevelChanged and BalanceChanged, which most checks don't look at
		{
			std::vector<equili::Event> events{engine.TakeEvents()};
			std::erase_if(events, [](const equili::Event& event) { return std::holds_alternative<equili::LevelChanged>(event.body) || std::holds_alternative<equili::BalanceChanged>(event.body); });
			return events;
		}
		const equili::OrderBook* Book(const equili::MarketId id) const { return engine.Book(id); }
		const equili::Ledger& Balances() const { return engine.Balances(); }
		std::uint32_t OpenOrders(const equili::Address& account) const { return engine.OpenOrders(account); }

	private:
		void Send(const equili::CommandBody& body) { engine.Apply({.seq = ++seq, .timestamp = now, .body = body}); }

		equili::MatchingEngine engine{};
		std::uint64_t seq{};
		equili::Time now{};
	};

	constexpr equili::MarketConfig ethUsdc // the standard ETH/USDC market (spec 4.4)
	{
		.id = 1,
		.baseAsset = 1,
		.quoteAsset = 2,
		.lotSize = equili::Pow10(14),
		.tickSize = equili::Pow10(4),
		.k = 1,
		.minQuantity = 1,
		.maxQuantity = 1'000'000'000,
		.minPrice = 1,
		.maxPrice = 1'000'000'000,
		.takerFeeBps = 10,
		.makerFeeBps = 0
	};

	std::string Text(const std::optional<equili::Amount>& k)
	{
		return k.has_value() ? equili::ToString(*k) : "nothing";
	}

	std::string Describe(const std::vector<equili::Event>& events) // the events of one command, as short text
	{
		if (events.size() != 1) return std::to_string(events.size()) + " events";
		const equili::Event& event{events.front()};
		if (const auto* e{std::get_if<equili::AssetAdded>(&event.body)}) return "AssetAdded " + e->symbol;
		if (const auto* e{std::get_if<equili::MarketAdded>(&event.body)}) return "MarketAdded k=" + equili::ToString(e->market.k);
		if (const auto* e{std::get_if<equili::MarketFeesChanged>(&event.body)}) return "MarketFeesChanged " + std::to_string(e->takerFeeBps) + "/" + std::to_string(e->makerFeeBps);
		if (const auto* e{std::get_if<equili::MarketStatusChanged>(&event.body)}) return std::string{"MarketStatusChanged "} + equili::Name(e->status);
		if (const auto* e{std::get_if<equili::AdminRejected>(&event.body)}) return std::string{"AdminRejected "} + equili::Name(e->commandType) + " " + equili::Name(e->reason);
		if (const auto* e{std::get_if<equili::OrderRejected>(&event.body)}) return std::string{"OrderRejected "} + equili::Name(e->reason);
		return "another event";
	}

	void Expect(TestEngine& engine, const std::string& expected, const std::string& what)
	{
		const std::string actual{Describe(engine.TakeEvents())};
		Check(actual == expected, what + ": expected " + expected + ", got " + actual);
	}

	void ExpectFatal(const std::function<void()>& action, const std::string& what, const std::string& saying = "") // spec 14: the engine must stop
	{
		const std::filesystem::path printed{std::filesystem::temp_directory_path() / ("equili_fatal_" + std::to_string(getpid()) + ".txt")};
		std::cout.flush(); // the child gets a copy of everything still in the buffer, and would print it a second time
		const pid_t child{fork()}; // a copy of this process runs the action, so this one survives to check how it ended
		if (child == 0)
		{
			if (std::freopen(printed.c_str(), "w", stderr) == nullptr) std::_Exit(2); // the expected FATAL line goes to a file, out of the output, where the check can read it
			action();
			std::_Exit(0); // the engine carried on: that's the bug this check is looking for
		}
		int status{};
		waitpid(child, &status, 0);
		std::ifstream file{printed};
		const std::string message{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
		std::filesystem::remove(printed);
		const bool said{message.find(saying) != std::string::npos};
		Check(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT && said, what + ": the engine should have stopped with Fatal" + (saying.empty() ? "" : ", saying \"" + saying + "\", not \"" + message + "\""));
	}

	void TestUnitFactor()
	{
		const auto check{[](const std::optional<equili::Amount> actual, const std::optional<equili::Amount> expected, const std::string& what)
		{
			Check(actual == expected, "UnitFactor, " + what + ": expected " + Text(expected) + ", got " + Text(actual));
		}};
		using equili::Pow10;
		using equili::UnitFactor;

		check(UnitFactor(Pow10(14), Pow10(4), 18), 1, "ETH/USDC");
		check(UnitFactor(Pow10(4), Pow10(4), 8), 1, "BTC/USDC");
		check(UnitFactor(Pow10(26), Pow10(4), 18), Pow10(12), "the largest k allowed");
		check(UnitFactor(Pow10(27), Pow10(4), 18), std::nullopt, "k above 10^12");
		check(UnitFactor(Pow10(13), Pow10(4), 18), std::nullopt, "k = 0.1 is not whole");
		check(UnitFactor(0, Pow10(4), 18), std::nullopt, "lot 0");
		check(UnitFactor(Pow10(14), 0, 18), std::nullopt, "tick 0");
		check(UnitFactor(Pow10(30), Pow10(10), 36), Pow10(4), "36 decimals, where lot x tick = 10^40 doesn't fit in 128 bits");
		check(UnitFactor((equili::Amount{1} << 127) + 1, 2, 0), std::nullopt, "a lot of 2^127 + 1, where lot x tick wraps around to 2");
	}

	void TestAddAsset()
	{
		TestEngine engine{};
		engine.AddAsset(1, "ETH", 18);
		Expect(engine, "AssetAdded ETH", "a valid asset");
		engine.AddAsset(1, "WETH", 18);
		Expect(engine, "AdminRejected AddAsset DuplicateAsset", "an id that is taken");
		engine.AddAsset(0, "ZERO", 6);
		Expect(engine, "AdminRejected AddAsset InvalidAsset", "id 0");
		engine.AddAsset(2, "", 6);
		Expect(engine, "AdminRejected AddAsset InvalidAsset", "an empty symbol");
		engine.AddAsset(2, "ABCDEFGHIJKLMNOPQ", 6);
		Expect(engine, "AdminRejected AddAsset InvalidAsset", "a symbol of 17 characters");
		engine.AddAsset(2, "US$", 6);
		Expect(engine, "AdminRejected AddAsset InvalidAsset", "a symbol with $");
		engine.AddAsset(2, "BIG", 37);
		Expect(engine, "AdminRejected AddAsset InvalidAsset", "37 decimals");
		engine.AddAsset(2, "ABCDEFGHIJKLMNOP", 36);
		Expect(engine, "AssetAdded ABCDEFGHIJKLMNOP", "16 characters and 36 decimals, the largest allowed");
		engine.AddAsset(3, "a.b-c_9", 0);
		Expect(engine, "AssetAdded a.b-c_9", "every kind of character a symbol may have");
	}

	void TestAddMarket()
	{
		TestEngine engine{};
		engine.AddAsset(1, "ETH", 18);
		engine.AddAsset(2, "USDC", 6);
		engine.TakeEvents();

		const auto add{[&](const auto change, const std::string& expected, const std::string& what)
		{
			equili::MarketConfig config{ethUsdc};
			change(config);
			engine.AddMarket(config);
			Expect(engine, expected, what);
		}};
		const std::string unknownAsset{"AdminRejected AddMarket UnknownAsset"};
		const std::string invalid{"AdminRejected AddMarket InvalidMarket"};

		add([](equili::MarketConfig& c) { c.baseAsset = 9; }, unknownAsset, "an unknown base asset");
		add([](equili::MarketConfig& c) { c.quoteAsset = 9; }, unknownAsset, "an unknown quote asset");
		add([](equili::MarketConfig& c) { c.id = 0; }, invalid, "id 0");
		add([](equili::MarketConfig& c) { c.quoteAsset = 1; }, invalid, "the same asset on both sides");
		add([](equili::MarketConfig& c) { c.lotSize = 0; }, invalid, "lot 0");
		add([](equili::MarketConfig& c) { c.tickSize = 0; }, invalid, "tick 0");
		add([](equili::MarketConfig& c) { c.lotSize = equili::Pow10(13); }, invalid, "k = 0.1");
		add([](equili::MarketConfig& c) { c.minQuantity = 0; }, invalid, "minQuantity 0");
		add([](equili::MarketConfig& c) { c.minQuantity = 5; c.maxQuantity = 4; }, invalid, "minQuantity above maxQuantity");
		add([](equili::MarketConfig& c) { c.minPrice = -1; }, invalid, "a negative minPrice");
		add([](equili::MarketConfig& c) { c.maxPrice = 1'000'000'001; }, invalid, "maxPrice x maxQuantity above 10^18");
		add([](equili::MarketConfig& c) { c.maxQuantity = 1'000'000'000'001; c.maxPrice = 1; }, invalid, "maxQuantity above 10^12: a few such orders could overflow a level's total");
		engine.AddAsset(3, "BIG", 36);
		engine.TakeEvents();
		add([](equili::MarketConfig& c) { c.baseAsset = 3; c.lotSize = 100 * equili::Pow10(36); c.tickSize = 1; c.maxQuantity = 4; }, invalid, "maxQuantity x lotSize above 2^128 - 1: the lock of a sell order would wrap");
		add([](equili::MarketConfig& c) { c.takerFeeBps = 1'001; }, invalid, "a taker fee above 1000 bps");
		add([](equili::MarketConfig& c) { c.makerFeeBps = 1'001; }, invalid, "a maker fee above 1000 bps");
		Check(engine.Book(1) == nullptr, "a rejected market must not exist");

		add([](equili::MarketConfig& c) { c.k = 999; }, "MarketAdded k=1", "the engine works out k itself");
		Check(engine.Book(1) != nullptr, "an added market has a book");
		add([](equili::MarketConfig&) {}, "AdminRejected AddMarket DuplicateMarket", "an id that is taken");
		add([](equili::MarketConfig& c) { c.baseAsset = 9; }, "AdminRejected AddMarket DuplicateMarket", "DuplicateMarket comes before UnknownAsset");
		add([](equili::MarketConfig& c) { c.id = 2; c.takerFeeBps = 1'000; c.makerFeeBps = 1'000; }, "MarketAdded k=1", "fees of exactly 1000 bps");
		add([](equili::MarketConfig& c) { c.id = 3; c.maxQuantity = 1'000'000'000'000; c.maxPrice = 1'000'000; }, "MarketAdded k=1", "maxQuantity of exactly 10^12");
		add([](equili::MarketConfig& c) { c.id = 4; c.baseAsset = 3; c.lotSize = 100 * equili::Pow10(36); c.tickSize = 1; c.maxQuantity = 3; }, "MarketAdded k=100", "the most lots of that size that fit in an Amount");
	}

	void TestMarketStatus()
	{
		TestEngine engine{};
		engine.AddAsset(1, "ETH", 18);
		engine.AddAsset(2, "USDC", 6);
		engine.AddMarket(ethUsdc);
		engine.Deposit(1, AddressOf(1), 2, equili::Pow10(10)); // 10,000 USDC
		engine.TakeEvents();

		equili::NewOrder order{.account = AddressOf(1), .marketId = 1, .side = equili::Side::Buy, .timeInForce = equili::TimeInForce::Gtc, .price = 300'000, .quantity = 10'000, .maxFeeBps = 10, .expiresAt = 86'400'000}; // 1 ETH at 3000.00, good for a day
		engine.Submit(order);
		Expect(engine, "OrderRejected MarketHalted", "a new market starts halted");

		equili::NewOrder stranger{order};
		stranger.account = AddressOf(2); // has never deposited
		engine.Submit(stranger);
		Expect(engine, "OrderRejected MarketHalted", "MarketHalted comes before UnknownAccount");
		stranger.marketId = 7;
		engine.Submit(stranger);
		Expect(engine, "OrderRejected UnknownMarket", "UnknownMarket comes first");

		engine.SetMarketStatus(7, equili::MarketStatus::Open);
		Expect(engine, "AdminRejected SetMarketStatus UnknownMarket", "opening a market that doesn't exist");
		engine.SetMarketStatus(1, equili::MarketStatus::Open);
		Expect(engine, "MarketStatusChanged Open", "opening the market");

		stranger.marketId = 1;
		engine.Submit(stranger);
		Expect(engine, "OrderRejected UnknownAccount", "once the market is open, the account is checked");
		engine.Submit(order);
		const std::vector<equili::Event> events{engine.TakeEvents()};
		Check(events.size() == 2 && std::holds_alternative<equili::OrderAccepted>(events[0].body) && std::holds_alternative<equili::OrderRested>(events[1].body), "the open market takes the order");
	}

	void TestMarketFees()
	{
		TestEngine engine{};
		engine.AddAsset(1, "ETH", 18);
		engine.AddAsset(2, "USDC", 6);
		engine.AddMarket(ethUsdc);
		engine.TakeEvents();

		engine.SetMarketFees(9, 10, 0);
		Expect(engine, "AdminRejected SetMarketFees UnknownMarket", "fees for a market that doesn't exist");
		engine.SetMarketFees(1, 1'001, 0);
		Expect(engine, "AdminRejected SetMarketFees InvalidMarket", "a taker fee above 1000 bps");
		engine.SetMarketFees(1, 0, 1'001);
		Expect(engine, "AdminRejected SetMarketFees InvalidMarket", "a maker fee above 1000 bps");
		engine.SetMarketFees(1, 1'000, 1'000);
		Expect(engine, "MarketFeesChanged 1000/1000", "fees of exactly 1000 bps");
		engine.SetMarketFees(1, 30, 5);
		Expect(engine, "MarketFeesChanged 30/5", "a change while the market is halted");
		engine.SetMarketFees(1, 2'000, 0);
		engine.TakeEvents();

		engine.SetMarketStatus(1, equili::MarketStatus::Open);
		engine.Deposit(1, AddressOf(1), 2, equili::Pow10(10)); // 10,000 USDC
		engine.TakeEvents();
		const auto submit{[&](const std::uint8_t hash, const equili::Bps maxFeeBps) // a resting buy at 3000.00: "accepted" or the reject reason
		{
			engine.Submit({.account = AddressOf(1), .marketId = 1, .side = equili::Side::Buy, .timeInForce = equili::TimeInForce::Gtc, .price = 300'000, .quantity = 10'000, .maxFeeBps = maxFeeBps, .expiresAt = 86'400'000, .orderHash = HashOf(hash)});
			const std::vector<equili::Event> events{engine.TakeEvents()};
			if (const auto* rejected{std::get_if<equili::OrderRejected>(&events.front().body)}) return std::string{equili::Name(rejected->reason)};
			return std::string{"accepted"};
		}};
		Check(submit(1, 29) == "FeeLimitTooLow", "a rejected change leaves the fees as they were, so 30 still applies");
		Check(submit(2, 30) == "accepted", "and a maxFeeBps of 30 is enough");
	}

	void TestOrderExpiry()
	{
		TestEngine engine{};
		engine.AddAsset(1, "ETH", 18);
		engine.AddAsset(2, "USDC", 6);
		engine.AddMarket(ethUsdc);
		engine.SetMarketStatus(1, equili::MarketStatus::Open);
		engine.Deposit(1, AddressOf(1), 2, equili::Pow10(10)); // 10,000 USDC
		engine.AdvanceTime(1'000);
		engine.TakeEvents();

		std::uint8_t hashes{};
		const auto submit{[&](const equili::Time expiresAt, const equili::Quantity quantity = 10'000, const equili::Bps maxFeeBps = 10) // an IOC buy at 3000.00: "accepted" or the reject reason
		{
			engine.Submit({.account = AddressOf(1), .marketId = 1, .side = equili::Side::Buy, .timeInForce = equili::TimeInForce::Ioc, .price = 300'000, .quantity = quantity, .maxFeeBps = maxFeeBps, .expiresAt = expiresAt, .orderHash = HashOf(++hashes)});
			const std::vector<equili::Event> events{engine.TakeEvents()};
			if (const auto* rejected{std::get_if<equili::OrderRejected>(&events.front().body)}) return std::string{equili::Name(rejected->reason)};
			return std::string{"accepted"};
		}};
		const equili::Time lifetime{2'592'000'000};

		Check(submit(61'000) == "Expired", "an effective expiry (expiresAt - margin) equal to now");
		Check(submit(61'001) == "accepted", "an effective expiry 1 ms after now");
		Check(submit(1'000) == "Expired", "expiresAt equal to now");
		Check(submit(std::numeric_limits<equili::Time>::min()) == "Expired", "the smallest possible expiresAt");
		Check(submit(1'000 + lifetime) == "accepted", "a lifetime of exactly maxOrderLifetimeMs");
		Check(submit(1'001 + lifetime) == "ExpiryTooFar", "a lifetime 1 ms too long");
		Check(submit(std::numeric_limits<equili::Time>::max()) == "ExpiryTooFar", "the largest possible expiresAt");
		Check(submit(0, 10'000, 5) == "FeeLimitTooLow", "FeeLimitTooLow comes before Expired");
		Check(submit(0, 1'000'000) == "Expired", "Expired comes before InsufficientBalance");
	}

	void TestChainCancelHashes()
	{
		TestEngine engine{};
		engine.AddAsset(1, "ETH", 18);
		engine.AddAsset(2, "USDC", 6);
		engine.AddMarket(ethUsdc);
		engine.SetMarketStatus(1, equili::MarketStatus::Open);
		engine.Deposit(1, AddressOf(1), 2, equili::Pow10(10)); // 10,000 USDC
		engine.TakeEvents();

		const auto submit{[&](const std::uint8_t hash, const equili::Time expiresAt) // an IOC buy at 3000.00: "accepted" or the reject reason
		{
			engine.Submit({.account = AddressOf(1), .marketId = 1, .side = equili::Side::Buy, .timeInForce = equili::TimeInForce::Ioc, .price = 300'000, .quantity = 10'000, .maxFeeBps = 10, .expiresAt = expiresAt, .orderHash = HashOf(hash)});
			const std::vector<equili::Event> events{engine.TakeEvents()};
			if (const auto* rejected{std::get_if<equili::OrderRejected>(&events.front().body)}) return std::string{equili::Name(rejected->reason)};
			return std::string{"accepted"};
		}};
		const auto chainCancel{[&](const equili::ChainEventId id, const std::uint8_t hash, const equili::Time expiresAt) // the cancelled order id, or 0
		{
			engine.ChainCancel(id, AddressOf(1), HashOf(hash), expiresAt);
			const std::vector<equili::Event> events{engine.TakeEvents()};
			const auto* applied{std::get_if<equili::ChainCancelApplied>(&events.back().body)};
			return applied == nullptr ? equili::OrderId{999} : applied->cancelledOrderId;
		}};

		Check(chainCancel(2, 1, 500'000) == 0, "a chain cancel of a hash the engine has never seen");
		Check(submit(1, 400'000) == "DuplicateOrder", "that hash is blocked from then on");

		Check(submit(2, 200'000) == "accepted", "an order whose hash stays seen until 200000");
		Check(chainCancel(3, 2, 100'000) == 0, "a chain cancel with an earlier expiry than the order's");
		engine.AdvanceTime(150'000);
		engine.TakeEvents();
		Check(submit(2, 300'000) == "DuplicateOrder", "the later expiry, 200000, is the one kept");
		engine.AdvanceTime(200'000);
		engine.TakeEvents();
		Check(submit(2, 300'000) == "accepted", "at time 200000 the hash is dropped");
	}

	void TestOpenOrderLimit()
	{
		equili::Init config{StandardInit()};
		config.maxOpenOrders = 2;
		TestEngine engine{config};
		equili::MarketConfig btcUsdc{ethUsdc};
		btcUsdc.id = 2;
		btcUsdc.baseAsset = 3;
		btcUsdc.lotSize = equili::Pow10(4);
		engine.AddAsset(1, "ETH", 18);
		engine.AddAsset(2, "USDC", 6);
		engine.AddAsset(3, "BTC", 8);
		engine.AddMarket(ethUsdc);
		engine.AddMarket(btcUsdc);
		engine.SetMarketStatus(1, equili::MarketStatus::Open);
		engine.SetMarketStatus(2, equili::MarketStatus::Open);
		engine.Deposit(1, AddressOf(1), 2, equili::Pow10(11)); // A: 100,000 USDC
		engine.Deposit(2, AddressOf(2), 1, equili::Pow10(19)); // B: 10 ETH
		engine.TakeEvents();

		const equili::Side buy{equili::Side::Buy};
		const equili::Side sell{equili::Side::Sell};
		const equili::TimeInForce gtc{equili::TimeInForce::Gtc};
		const equili::TimeInForce ioc{equili::TimeInForce::Ioc};
		equili::Time time{};
		std::uint8_t hashes{};
		equili::OrderId lastAccepted{};
		const auto submit{[&](const std::uint8_t account, const equili::MarketId market, const equili::Side side, const equili::TimeInForce timeInForce, const equili::Price price, const equili::Quantity quantity = 10'000, const std::uint8_t hash = 0) // "accepted" or the reject reason
		{
			engine.Submit({.account = AddressOf(account), .marketId = market, .side = side, .timeInForce = timeInForce, .price = price, .quantity = quantity, .maxFeeBps = 10, .expiresAt = time + 86'400'000, .orderHash = HashOf(hash == 0 ? ++hashes : hash)});
			const std::vector<equili::Event> events{engine.TakeEvents()};
			if (const auto* rejected{std::get_if<equili::OrderRejected>(&events.front().body)}) return std::string{equili::Name(rejected->reason)};
			lastAccepted = std::get<equili::OrderAccepted>(events.front().body).orderId;
			return std::string{"accepted"};
		}};

		Check(submit(1, 1, buy, gtc, 290'000) == "accepted", "a first resting order");
		Check(submit(1, 2, buy, gtc, 290'000) == "accepted", "a second one, in the other market");
		Check(engine.OpenOrders(AddressOf(1)) == 2, "two open orders");
		Check(submit(1, 1, buy, gtc, 290'000) == "TooManyOpenOrders", "a third, because the limit counts all markets together");
		Check(submit(1, 1, buy, equili::TimeInForce::PostOnly, 290'000) == "TooManyOpenOrders", "PostOnly counts too");
		Check(submit(1, 1, buy, ioc, 290'000) == "accepted", "Ioc never rests, so it isn't limited");
		Check(submit(1, 1, buy, equili::TimeInForce::Fok, 290'000) == "FokNotFillable", "neither is Fok, which fails later for its own reason");
		Check(submit(1, 1, buy, gtc, 290'000, 10'000, 1) == "DuplicateOrder", "DuplicateOrder comes before TooManyOpenOrders");
		Check(submit(1, 1, buy, gtc, 290'000, 10'000'000) == "TooManyOpenOrders", "TooManyOpenOrders comes before InsufficientBalance");

		Check(submit(2, 1, sell, gtc, 300'000) == "accepted", "another account has its own count");
		Check(submit(1, 1, buy, gtc, 300'000) == "TooManyOpenOrders", "a Gtc order that would fill completely is still checked");
		Check(submit(1, 1, buy, ioc, 300'000) == "accepted", "the same order as Ioc fills B's ask");

		Check(submit(2, 1, sell, ioc, 290'000) == "accepted", "B fills A's first order");
		Check(submit(1, 1, buy, gtc, 280'000) == "accepted", "so a filled order frees its slot");
		Check(submit(1, 1, buy, gtc, 280'000) == "TooManyOpenOrders", "and only one slot");
		engine.Cancel(AddressOf(1), lastAccepted);
		engine.TakeEvents();
		Check(submit(1, 1, buy, gtc, 280'000) == "accepted", "a cancelled order frees its slot");

		time = 86'340'000; // the effective expiry of both of A's resting orders
		engine.AdvanceTime(time);
		engine.TakeEvents();
		Check(engine.OpenOrders(AddressOf(1)) == 0, "expired orders free their slots");
		Check(submit(1, 1, buy, gtc, 280'000) == "accepted" && submit(1, 2, buy, gtc, 280'000) == "accepted", "so two orders fit again");
	}

	void TestWithdraw()
	{
		TestEngine engine{};
		engine.AddAsset(2, "USDC", 6);
		engine.Deposit(1, AddressOf(1), 2, 5'000'000); // 5 USDC
		engine.TakeEvents();

		const auto withdraw{[&](const std::uint8_t account, const equili::AssetId asset, const equili::Amount amount) // the outcome as short text
		{
			engine.Withdraw({.account = AddressOf(account), .asset = asset, .amount = amount, .requestId = 7});
			const std::vector<equili::Event> events{engine.TakeEvents()};
			if (events.size() != 1) return std::to_string(events.size()) + " events";
			if (const auto* e{std::get_if<equili::WithdrawalApproved>(&events.front().body)}) return "approved #" + std::to_string(e->withdrawalId) + " " + equili::ToString(e->amount);
			if (const auto* e{std::get_if<equili::WithdrawalRejected>(&events.front().body)}) return std::string{equili::Name(e->reason)} + (e->requestId == 7 ? "" : " without its requestId");
			return std::string{"another event"};
		}};

		Check(withdraw(2, 9, 0) == "UnknownAccount", "the account is checked first");
		Check(withdraw(1, 9, 0) == "UnknownAsset", "then the asset");
		Check(withdraw(1, 2, 0) == "InvalidAmount", "then the amount");
		Check(withdraw(1, 2, 5'000'001) == "InsufficientBalance", "then the available balance");
		Check(withdraw(1, 2, 2'000'000) == "approved #1 2000000", "a withdrawal within the balance");
		Check(withdraw(1, 2, 3'000'000) == "approved #2 3000000", "withdrawing exactly what is left");
		Check(withdraw(1, 2, 1) == "InsufficientBalance", "an emptied account");
		Check(engine.Balances().Get(AddressOf(1), 2).available == 0, "the balance is 0 after both withdrawals");
	}

	void TestCancelAll()
	{
		TestEngine engine{};
		engine.CancelAll(AddressOf(1), 77);
		const std::vector<equili::Event> events{engine.TakeEvents()};
		const auto* done{events.size() == 1 ? std::get_if<equili::CancelAllDone>(&events.front().body) : nullptr};
		Check(done != nullptr && done->marketId == 77 && done->cancelledCount == 0, "CancelAll is never rejected, not even for a market that doesn't exist");
	}

	void TestChangeTracking()
	{
		equili::Ledger ledger{};
		ledger.Credit(AddressOf(2), 1, 7);
		ledger.Credit(AddressOf(1), 2, 100);
		std::vector<equili::BalanceChange> balances{ledger.TakeChanges()};
		Check(balances.size() == 2 && balances[0].account == AddressOf(1) && balances[1].account == AddressOf(2), "two new balances, sorted by account");
		ledger.Lock(AddressOf(1), 2, 40);
		ledger.Unlock(AddressOf(1), 2, 40);
		Check(ledger.TakeChanges().empty(), "a lock and an unlock of the same amount change nothing");
		ledger.Lock(AddressOf(1), 2, 40);
		ledger.Unlock(AddressOf(1), 2, 10);
		balances = ledger.TakeChanges();
		Check(balances.size() == 1 && balances[0].balance == equili::Balance{.available = 70, .locked = 30}, "only the final state is reported");

		equili::OrderBook book{};
		const auto order{[](const equili::OrderId id, const equili::Side side, const equili::Price price)
		{
			return equili::Order{.id = id, .account = AddressOf(1), .side = side, .price = price, .quantity = 5, .remaining = 5};
		}};
		book.Add(order(1, equili::Side::Buy, 100));
		book.Cancel(1);
		Check(book.TakeChanges().empty(), "a level that comes and goes within one command");
		book.Add(order(2, equili::Side::Sell, 105));
		book.Add(order(3, equili::Side::Buy, 100));
		book.Add(order(4, equili::Side::Sell, 104));
		book.Add(order(5, equili::Side::Buy, 101));
		const std::vector<equili::LevelChange> levels{book.TakeChanges()};
		Check(levels.size() == 4 && levels[0].price == 101 && levels[1].price == 100 && levels[2].price == 104 && levels[3].price == 105, "bids best first, then asks best first");
		book.FillBest(equili::Side::Sell, 5);
		const std::vector<equili::LevelChange> filled{book.TakeChanges()};
		Check(filled.size() == 1 && filled[0].price == 104 && filled[0].totalQuantity == 0 && filled[0].orderCount == 0, "a level that empties reports 0 and 0");
	}

	void TestCommands()
	{
		equili::MatchingEngine engine{};
		engine.Apply({.seq = 1, .timestamp = 0, .body = StandardInit()});
		const std::vector<equili::Event> events{engine.TakeEvents()};
		const auto* initialized{events.size() == 1 ? std::get_if<equili::Initialized>(&events.front().body) : nullptr};
		Check(initialized != nullptr && initialized->engineVersion == equili::EngineVersion, "Init emits Initialized with the engine version");
		Check(engine.Balances().HasAccount(FeeAccount()), "Init creates the fee account");

		engine.Apply({.seq = 2, .timestamp = 0, .body = equili::AddAsset{.assetId = 2, .symbol = "USDC", .decimals = 6}});
		engine.Apply({.seq = 3, .timestamp = 5'000, .body = equili::WithdrawRequest{.account = FeeAccount(), .asset = 2, .amount = 1}});
		const std::vector<equili::Event> withdrawal{engine.TakeEvents()};
		const auto* rejected{withdrawal.size() == 2 ? std::get_if<equili::WithdrawalRejected>(&withdrawal.back().body) : nullptr};
		Check(rejected != nullptr && rejected->reason == equili::RejectReason::InsufficientBalance, "so the fee account is known before it earns anything");
	}

	std::vector<equili::Command> EveryCommand() // one of each kind, every field set, and no two fields of one command alike, so a field that goes missing or swaps places shows
	{
		equili::Hash hash{HashOf(7)};
		hash[31] = 0xAB;
		const equili::MarketConfig market{.id = 3, .baseAsset = 4, .quoteAsset = 5, .lotSize = equili::Pow10(20) + 6, .tickSize = 7, .minQuantity = 8, .maxQuantity = 9, .minPrice = 10, .maxPrice = 11, .takerFeeBps = 12, .makerFeeBps = 13};
		return
		{
			{.seq = 1, .timestamp = 100, .body = equili::Init{.engineVersion = 1, .feeAccount = FeeAccount(), .expiryMarginMs = 60'000, .maxOrderLifetimeMs = 2'592'000'000, .maxOpenOrders = 1'000}},
			{.seq = 2, .timestamp = 200, .body = equili::AddAsset{.assetId = 9, .symbol = "wstETH.e", .decimals = 18}},
			{.seq = 3, .timestamp = 300, .body = equili::AddMarket{.market = market}},
			{.seq = 4, .timestamp = 400, .body = equili::SetMarketStatus{.marketId = 3, .status = equili::MarketStatus::Halted}},
			{.seq = 5, .timestamp = 500, .body = equili::SetMarketFees{.marketId = 3, .takerFeeBps = 25, .makerFeeBps = 5}},
			{.seq = 6, .timestamp = 600, .body = equili::Deposit{.chainEventId = 1, .account = AddressOf(1), .asset = 2, .amount = equili::Pow10(30) + 1}},
			{.seq = 7, .timestamp = 700, .body = equili::ChainCancel{.chainEventId = 2, .account = AddressOf(2), .orderHash = hash, .expiresAt = 86'400'000}},
			{.seq = 8, .timestamp = 800, .body = equili::ChainWithdrawal{.chainEventId = 3, .account = AddressOf(3), .asset = 4, .amount = 5}},
			{.seq = 9, .timestamp = 900, .body = equili::NewOrder{.account = AddressOf(4), .marketId = 2, .side = equili::Side::Sell, .timeInForce = equili::TimeInForce::PostOnly, .price = 315'025, .quantity = 20'000, .maxFeeBps = 10, .expiresAt = 3'600'000, .orderHash = hash, .clientOrderId = 42}},
			{.seq = 10, .timestamp = 1'000, .body = equili::CancelOrder{.account = AddressOf(5), .orderId = 77}},
			{.seq = 11, .timestamp = 1'100, .body = equili::CancelAll{.account = AddressOf(6), .marketId = 2}},
			{.seq = 12, .timestamp = 1'200, .body = equili::WithdrawRequest{.account = AddressOf(7), .asset = 3, .amount = 1'500, .requestId = 99}},
			{.seq = 13, .timestamp = 1'300, .body = equili::TimeAdvance{}}
		};
	}

	std::uint64_t Fingerprint(const equili::Bytes& bytes) // 64-bit FNV-1a: change any byte and the result changes
	{
		std::uint64_t hash{0xCBF29CE484222325};
		for (const std::uint8_t byte : bytes) hash = (hash ^ byte) * 0x100000001B3;
		return hash;
	}

	bool RoundTrips(const equili::Command& command)
	{
		const std::optional<equili::Command> decoded{equili::Decode(equili::Encode(command))};
		return decoded.has_value() && *decoded == command;
	}

	bool Decodes(const equili::Bytes& bytes)
	{
		return equili::Decode(bytes).has_value();
	}

	void TestCodec()
	{
		const char* names[]{"Init", "AddAsset", "AddMarket", "SetMarketStatus", "SetMarketFees", "Deposit", "ChainCancel", "ChainWithdrawal", "NewOrder", "CancelOrder", "CancelAll", "WithdrawRequest", "TimeAdvance"};
		const std::vector<equili::Command> commands{EveryCommand()};
		Check(commands.size() == std::variant_size_v<equili::CommandBody>, "the test has one command of every kind");
		for (const equili::Command& command : commands)
		{
			Check(command.body.index() == command.seq - 1, std::string{"command "} + std::to_string(command.seq) + " is the next kind");
			Check(RoundTrips(command), std::string{names[command.body.index()]} + " comes back from Encode and Decode unchanged");
		}

		equili::Bytes all{};
		for (const equili::Command& command : commands)
		{
			const equili::Bytes bytes{equili::Encode(command)};
			all.insert(all.end(), bytes.begin(), bytes.end());
		}
		Check(all.size() == 709 && Fingerprint(all) == 0x3FAB26472F39B2EC, "all 13 commands encode to exactly the reference bytes: a field in another order or of another size changes the journal format");

		const equili::Bytes cancel{equili::Encode({.seq = 1, .timestamp = 2, .body = equili::CancelOrder{.account = AddressOf(5), .orderId = 258}})};
		equili::Bytes expected{1, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 9}; // seq 1, timestamp 2, type 9: CancelOrder is the variant's 10th kind
		expected.insert(expected.end(), 19, 0); // the account, 0x00...05
		expected.push_back(5);
		expected.insert(expected.end(), {2, 1, 0, 0, 0, 0, 0, 0}); // orderId 258 is 0x0102, lowest byte first
		Check(cancel == expected, "a CancelOrder's bytes are seq, timestamp, type, account, orderId, each number lowest byte first");

		const equili::Bytes minusOne{equili::Encode({.seq = 1, .timestamp = -1, .body = equili::TimeAdvance{}})};
		Check(minusOne.size() == 17 && minusOne[8] == 0xFF && minusOne[15] == 0xFF && minusOne[16] == 12, "a negative int64 is written in two's complement: -1 is eight 0xFF bytes");

		equili::Command extremes{commands[8]};
		auto& order{std::get<equili::NewOrder>(extremes.body)};
		order.price = std::numeric_limits<std::int64_t>::min();
		order.quantity = std::numeric_limits<std::int64_t>::max();
		order.expiresAt = -1;
		extremes.seq = std::numeric_limits<std::uint64_t>::max();
		Check(RoundTrips(extremes), "the smallest and largest int64 and uint64 come back unchanged");
		equili::Command biggest{commands[5]};
		std::get<equili::Deposit>(biggest.body).amount = ~equili::Amount{};
		Check(RoundTrips(biggest), "the largest uint128 amount comes back unchanged");

		equili::Command noSymbol{commands[1]};
		std::get<equili::AddAsset>(noSymbol.body).symbol = "";
		Check(RoundTrips(noSymbol), "an empty symbol comes back unchanged");
		equili::Command longSymbol{commands[1]};
		std::get<equili::AddAsset>(longSymbol.body).symbol = std::string(300, 'x');
		Check(RoundTrips(longSymbol), "a 300-character symbol comes back unchanged: the codec writes what it gets and the engine rejects it");

		const equili::Bytes newOrder{equili::Encode(commands[8])};
		int prefixesDecoded{};
		for (std::size_t size{}; size < newOrder.size(); ++size)
		{
			if (equili::Decode(std::span{newOrder}.first(size)).has_value()) ++prefixesDecoded;
		}
		Check(prefixesDecoded == 0, "a command cut short at any byte doesn't decode");
		equili::Bytes longer{newOrder};
		longer.push_back(0);
		Check(!Decodes(longer), "a command with a byte left over doesn't decode");
		Check(!Decodes({}), "no bytes at all don't decode");

		equili::Bytes type{equili::Encode(commands[0])};
		type[16] = 13;
		Check(!Decodes(type), "type 13 doesn't decode, even with an Init's fields after it: there are 13 kinds, 0 to 12");
		type[16] = 0xFF;
		Check(!Decodes(type), "type 255 doesn't decode");

		const std::size_t sideAt{17 + 20 + 2}; // after the header, the account and the marketId
		equili::Bytes side{newOrder};
		side[sideAt] = 0;
		Check(Decodes(side), "side 0 is Buy");
		side[sideAt] = 2;
		Check(!Decodes(side), "side 2 doesn't decode: only Buy and Sell exist");
		equili::Bytes timeInForce{newOrder};
		timeInForce[sideAt + 1] = 4;
		Check(!Decodes(timeInForce), "timeInForce 4 doesn't decode: there are 4, 0 to 3");
		equili::Bytes status{equili::Encode(commands[3])};
		status[17 + 2] = 2;
		Check(!Decodes(status), "market status 2 doesn't decode: only Open and Halted exist");

		equili::Bytes symbol{equili::Encode(commands[1])};
		symbol[19] = symbol[20] = symbol[21] = symbol[22] = 0xFF; // the symbol's length, now 4,294,967,295 bytes
		Check(!Decodes(symbol), "a string longer than the bytes that are left doesn't decode, and nothing gets allocated for it");

		const equili::Bytes three{1, 2, 3};
		equili::Reader reader{three};
		std::uint16_t first{};
		std::uint16_t second{};
		reader >> first;
		Check(!reader.Failed() && first == 0x0201 && !reader.AtEnd(), "a Reader reads numbers lowest byte first");
		reader >> second;
		Check(reader.Failed() && second == 0, "reading past the end fails and gives 0");
		std::uint8_t after{};
		reader >> after;
		Check(reader.Failed() && after == 0, "and once a Reader has failed, it stays failed");

		equili::Writer writer{};
		writer << std::string{"ETH"};
		const equili::Bytes eth{writer.Take()};
		Check(eth == equili::Bytes{3, 0, 0, 0, 'E', 'T', 'H'}, "a string is its length as a uint32, then its bytes");
		std::string text{"previous"};
		equili::Reader again{eth};
		again >> text;
		Check(!again.Failed() && again.AtEnd() && text == "ETH", "reading a string replaces what was there");
		Check(writer.Take().empty(), "Take leaves the Writer empty, ready for the next command");
	}

	struct JournalImage // a journal built in memory, and where each of its records ends
	{
		equili::Bytes bytes{};
		std::vector<std::size_t> ends{}; // ends[0] is the end of the file header, ends[n] the end of record n
	};

	JournalImage BuildJournal(const std::vector<equili::Command>& commands)
	{
		JournalImage image{.bytes = {equili::JournalHeader.begin(), equili::JournalHeader.end()}, .ends = {equili::JournalHeader.size()}};
		for (const equili::Command& command : commands)
		{
			const equili::Bytes record{equili::Frame(command)};
			image.bytes.insert(image.bytes.end(), record.begin(), record.end());
			image.ends.push_back(image.bytes.size());
		}
		return image;
	}

	bool Reads(const equili::JournalContents& journal, const equili::JournalStatus status, const std::vector<equili::Command>& commands, const std::size_t validBytes)
	{
		const bool problemShown{(status == equili::JournalStatus::Complete) == journal.problem.empty()};
		return journal.status == status && journal.commands == commands && journal.validBytes == validBytes && problemShown;
	}

	std::vector<equili::Command> FirstCommands(const std::vector<equili::Command>& commands, const std::size_t count)
	{
		return {commands.begin(), commands.begin() + static_cast<std::ptrdiff_t>(count)};
	}

	equili::Bytes FileBytes(const std::filesystem::path& path)
	{
		std::ifstream file{path, std::ios::binary};
		return {std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
	}

	void TestJournal()
	{
		using equili::JournalStatus;
		const std::string check{"123456789"};
		const equili::Bytes checkBytes{check.begin(), check.end()};
		Check(equili::Crc32c(checkBytes) == 0xE3069283, "CRC-32C of \"123456789\" is 0xE3069283, the standard check value");
		Check(equili::Crc32c({}) == 0, "CRC-32C of no bytes is 0");

		const std::vector<equili::Command> commands{EveryCommand()};
		const JournalImage image{BuildJournal(commands)};
		const equili::Bytes& journal{image.bytes};
		const std::vector<std::size_t>& ends{image.ends};

		const equili::Bytes record{equili::Frame(commands[9])};
		const equili::Bytes payload{equili::Encode(commands[9])};
		equili::Bytes expected{45, 0, 0, 0}; // the CancelOrder's payload is 45 bytes
		equili::Writer checksums{};
		checksums << equili::Crc32c(expected) << equili::Crc32c(payload);
		const equili::Bytes checksumBytes{checksums.Take()};
		expected.insert(expected.end(), checksumBytes.begin(), checksumBytes.end());
		expected.insert(expected.end(), payload.begin(), payload.end());
		Check(record == expected, "a record is its payload's length, the length's checksum, the payload's checksum, then the payload");

		Check(Reads(equili::ParseJournal(journal), JournalStatus::Complete, commands, journal.size()), "a whole journal gives back every command, and its whole records end where the file ends");
		Check(Reads(equili::ParseJournal({}), JournalStatus::Complete, {}, 0), "an empty file is a new journal with no commands");
		Check(Reads(equili::ParseJournal(equili::JournalHeader), JournalStatus::Complete, {}, 8), "a journal with only its header has no commands");

		int wrongCuts{};
		for (std::size_t size{1}; size < journal.size(); ++size)
		{
			std::size_t whole{};
			while (whole < commands.size() && ends[whole + 1] <= size) ++whole;
			const bool onBoundary{std::find(ends.begin(), ends.end(), size) != ends.end()};
			const JournalStatus status{onBoundary ? JournalStatus::Complete : JournalStatus::TornTail};
			const std::size_t validBytes{size < ends[0] ? 0 : ends[whole]};
			if (!Reads(equili::ParseJournal(std::span{journal}.first(size)), status, FirstCommands(commands, whole), validBytes)) ++wrongCuts;
		}
		Check(wrongCuts == 0, "a journal cut short at any byte gives back every whole record, says where they end, and calls the rest a torn tail");

		equili::Bytes zeros{journal};
		zeros.resize(journal.size() + 4096);
		Check(Reads(equili::ParseJournal(zeros), JournalStatus::TornTail, commands, journal.size()), "zeros after the last record are a torn tail: some file systems leave zeros where a crash interrupted a write");
		int wrongZeroFills{};
		for (std::size_t size{equili::JournalHeader.size()}; size < journal.size(); ++size)
		{
			equili::Bytes filled{journal.begin(), journal.begin() + static_cast<std::ptrdiff_t>(size)};
			filled.resize(size + 4096);
			std::size_t whole{};
			while (whole < commands.size() && std::equal(journal.begin(), journal.begin() + static_cast<std::ptrdiff_t>(ends[whole + 1]), filled.begin())) ++whole; // a record that lost only zeros is still whole
			if (!Reads(equili::ParseJournal(filled), JournalStatus::TornTail, FirstCommands(commands, whole), ends[whole])) ++wrongZeroFills;
		}
		Check(wrongZeroFills == 0, "a journal cut at any byte, even inside a record's header, with zeros after the cut, is a torn tail");
		const equili::Bytes neverWritten(equili::JournalHeader.size());
		Check(Reads(equili::ParseJournal(neverWritten), JournalStatus::TornTail, {}, 0), "a header that's still all zeros is a torn tail too: the crash hit while the file was being created");
		const equili::Bytes wiped(100);
		Check(Reads(equili::ParseJournal(wiped), JournalStatus::Damaged, {}, 0), "a longer file of zeros is damage: the header is synced before any record, so something wiped it");
		equili::Bytes garbage{journal};
		garbage.insert(garbage.end(), 20, 0x5A);
		Check(Reads(equili::ParseJournal(garbage), JournalStatus::Damaged, commands, journal.size()), "anything but zeros after the last record is damage");

		equili::Bytes payloadFlip{journal};
		payloadFlip[ends[5] + equili::RecordHeaderSize + 3] ^= 0x10;
		const equili::JournalContents damaged{equili::ParseJournal(payloadFlip)};
		Check(Reads(damaged, JournalStatus::Damaged, FirstCommands(commands, 5), ends[5]), "a flipped bit in a record with more after it is damage, and the records before it still come back");
		Check(damaged.problem == "byte " + std::to_string(ends[5]) + ": a record fails its checksum", "the problem says what and at which byte: " + damaged.problem);
		equili::Bytes lastFlip{journal};
		lastFlip[ends[12] + equili::RecordHeaderSize] ^= 0x01;
		Check(Reads(equili::ParseJournal(lastFlip), JournalStatus::TornTail, FirstCommands(commands, 12), ends[12]), "a broken last record with nothing after it is a torn tail");

		equili::Bytes lengthFlip{journal};
		lengthFlip[ends[5] + 3] ^= 0x40; // the length's top byte: the record now seems to run far past the end of the file
		Check(Reads(equili::ParseJournal(lengthFlip), JournalStatus::Damaged, FirstCommands(commands, 5), ends[5]), "a flipped bit in a length is damage, not a torn tail: the length's own checksum catches it before the length is used");
		equili::Bytes shorter{journal};
		shorter[ends[5]] ^= 0x01;
		Check(Reads(equili::ParseJournal(shorter), JournalStatus::Damaged, FirstCommands(commands, 5), ends[5]), "a length one byte off is damage too");
		equili::Bytes checkFlip{journal};
		checkFlip[ends[5] + 5] ^= 0x80;
		Check(Reads(equili::ParseJournal(checkFlip), JournalStatus::Damaged, FirstCommands(commands, 5), ends[5]), "a flipped bit in a length's checksum is damage");

		const equili::Bytes notCommand{1, 2, 3};
		equili::Writer framing{};
		framing << std::uint32_t{3};
		equili::Bytes bogus{journal};
		equili::Bytes bogusRecord{framing.Take()};
		framing << equili::Crc32c(bogusRecord) << equili::Crc32c(notCommand);
		const equili::Bytes bogusChecks{framing.Take()};
		bogusRecord.insert(bogusRecord.end(), bogusChecks.begin(), bogusChecks.end());
		bogusRecord.insert(bogusRecord.end(), notCommand.begin(), notCommand.end());
		bogus.insert(bogus.end(), bogusRecord.begin(), bogusRecord.end());
		Check(Reads(equili::ParseJournal(bogus), JournalStatus::Damaged, commands, journal.size()), "a record that passes its checksums but isn't a command is damage, even at the end");

		equili::Bytes magic{journal};
		magic[0] = 'X';
		Check(Reads(equili::ParseJournal(magic), JournalStatus::Damaged, {}, 0), "a file that doesn't start with EQJL isn't a journal");
		equili::Bytes format{journal};
		format[4] = 2;
		Check(Reads(equili::ParseJournal(format), JournalStatus::Damaged, {}, 0), "a journal in format 2 isn't one this engine can read");
		const equili::Bytes notEquili{'E', 'X'};
		Check(Reads(equili::ParseJournal(notEquili), JournalStatus::Damaged, {}, 0), "even a cut-short header has to match as far as it goes");

		const std::filesystem::path path{std::filesystem::temp_directory_path() / ("equili_unit_" + std::to_string(getpid()) + ".eqj")};
		std::filesystem::remove(path);
		Check(Reads(equili::ReadJournal(path), JournalStatus::Complete, {}, 0), "a journal file that doesn't exist yet has no commands");
		{
			equili::JournalWriter writer{path, equili::ReadJournal(path)};
			for (const equili::Command& command : commands)
			{
				writer.Append(command);
				writer.Sync();
			}
		}
		Check(FileBytes(path) == journal, "the writer writes the header, then each record, byte for byte as Frame makes them");

		equili::Command extra{.seq = 14, .timestamp = 1'400, .body = equili::CancelOrder{.account = AddressOf(8), .orderId = 5}};
		{
			equili::JournalWriter writer{path, equili::ReadJournal(path)};
			writer.Append(extra);
		}
		std::vector<equili::Command> all{commands};
		all.push_back(extra);
		const std::size_t fullSize{std::filesystem::file_size(path)};
		Check(Reads(equili::ReadJournal(path), JournalStatus::Complete, all, fullSize), "a writer opened on an existing journal carries on after its last record, with no second header, and syncs what's left when it closes");

		std::filesystem::resize_file(path, fullSize - 10); // a crash in the middle of writing the last record
		const equili::JournalContents torn{equili::ReadJournal(path)};
		Check(Reads(torn, JournalStatus::TornTail, commands, journal.size()), "after a crash mid-record, the journal reads back up to the last whole record");
		extra.body = equili::CancelAll{.account = AddressOf(8), .marketId = 2};
		{
			equili::JournalWriter writer{path, torn};
			writer.Append(extra);
		}
		all.back() = extra;
		Check(Reads(equili::ReadJournal(path), JournalStatus::Complete, all, std::filesystem::file_size(path)), "a writer opened after a torn tail cuts it off first, so the new record follows the last whole one");
		std::filesystem::remove(path);

		ExpectFatal([]
		{
			const equili::JournalWriter writer{"/no/such/folder/journal.eqj", equili::JournalContents{}};
		}, "a journal that can't be opened", "can't open the journal");
		const std::filesystem::path untouched{std::filesystem::temp_directory_path() / ("equili_untouched_" + std::to_string(getpid()) + ".eqj")};
		std::filesystem::remove(untouched);
		ExpectFatal([untouched]
		{
			const equili::JournalWriter writer{untouched, equili::JournalContents{.status = equili::JournalStatus::Damaged}};
		}, "a writer for a damaged journal", "the journal is damaged: a person has to look at it first");
		Check(!std::filesystem::exists(untouched), "a damaged journal is refused before any file is touched");
		std::filesystem::remove(untouched);
	}

	void WriteFile(const std::filesystem::path& path, const equili::Bytes& bytes)
	{
		std::ofstream file{path, std::ios::binary | std::ios::trunc};
		file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
	}

	void TestEventSeq() // spec 7: every event a command causes carries its seq, the sweep's and the changes' too
	{
		equili::MatchingEngine engine{};
		std::uint64_t seq{};
		const auto apply{[&](const equili::CommandBody& body, const equili::Time at)
		{
			engine.Apply({.seq = ++seq, .timestamp = at, .body = body});
			return engine.TakeEvents();
		}};
		const auto allCarry{[&](const std::vector<equili::Event>& events)
		{
			return !events.empty() && std::ranges::all_of(events, [&](const equili::Event& event) { return event.seq == seq; });
		}};
		Check(allCarry(apply(StandardInit(), 0)), "Initialized carries seq 1");
		apply(equili::AddAsset{.assetId = 1, .symbol = "ETH", .decimals = 18}, 0);
		apply(equili::AddAsset{.assetId = 2, .symbol = "USDC", .decimals = 6}, 0);
		apply(equili::AddMarket{.market = ethUsdc}, 0);
		apply(equili::SetMarketStatus{.marketId = 1, .status = equili::MarketStatus::Open}, 0);
		Check(allCarry(apply(equili::Deposit{.chainEventId = 1, .account = AddressOf(1), .asset = 2, .amount = equili::Pow10(10)}, 0)), "DepositCredited and its BalanceChanged carry the deposit's seq");
		const std::vector<equili::Event> resting{apply(equili::NewOrder{.account = AddressOf(1), .marketId = 1, .side = equili::Side::Buy, .timeInForce = equili::TimeInForce::Gtc, .price = 300'000, .quantity = 10'000, .maxFeeBps = 10, .expiresAt = 200'000, .orderHash = HashOf(1)}, 0)};
		Check(resting.size() == 4 && allCarry(resting), "OrderAccepted, OrderRested, LevelChanged and BalanceChanged all carry the order's seq");
		const std::vector<equili::Event> swept{apply(equili::TimeAdvance{}, 150'000)}; // the order's effective expiry is 200,000 - 60,000
		const bool expired{!swept.empty() && std::holds_alternative<equili::OrderDone>(swept.front().body)};
		Check(expired && allCarry(swept) && swept.front().seq == 8, "an order that expires in the sweep is reported with the seq of the command whose time expired it");
	}

	void TestSequencer()
	{
		const std::filesystem::path folder{std::filesystem::temp_directory_path() / ("equili_sequencer_" + std::to_string(getpid()))};
		const std::filesystem::path path{equili::JournalFile(folder, 0)}; // the folder's first journal
		std::filesystem::remove_all(folder);
		std::vector<equili::Event> everything{};
		const auto keep{[&](const std::vector<equili::Event>& events)
		{
			everything.insert(everything.end(), events.begin(), events.end());
			return events;
		}};
		const equili::NewOrder bid{.account = AddressOf(1), .marketId = 1, .side = equili::Side::Buy, .timeInForce = equili::TimeInForce::Gtc, .price = 300'000, .quantity = 10'000, .maxFeeBps = 10, .expiresAt = 86'400'000, .orderHash = HashOf(1)};
		{
			equili::Sequencer sequencer{folder};
			Check(sequencer.LastSeq() == 0 && sequencer.TakeReplayed().empty(), "a sequencer on a new journal has nothing to replay");
			const std::vector<equili::Event> init{keep(sequencer.Submit(StandardInit(), 1'000))};
			Check(init.size() == 1 && init[0].seq == 1 && std::holds_alternative<equili::Initialized>(init[0].body), "Submit gives a command the next seq and returns its events");
			keep(sequencer.Submit(equili::AddAsset{.assetId = 1, .symbol = "ETH", .decimals = 18}, 2'000));
			keep(sequencer.Submit(equili::AddAsset{.assetId = 2, .symbol = "USDC", .decimals = 6}, 3'000));
			keep(sequencer.Submit(equili::AddMarket{.market = ethUsdc}, 4'000));
			keep(sequencer.Submit(equili::SetMarketStatus{.marketId = 1, .status = equili::MarketStatus::Open}, 5'000));
			keep(sequencer.Submit(equili::Deposit{.chainEventId = 1, .account = AddressOf(1), .asset = 2, .amount = equili::Pow10(10)}, 6'000));
			const std::vector<equili::Event> placed{keep(sequencer.Submit(bid, 5'500))}; // the clock stepped back half a second
			Check(placed.size() == 4 && placed[0].seq == 7, "an order sent with a clock that stepped back is still taken: the engine never sees time go back");
		}
		const equili::JournalContents journal{equili::ReadJournal(path)};
		const bool allThere{journal.status == equili::JournalStatus::Complete && journal.commands.size() == 7 && journal.commands.back().seq == 7};
		Check(allThere && journal.commands.back().timestamp == 6'000, "every command is in the journal, and the one whose clock stepped back kept the time of the one before");
		{
			equili::Sequencer restarted{folder};
			Check(restarted.LastSeq() == 7, "a restarted sequencer carries on from the journal's last seq");
			Check(restarted.TakeReplayed() == everything, "the replay gives back every event, seq and all, exactly as they first came");
			Check(restarted.TakeReplayed().empty(), "and hands them over only once");
			const equili::Balance usdc{restarted.Engine().Balances().Get(AddressOf(1), 2)};
			Check(restarted.Engine().OpenOrders(AddressOf(1)) == 1 && usdc.locked > 0 && usdc.available + usdc.locked == equili::Pow10(10), "the replayed engine has the resting order and its lock");
			const std::vector<equili::Event> cancelled{restarted.Submit(equili::CancelAll{.account = AddressOf(1), .marketId = 1}, 500)}; // and the clock is far behind after the restart
			Check(!cancelled.empty() && cancelled.front().seq == 8 && restarted.LastSeq() == 8, "the first command after a restart gets the next seq");
		}
		Check(equili::ReadJournal(path).commands.back().timestamp == 6'000, "a restarted sequencer remembers the last time too, so a clock that's behind can't take the engine back");

		std::filesystem::resize_file(path, std::filesystem::file_size(path) - 3); // a crash while the CancelAll was being written
		{
			equili::Sequencer recovered{folder};
			Check(recovered.LastSeq() == 7 && recovered.Engine().OpenOrders(AddressOf(1)) == 1, "after a crash mid-record, the torn command never happened: the order still rests");
			const std::vector<equili::Event> again{recovered.Submit(equili::CancelAll{.account = AddressOf(1), .marketId = 1}, 7'000)};
			Check(!again.empty() && again.front().seq == 8, "the client sends it again, and it gets the seq the torn one had");
		}
		const equili::JournalContents afterCrash{equili::ReadJournal(path)};
		Check(afterCrash.status == equili::JournalStatus::Complete && afterCrash.commands.size() == 8, "the torn record was cut off before the new one was written");

		std::filesystem::remove(path);
		{
			equili::JournalWriter writer{path, equili::JournalContents{}};
			writer.Append({.seq = 1, .timestamp = 0, .body = StandardInit()});
			writer.Append({.seq = 2, .timestamp = 0, .body = equili::AddAsset{.assetId = 1, .symbol = "ETH", .decimals = 18}});
			writer.Append({.seq = 3, .timestamp = 0, .body = equili::AddAsset{.assetId = 2, .symbol = "USDC", .decimals = 6}});
		}
		equili::Bytes damaged{FileBytes(path)};
		damaged[equili::JournalHeader.size() + equili::RecordHeaderSize + 5] ^= 0x01; // inside the first record, with two records after it
		WriteFile(path, damaged);
		ExpectFatal([folder]
		{
			const equili::Sequencer sequencer{folder};
		}, "a sequencer on a damaged journal", "is damaged, byte 8: a record fails its checksum");
		Check(FileBytes(path) == damaged, "a damaged journal is left exactly as it was, for a person to look at");

		std::filesystem::remove(path);
		{
			equili::JournalWriter writer{path, equili::JournalContents{}};
			writer.Append({.seq = 1, .timestamp = 0, .body = StandardInit()});
			writer.Append({.seq = 3, .timestamp = 0, .body = equili::AddAsset{.assetId = 1, .symbol = "ETH", .decimals = 18}});
		}
		equili::Bytes gap{FileBytes(path)};
		gap.resize(gap.size() + 5); // and a torn tail, which a writer would cut off
		WriteFile(path, gap);
		ExpectFatal([folder]
		{
			const equili::Sequencer sequencer{folder};
		}, "a sequencer replaying a journal with a seq missing", "commands must arrive in seq order");
		Check(FileBytes(path) == gap, "a replay that stops leaves the journal untouched: the writer only opens it after the replay has worked");
		std::filesystem::remove_all(folder);
	}

	static_assert(!std::is_copy_constructible_v<equili::OrderBook>, "a book can't be copied member by member: its index points into its own lists");
	static_assert(std::is_move_constructible_v<equili::MatchingEngine>, "an engine can move, so the runner can keep a vector of them; a copy goes through State()");

	equili::NewOrder EthOrder(const std::uint8_t account, const equili::Side side, const equili::TimeInForce timeInForce, const equili::Price price, const equili::Quantity quantity, const equili::Time expiresAt, const std::uint8_t hash)
	{
		return equili::NewOrder{.account = AddressOf(account), .marketId = 1, .side = side, .timeInForce = timeInForce, .price = price, .quantity = quantity, .maxFeeBps = 10, .expiresAt = expiresAt, .orderHash = HashOf(hash)};
	}

	equili::MatchingEngine BusyEngine(std::uint64_t& seq) // two orders queued at one price, an account at its open-order limit, a trade made, and the hash of an order that no longer rests
	{
		using equili::Side;
		using equili::TimeInForce;
		equili::MatchingEngine engine{};
		const auto next{[&](const equili::CommandBody& body, const equili::Time at)
		{
			engine.Apply({.seq = ++seq, .timestamp = at, .body = body});
			engine.TakeEvents();
		}};
		equili::Init init{StandardInit()};
		init.maxOpenOrders = 2;
		next(init, 0);
		next(equili::AddAsset{.assetId = 1, .symbol = "ETH", .decimals = 18}, 0);
		next(equili::AddAsset{.assetId = 2, .symbol = "USDC", .decimals = 6}, 0);
		next(equili::AddMarket{.market = ethUsdc}, 0);
		next(equili::SetMarketStatus{.marketId = 1, .status = equili::MarketStatus::Open}, 0);
		next(equili::Deposit{.chainEventId = 1, .account = AddressOf(1), .asset = 2, .amount = equili::Pow10(10)}, 0); // A: 10,000 USDC
		next(equili::Deposit{.chainEventId = 2, .account = AddressOf(2), .asset = 2, .amount = equili::Pow10(10)}, 0); // B: 10,000 USDC
		next(equili::Deposit{.chainEventId = 3, .account = AddressOf(3), .asset = 1, .amount = 5 * equili::Pow10(18)}, 0); // C: 5 ETH
		next(EthOrder(1, Side::Buy, TimeInForce::Gtc, 300'000, 10'000, 3'600'000, 1), 1'000); // A buys 1 ETH at 3000.00: order 1
		next(EthOrder(2, Side::Buy, TimeInForce::Gtc, 300'000, 10'000, 7'200'000, 2), 2'000); // B at the same price, behind A: order 2
		next(EthOrder(1, Side::Buy, TimeInForce::Gtc, 299'000, 5'000, 3'600'000, 3), 3'000); // A's second resting order, A's limit: order 3
		next(EthOrder(3, Side::Sell, TimeInForce::Ioc, 300'000, 2'000, 3'600'000, 4), 4'000); // C sells 0.2 into order 1; its hash stays seen though nothing rests
		return engine;
	}

	void TestEngineState()
	{
		ExpectFatal([]
		{
			const equili::MatchingEngine fresh{};
			static_cast<void>(fresh.State());
		}, "a state before Init", "there's no state to save before Init");

		std::uint64_t seq{};
		equili::MatchingEngine engine{BusyEngine(seq)};
		const auto apply{[&](equili::MatchingEngine& target, const equili::CommandBody& body, const equili::Time at)
		{
			target.Apply({.seq = seq, .timestamp = at, .body = body});
			return target.TakeEvents();
		}};
		const auto order{EthOrder};
		using equili::Side;
		using equili::TimeInForce;
		const equili::EngineState state{engine.State()};

		const std::vector<equili::Order>& saved{state.markets.at(1).orders};
		const bool queue{saved.size() == 3 && saved[0].id == 1 && saved[0].remaining == 8'000 && saved[1].id == 2 && saved[2].id == 3};
		Check(queue, "the state lists the resting orders bids first, best price first, oldest first at each price, with what's left of each");
		const bool counters{state.lastSeq == 12 && state.now == 4'000 && state.nextOrderId == 5 && state.nextTradeId == 2 && state.nextWithdrawalId == 1 && state.lastChainEventId == 3};
		Check(counters && state.seenHashes.size() == 4, "the state has the last seq, T, every counter and every seen hash, even of an order that no longer rests");

		equili::MatchingEngine restored{state};
		Check(restored.State() == state, "an engine restored from a state saves exactly that state again");
		const auto both{[&](const equili::CommandBody& body, const equili::Time at, const std::string& what)
		{
			++seq;
			const std::vector<equili::Event> expected{apply(engine, body, at)};
			const std::vector<equili::Event> actual{apply(restored, body, at)};
			Check(actual == expected, "the restored engine does exactly what the original does: " + what);
			return actual;
		}};
		const auto outcome{[](const std::vector<equili::Event>& events) // the reject reason, or "accepted"
		{
			if (const auto* rejected{std::get_if<equili::OrderRejected>(&events.front().body)}) return std::string{equili::Name(rejected->reason)};
			return std::string{"accepted"};
		}};

		Check(outcome(both(order(1, Side::Buy, TimeInForce::Gtc, 298'000, 1'000, 3'600'000, 5), 5'000, "A's third order")) == "TooManyOpenOrders", "the open-order counts come back: A's third resting order is refused");
		Check(outcome(both(order(3, Side::Sell, TimeInForce::Ioc, 300'000, 1'000, 3'600'000, 4), 5'000, "C reusing a hash")) == "DuplicateOrder", "the seen hashes come back: the hash of an order that no longer rests is still refused");
		std::vector<equili::OrderId> makers{};
		std::vector<equili::TradeId> trades{};
		for (const equili::Event& event : both(order(3, Side::Sell, TimeInForce::Ioc, 300'000, 10'000, 3'600'000, 6), 6'000, "C selling 1 ETH into the 3000.00 level"))
		{
			if (const auto* trade{std::get_if<equili::Trade>(&event.body)})
			{
				makers.push_back(trade->makerOrderId);
				trades.push_back(trade->id);
			}
		}
		Check(makers == std::vector<equili::OrderId>{1, 2} && trades == std::vector<equili::TradeId>{2, 3}, "FIFO comes back: A's older order fills before B's, and the trade ids carry on from 2");
		std::vector<equili::OrderId> expired{};
		for (const equili::Event& event : both(equili::TimeAdvance{}, 7'200'000, "time passing every expiry"))
		{
			if (const auto* done{std::get_if<equili::OrderDone>(&event.body)}; done != nullptr && done->reason == equili::DoneReason::Expired) expired.push_back(done->orderId);
		}
		Check(expired == std::vector<equili::OrderId>{3, 2}, "the expiry queue comes back: both resting orders expire, the earliest expiry first");
		const std::vector<equili::Event> withdrawal{both(equili::WithdrawRequest{.account = AddressOf(1), .asset = 2, .amount = 1'000, .requestId = 7}, 7'300'000, "a withdrawal")};
		const auto* approved{std::get_if<equili::WithdrawalApproved>(&withdrawal.front().body)};
		Check(approved != nullptr && approved->withdrawalId == 1, "and so does the next withdrawal id");
		const std::vector<equili::Event> deposit{both(equili::Deposit{.chainEventId = 4, .account = AddressOf(4), .asset = 1, .amount = 1}, 7'400'000, "the next chain event")};
		Check(std::holds_alternative<equili::DepositCredited>(deposit.front().body), "and the last chainEventId: deposit 4 is the next one");
		Check(restored.State() == engine.State(), "after all that, the two engines are in the same state");

		equili::EngineState otherVersion{state};
		otherVersion.config.engineVersion = equili::EngineVersion + 1;
		ExpectFatal([otherVersion]
		{
			const equili::MatchingEngine copy{otherVersion};
		}, "a state from another engine version", "the state is from another engine version");
		equili::EngineState twice{state};
		twice.markets.at(1).orders.push_back(twice.markets.at(1).orders.front());
		ExpectFatal([twice]
		{
			const equili::MatchingEngine copy{twice};
		}, "a state with the same order twice", "the state has an order the book can't take");
	}

	equili::Bytes Sealed(const equili::Bytes& body) // a snapshot of any body: the header, the body, and the right checksum
	{
		equili::Bytes bytes{equili::SnapshotHeader.begin(), equili::SnapshotHeader.end()};
		bytes.insert(bytes.end(), body.begin(), body.end());
		equili::Writer out{};
		out << equili::Crc32c(bytes);
		const equili::Bytes check{out.Take()};
		bytes.insert(bytes.end(), check.begin(), check.end());
		return bytes;
	}

	equili::Writer StateStart() // a snapshot body up to the assets: the Init, then the last seq, T and the four counters
	{
		equili::Writer out{};
		out << StandardInit() << std::uint64_t{8} << equili::Time{0} << equili::OrderId{1} << equili::TradeId{1} << equili::WithdrawalId{1} << equili::ChainEventId{0};
		return out;
	}

	void TestSnapshot()
	{
		std::uint64_t seq{};
		const equili::EngineState state{BusyEngine(seq).State()};
		const equili::Bytes snapshot{equili::EncodeSnapshot(state)};
		const std::optional<equili::EngineState> decoded{equili::DecodeSnapshot(snapshot)};
		Check(decoded.has_value() && *decoded == state, "a busy engine's state comes back from its snapshot unchanged");
		Check(decoded.has_value() && decoded->markets.at(1).config.k == 1, "the snapshot keeps the k the engine worked out, which AddMarket doesn't carry");
		Check(decoded.has_value() && equili::MatchingEngine{*decoded}.State() == state, "and an engine restored from it saves that same state");
		Check(snapshot.size() == 1'005 && Fingerprint(snapshot) == 0xA629CE6F3343F32D, "the snapshot's bytes match the reference exactly: a field in another order or of another size changes the snapshot format");

		const equili::Bytes body{snapshot.begin() + 8, snapshot.end() - 4};
		Check(Sealed(body) == snapshot, "a snapshot is its header, the state, then a CRC-32C of everything before it");
		int cutsDecoded{};
		for (std::size_t size{}; size < snapshot.size(); ++size)
		{
			if (equili::DecodeSnapshot(std::span{snapshot}.first(size)).has_value()) ++cutsDecoded;
		}
		Check(cutsDecoded == 0, "a snapshot cut short at any byte doesn't decode");
		int flipsDecoded{};
		for (std::size_t at{}; at < snapshot.size(); ++at)
		{
			equili::Bytes flipped{snapshot};
			flipped[at] ^= 0x01;
			if (equili::DecodeSnapshot(flipped).has_value()) ++flipsDecoded;
		}
		Check(flipsDecoded == 0, "a snapshot with any one bit flipped doesn't decode: the checksum covers every byte, the header too");
		equili::Bytes longer{snapshot};
		longer.push_back(0);
		Check(!equili::DecodeSnapshot(longer).has_value(), "a snapshot with a byte left over doesn't decode");
		equili::Bytes padded{body};
		padded.push_back(0);
		Check(!equili::DecodeSnapshot(Sealed(padded)).has_value(), "nor does a state with a byte left over, even sealed with the right checksum");
		equili::Bytes journalHeader{Sealed(body)};
		std::copy(equili::JournalHeader.begin(), equili::JournalHeader.end(), journalHeader.begin());
		equili::Bytes resealed{journalHeader.begin(), journalHeader.end() - 4};
		equili::Writer check{};
		check << equili::Crc32c(resealed);
		const equili::Bytes checkBytes{check.Take()};
		resealed.insert(resealed.end(), checkBytes.begin(), checkBytes.end());
		Check(!equili::DecodeSnapshot(resealed).has_value(), "a journal's header isn't a snapshot's, even with a checksum that matches");

		equili::Writer inOrder{StateStart()};
		inOrder << std::uint32_t{2} << std::uint16_t{1} << std::string{"ETH"} << std::uint8_t{18} << std::uint16_t{2} << std::string{"USDC"} << std::uint8_t{6} << std::uint32_t{0} << std::uint32_t{0} << std::uint32_t{0};
		Check(equili::DecodeSnapshot(Sealed(inOrder.Take())).has_value(), "a snapshot built by hand, with its assets in order, decodes");
		equili::Writer outOfOrder{StateStart()};
		outOfOrder << std::uint32_t{2} << std::uint16_t{2} << std::string{"USDC"} << std::uint8_t{6} << std::uint16_t{1} << std::string{"ETH"} << std::uint8_t{18} << std::uint32_t{0} << std::uint32_t{0} << std::uint32_t{0};
		Check(!equili::DecodeSnapshot(Sealed(outOfOrder.Take())).has_value(), "the same assets out of order don't decode, even with the right checksum: one state has exactly one snapshot");
		equili::Writer twice{StateStart()};
		twice << std::uint32_t{0} << std::uint32_t{0} << std::uint32_t{0} << std::uint32_t{2} << HashOf(1) << equili::Time{5} << HashOf(1) << equili::Time{6};
		Check(!equili::DecodeSnapshot(Sealed(twice.Take())).has_value(), "the same seen hash twice doesn't decode");
		equili::Writer huge{StateStart()};
		huge << std::uint32_t{0xFFFFFFFF}; // four billion assets, and nothing after
		const auto started{std::chrono::steady_clock::now()};
		const bool hugeDecodes{equili::DecodeSnapshot(Sealed(huge.Take())).has_value()};
		const auto took{std::chrono::steady_clock::now() - started};
		Check(!hugeDecodes && took < std::chrono::seconds{1}, "a count of four billion with nothing behind it fails at once, instead of reading four billion nothings");
	}

	void TestSnapshotFiles()
	{
		const bool named{equili::SnapshotFile("data", 42) == std::filesystem::path{"data/snapshot-00000000000000000042.eqs"} && equili::JournalFile("data", 0) == std::filesystem::path{"data/journal-00000000000000000000.eqj"}};
		Check(named, "files are named by seq with 20 digits, so they sort by name the way they sort by seq");

		const std::filesystem::path folder{std::filesystem::temp_directory_path() / ("equili_snapshots_" + std::to_string(getpid()))};
		std::filesystem::remove_all(folder);
		std::filesystem::create_directories(folder);
		const std::filesystem::path file{folder / "file"};
		equili::WriteFileAtomically(file, equili::Bytes{1, 2, 3});
		equili::WriteFileAtomically(file, equili::Bytes{4, 5});
		Check(FileBytes(file) == equili::Bytes{4, 5} && !std::filesystem::exists(folder / "file.tmp"), "writing a file atomically replaces it whole, and leaves no temporary file behind");
		std::filesystem::remove(file);

		std::vector<equili::Event> afterSnapshot{};
		equili::EngineState expected{};
		{
			equili::Sequencer sequencer{folder};
			sequencer.Submit(StandardInit(), 1'000);
			sequencer.Submit(equili::AddAsset{.assetId = 1, .symbol = "ETH", .decimals = 18}, 2'000);
			sequencer.Submit(equili::AddAsset{.assetId = 2, .symbol = "USDC", .decimals = 6}, 3'000);
			sequencer.Submit(equili::AddMarket{.market = ethUsdc}, 4'000);
			sequencer.Submit(equili::SetMarketStatus{.marketId = 1, .status = equili::MarketStatus::Open}, 5'000);
			sequencer.Submit(equili::Deposit{.chainEventId = 1, .account = AddressOf(1), .asset = 2, .amount = equili::Pow10(10)}, 6'000);
			sequencer.Submit(EthOrder(1, equili::Side::Buy, equili::TimeInForce::Gtc, 300'000, 10'000, 86'400'000, 1), 7'000);
			sequencer.TakeSnapshot();
			const bool files{std::filesystem::exists(equili::SnapshotFile(folder, 7)) && equili::ReadJournal(equili::JournalFile(folder, 7)).commands.empty() && equili::ReadJournal(equili::JournalFile(folder, 0)).commands.size() == 7};
			Check(files, "a snapshot at seq 7 gets its own file and a new, empty journal after it, and the old journal keeps commands 1 to 7");
			afterSnapshot = sequencer.Submit(equili::CancelAll{.account = AddressOf(1), .marketId = 1}, 8'000);
			Check(equili::ReadJournal(equili::JournalFile(folder, 7)).commands.size() == 1, "the next command goes in the new journal");
			expected = sequencer.Engine().State();
		}
		{
			equili::Sequencer restarted{folder};
			Check(restarted.LastSeq() == 8 && restarted.TakeReplayed() == afterSnapshot && restarted.Engine().State() == expected, "a restart starts from the snapshot and replays only the journal after it");
		}
		for (const char* stray : {"snapshot-7.eqs", "snapshot-000000000000000000099.eqs", "snapshot-9999999999999999999x.eqs", "snapshot-99999999999999999999.eqs", "journal-8.eqj"}) WriteFile(folder / stray, equili::Bytes{1, 2, 3});
		{
			equili::Sequencer restarted{folder};
			Check(restarted.LastSeq() == 8 && restarted.Engine().State() == expected, "files that only look like snapshots or journals are left alone: too short, too long, not all digits, or more than a uint64 holds");
		}
		for (const char* stray : {"snapshot-7.eqs", "snapshot-000000000000000000099.eqs", "snapshot-9999999999999999999x.eqs", "snapshot-99999999999999999999.eqs", "journal-8.eqj"}) std::filesystem::remove(folder / stray);

		std::filesystem::path unfinished{equili::SnapshotFile(folder, 8)};
		unfinished += ".tmp";
		WriteFile(unfinished, equili::Bytes{1, 2, 3}); // a crash in the middle of writing a snapshot leaves only its temporary file
		{
			equili::Sequencer restarted{folder};
			Check(restarted.LastSeq() == 8 && restarted.Engine().State() == expected, "a half-written snapshot's temporary file is ignored");
			restarted.TakeSnapshot();
		}
		Check(std::filesystem::exists(equili::SnapshotFile(folder, 8)) && !std::filesystem::exists(unfinished), "and the next snapshot at that seq writes over it");

		std::filesystem::remove(equili::JournalFile(folder, 8)); // a crash after the snapshot was renamed into place, before its journal was made
		{
			equili::Sequencer restarted{folder};
			Check(restarted.LastSeq() == 8 && restarted.Engine().State() == expected && std::filesystem::exists(equili::JournalFile(folder, 8)), "a snapshot with no journal after it starts one");
		}
		WriteFile(equili::JournalFile(folder, 8), equili::Bytes(equili::JournalHeader.size())); // a crash while that journal was being created: its header is still zeros
		{
			equili::Sequencer restarted{folder};
			const equili::Bytes header{equili::JournalHeader.begin(), equili::JournalHeader.end()};
			Check(restarted.LastSeq() == 8 && FileBytes(equili::JournalFile(folder, 8)) == header, "a journal whose header was never written gets it on the next start");
		}

		equili::Bytes damaged{FileBytes(equili::SnapshotFile(folder, 8))};
		damaged[100] ^= 0x01;
		WriteFile(equili::SnapshotFile(folder, 8), damaged);
		ExpectFatal([folder]
		{
			const equili::Sequencer sequencer{folder};
		}, "a sequencer whose newest snapshot is damaged", "is damaged: move it out of the folder to start from the one before");
		std::filesystem::rename(equili::SnapshotFile(folder, 8), folder / "damaged.eqs.bad"); // what a person would do
		{
			equili::Sequencer restarted{folder};
			Check(restarted.LastSeq() == 8 && restarted.Engine().State() == expected, "with it moved away, the sequencer starts from the snapshot before and replays both journals after it, in order");
		}

		std::filesystem::copy_file(equili::SnapshotFile(folder, 7), equili::SnapshotFile(folder, 9));
		ExpectFatal([folder]
		{
			const equili::Sequencer sequencer{folder};
		}, "a snapshot whose name doesn't match its seq", "is damaged: move it out of the folder");
		std::filesystem::remove(equili::SnapshotFile(folder, 9));

		std::filesystem::remove(equili::SnapshotFile(folder, 7)); // no snapshots left
		{
			equili::Sequencer restarted{folder};
			Check(restarted.LastSeq() == 8 && restarted.Engine().State() == expected, "with no snapshot at all, every journal replays, from the first one on");
		}
		const std::filesystem::path first{equili::JournalFile(folder, 0)};
		std::filesystem::resize_file(first, std::filesystem::file_size(first) - 3);
		const equili::Bytes cut{FileBytes(first)};
		ExpectFatal([folder]
		{
			const equili::Sequencer sequencer{folder};
		}, "an older journal cut short", "is damaged, byte");
		Check(FileBytes(first) == cut, "only the newest journal can be cut short by a crash: an older one cut short is damage, and is left as it is");
		std::filesystem::remove_all(folder);

		{
			equili::Sequencer sequencer{folder};
			sequencer.Submit(StandardInit(), 5'000);
			sequencer.TakeSnapshot();
		}
		{
			equili::Sequencer restarted{folder};
			restarted.Submit(equili::TimeAdvance{}, 1'000); // the clock is behind the snapshot's time
		}
		const std::vector<equili::Command> next{equili::ReadJournal(equili::JournalFile(folder, 1)).commands};
		Check(next.size() == 1 && next[0].seq == 2 && next[0].timestamp == 5'000, "a restart from a snapshot carries on from its seq and its time, so a clock that's behind can't take the engine back");
		std::filesystem::remove_all(folder);
	}

	void TestFatal()
	{
		equili::Ledger full{};
		full.Credit(AddressOf(1), 1, ~equili::Amount{} - 5);
		full.Credit(AddressOf(1), 1, 5);
		Check(full.Get(AddressOf(1), 1).available == ~equili::Amount{}, "a balance can reach exactly 2^128 - 1");
		ExpectFatal([]
		{
			TestEngine engine{};
			engine.AddAsset(1, "ETH", 18);
			engine.Deposit(1, AddressOf(1), 1, ~equili::Amount{});
			engine.Deposit(2, AddressOf(1), 1, 1);
		}, "a deposit that takes a balance past 2^128 - 1", "a balance is more than an Amount can hold");
		ExpectFatal([]
		{
			equili::Ledger ledger{};
			ledger.Credit(AddressOf(1), 1, ~equili::Amount{});
			ledger.Lock(AddressOf(1), 1, ~equili::Amount{});
			ledger.Credit(AddressOf(1), 1, 1);
		}, "a credit that only overflows once the locked part is counted", "a balance is more than an Amount can hold");
		ExpectFatal([]
		{
			equili::OrderBook book{};
			book.Add({.id = 1, .price = 1, .quantity = std::numeric_limits<equili::Quantity>::max(), .remaining = std::numeric_limits<equili::Quantity>::max()});
			book.Add({.id = 2, .price = 1, .quantity = 1, .remaining = 1});
		}, "a level's total past the largest Quantity", "a level's total is more than a Quantity can hold");
		ExpectFatal([]
		{
			equili::Init config{StandardInit()};
			config.expiryMarginMs = -1;
			const TestEngine engine{config};
		}, "Init with a negative expiryMarginMs");
		ExpectFatal([]
		{
			equili::Init config{StandardInit()};
			config.maxOrderLifetimeMs = 0;
			const TestEngine engine{config};
		}, "Init with maxOrderLifetimeMs 0");
		ExpectFatal([]
		{
			equili::Init config{StandardInit()};
			config.maxOpenOrders = 0;
			const TestEngine engine{config};
		}, "Init with maxOpenOrders 0");
		ExpectFatal([]
		{
			TestEngine engine{};
			engine.AdvanceTime(1'000);
			engine.AdvanceTime(999);
		}, "time going backwards");
		ExpectFatal([]
		{
			equili::MatchingEngine engine{};
			engine.Apply({.seq = 1, .timestamp = 0, .body = equili::TimeAdvance{}});
		}, "a first command that isn't Init");
		ExpectFatal([]
		{
			equili::MatchingEngine engine{};
			engine.Apply({.seq = 1, .timestamp = 0, .body = StandardInit()});
			engine.Apply({.seq = 2, .timestamp = 0, .body = StandardInit()});
		}, "a second Init");
		ExpectFatal([]
		{
			equili::MatchingEngine engine{};
			engine.Apply({.seq = 1, .timestamp = 0, .body = StandardInit()});
			engine.Apply({.seq = 3, .timestamp = 0, .body = equili::TimeAdvance{}});
		}, "a seq that skips one");
		ExpectFatal([]
		{
			equili::MatchingEngine engine{};
			engine.Apply({.seq = 1, .timestamp = 0, .body = StandardInit()});
			engine.Apply({.seq = 1, .timestamp = 0, .body = equili::TimeAdvance{}});
		}, "a seq that repeats");
		ExpectFatal([]
		{
			equili::Init init{StandardInit()};
			init.engineVersion = 2;
			const TestEngine engine{init};
		}, "Init for another engine version");
		ExpectFatal([]
		{
			equili::Ledger ledger{};
			ledger.Credit(AddressOf(1), 2, 5);
			ledger.Debit(AddressOf(1), 2, 6);
		}, "a ledger debit of more than is available");

		const auto engineWithUsdc{[]
		{
			TestEngine engine{};
			engine.AddAsset(2, "USDC", 6);
			return engine;
		}};
		ExpectFatal([&] { engineWithUsdc().Deposit(1, AddressOf(1), 9, 1); }, "a deposit of an asset that isn't listed");
		ExpectFatal([&] { engineWithUsdc().Deposit(1, AddressOf(1), 2, 0); }, "a deposit of 0");
		ExpectFatal([&] { engineWithUsdc().Deposit(2, AddressOf(1), 2, 1); }, "a chain event that skips an id");
		ExpectFatal([&]
		{
			TestEngine engine{engineWithUsdc()};
			engine.Deposit(1, AddressOf(1), 2, 1);
			engine.Deposit(1, AddressOf(1), 2, 1);
		}, "a chain event that arrives twice");
		ExpectFatal([&]
		{
			TestEngine engine{engineWithUsdc()};
			engine.Deposit(1, AddressOf(1), 2, 1);
			engine.ChainWithdraw(1, AddressOf(1), 2, 1);
		}, "deposits and chain withdrawals sharing one counter");
		ExpectFatal([&] { engineWithUsdc().ChainWithdraw(1, AddressOf(1), 9, 1); }, "a chain withdrawal of an asset that isn't listed");
	}
}

int main()
{
	TestUnitFactor();
	TestAddAsset();
	TestAddMarket();
	TestMarketStatus();
	TestMarketFees();
	TestOrderExpiry();
	TestChainCancelHashes();
	TestOpenOrderLimit();
	TestWithdraw();
	TestCancelAll();
	TestChangeTracking();
	TestCommands();
	TestCodec();
	TestJournal();
	TestEventSeq();
	TestSequencer();
	TestEngineState();
	TestSnapshot();
	TestSnapshotFiles();
	TestFatal();

	if (failures == 0) std::cout << "all " << checks << " checks passed\n";
	else std::cout << failures << " of " << checks << " checks failed\n";
	return failures == 0 ? 0 : 1;
}
