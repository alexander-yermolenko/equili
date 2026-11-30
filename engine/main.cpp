#include "matching_engine.hpp"
#include "units.hpp"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <variant>
#include <vector>

constexpr equili::MarketConfig ethUsdc
{
	.id = 1,
	.baseAsset = 1,
	.quoteAsset = 2,
	.lotSize = equili::Pow10(14), // 0.0001 ETH
	.tickSize = equili::Pow10(4), // 0.01 USDC
	.k = 1,
	.minQuantity = 1,
	.maxQuantity = 1'000'000'000,
	.minPrice = 1,
	.maxPrice = 1'000'000'000,
	.takerFeeBps = 10,
	.makerFeeBps = 0
};

void TestLimitOrders();
void TestTimeInForce();
void TestSelfTradePrevention();
void TestBalances();
void TestEvents();
void Expect(bool, const char*);
void FundAccounts(equili::MatchingEngine&);
equili::SubmitResult SubmitOrder(equili::MatchingEngine&, std::uint8_t, equili::Side, equili::Price, equili::Quantity, equili::TimeInForce = equili::TimeInForce::Gtc);
void PrintTrades(const std::vector<equili::Trade>&);
void PrintBalance(const equili::MatchingEngine&, const char*, std::uint8_t, equili::AssetId);
bool LocksMatchOrders(const equili::MatchingEngine&, std::uint8_t);
void PrintEvents(const std::vector<equili::Event>&);
equili::Address TestAccount(std::uint8_t);

int main()
{
	TestLimitOrders();
	TestTimeInForce();
	TestSelfTradePrevention();
	TestBalances();
	TestEvents();
	std::cout << "\nAll checks passed\n";
	return 0;
}

void TestLimitOrders()
{
	equili::MatchingEngine engine{ethUsdc, TestAccount(99)}; // account 99 collects the fees
	FundAccounts(engine);

	std::cout << "Worked example (spec 16):\n";
	const equili::SubmitResult b1{SubmitOrder(engine, 2, equili::Side::Sell, 315'025, 20'000)}; // B sells 2.0 ETH at 3150.25
	Expect(b1.Accepted() && b1.orderId == 1, "B's sell is accepted as order 1");
	Expect(b1.trades.empty() && b1.rested == 20'000, "B's sell finds no bids and rests in full");

	const equili::SubmitResult a1{SubmitOrder(engine, 1, equili::Side::Buy, 315'100, 25'000)}; // A buys 2.5 ETH at 3151.00
	PrintTrades(a1.trades);
	engine.Book().Print(std::cout);
	Expect(a1.orderId == 2 && a1.trades.size() == 1, "A's buy is order 2 and makes one trade");
	Expect(a1.trades[0].price == 315'025 && a1.trades[0].quantity == 20'000, "2.0 ETH trade at the maker's 3150.25");
	Expect(a1.trades[0].makerOrderId == 1 && a1.trades[0].takerOrderId == 2, "B is the maker, A is the taker");
	Expect(a1.trades[0].takerSide == equili::Side::Buy && a1.trades[0].takerAccount == TestAccount(1), "the taker is A, buying");
	Expect(a1.rested == 5'000 && engine.Book().BestBid() == 315'100, "A's remaining 0.5 ETH rests at 3151.00");
	Expect(!engine.Book().BestAsk().has_value(), "no asks are left");
	Expect(!engine.Cancel(TestAccount(2), 1), "B's filled order is gone, so it can't be cancelled");

	std::cout << "\nBuying through two levels:\n";
	SubmitOrder(engine, 3, equili::Side::Sell, 315'200, 10'000); // order 3
	SubmitOrder(engine, 4, equili::Side::Sell, 315'300, 4'000);  // order 4
	SubmitOrder(engine, 5, equili::Side::Sell, 315'200, 6'000);  // order 5, behind order 3
	const equili::SubmitResult f1{SubmitOrder(engine, 6, equili::Side::Buy, 315'300, 18'000)};
	PrintTrades(f1.trades);
	engine.Book().Print(std::cout);
	Expect(f1.trades.size() == 3, "the buy makes three trades");
	Expect(f1.trades[0].makerOrderId == 3 && f1.trades[0].quantity == 10'000 && f1.trades[0].price == 315'200, "first the oldest order at the best price");
	Expect(f1.trades[1].makerOrderId == 5 && f1.trades[1].quantity == 6'000 && f1.trades[1].price == 315'200, "then the next order at that price");
	Expect(f1.trades[2].makerOrderId == 4 && f1.trades[2].quantity == 2'000 && f1.trades[2].price == 315'300, "then the next price level");
	Expect(f1.rested == 0, "the buy is filled completely");
	Expect(engine.Book().LevelOrderCount(equili::Side::Sell, 315'200) == 0, "level 3152.00 is gone");
	Expect(engine.Book().LevelQuantity(equili::Side::Sell, 315'300) == 2'000, "order 4 keeps 0.2 ETH");

	std::cout << "\nSelling into the bid:\n";
	const equili::SubmitResult g1{SubmitOrder(engine, 7, equili::Side::Sell, 315'000, 8'000)};
	PrintTrades(g1.trades);
	engine.Book().Print(std::cout);
	Expect(g1.trades.size() == 1 && g1.trades[0].makerOrderId == 2, "the sell trades only with A's bid");
	Expect(g1.trades[0].price == 315'100 && g1.trades[0].quantity == 5'000, "0.5 ETH at A's 3151.00");
	Expect(g1.rested == 3'000 && engine.Book().BestAsk() == 315'000, "the other 0.3 ETH rests at 3150.00");
	Expect(!engine.Book().BestBid().has_value(), "no bids are left");

	Expect(!SubmitOrder(engine, 8, equili::Side::Buy, 0, 1'000).Accepted(), "price 0 is rejected");
	Expect(!SubmitOrder(engine, 8, equili::Side::Buy, 314'000, 0).Accepted(), "quantity 0 is rejected");
	Expect(SubmitOrder(engine, 8, equili::Side::Buy, 314'000, 1'000).orderId == 8, "rejected orders don't use up ids");
	Expect(engine.Cancel(TestAccount(8), 8) && !engine.Book().BestBid().has_value(), "cancel works through the engine");
}

void TestTimeInForce()
{
	equili::MatchingEngine engine{ethUsdc, TestAccount(99)}; // account 99 collects the fees
	FundAccounts(engine);
	std::cout << "\nIOC, FOK and post-only:\n";
	SubmitOrder(engine, 2, equili::Side::Sell, 315'000, 10'000); // order 1
	SubmitOrder(engine, 3, equili::Side::Sell, 315'100, 10'000); // order 2

	const equili::SubmitResult ioc{SubmitOrder(engine, 4, equili::Side::Buy, 315'000, 15'000, equili::TimeInForce::Ioc)};
	PrintTrades(ioc.trades);
	Expect(ioc.orderId == 3 && ioc.trades.size() == 1 && ioc.trades[0].quantity == 10'000, "IOC buys the 1.0 ETH at 3150.00");
	Expect(ioc.doneReason == equili::DoneReason::IocRemainderCancelled && ioc.rested == 0, "IOC cancels the other 0.5 ETH instead of resting it");
	Expect(!engine.Book().BestBid().has_value(), "no bid was left behind");

	const equili::SubmitResult market{SubmitOrder(engine, 4, equili::Side::Buy, 320'000, 3'000, equili::TimeInForce::Ioc)};
	PrintTrades(market.trades);
	Expect(market.trades.size() == 1 && market.trades[0].price == 315'100, "a market order is an IOC with the worst acceptable price, and still trades at the maker's price");
	Expect(market.doneReason == equili::DoneReason::Filled, "the market order is filled");

	const equili::SubmitResult fokTooBig{SubmitOrder(engine, 5, equili::Side::Buy, 315'100, 8'000, equili::TimeInForce::Fok)};
	Expect(fokTooBig.rejectReason == equili::RejectReason::FokNotFillable && fokTooBig.trades.empty(), "FOK for 0.8 ETH is rejected: only 0.7 ETH is available");
	Expect(engine.Book().LevelQuantity(equili::Side::Sell, 315'100) == 7'000, "the rejected FOK changed nothing");

	const equili::SubmitResult fok{SubmitOrder(engine, 5, equili::Side::Buy, 315'100, 7'000, equili::TimeInForce::Fok)};
	PrintTrades(fok.trades);
	Expect(fok.orderId == 5 && fok.doneReason == equili::DoneReason::Filled, "FOK for exactly 0.7 ETH is filled, and the rejected one used no id");
	Expect(!engine.Book().BestAsk().has_value(), "no asks are left");

	SubmitOrder(engine, 6, equili::Side::Buy, 314'800, 2'000); // order 6
	const equili::SubmitResult postTaking{SubmitOrder(engine, 7, equili::Side::Sell, 314'800, 1'000, equili::TimeInForce::PostOnly)};
	Expect(postTaking.rejectReason == equili::RejectReason::PostOnlyWouldTake, "post-only at the bid price would take, so it's rejected");
	const equili::SubmitResult postResting{SubmitOrder(engine, 7, equili::Side::Sell, 314'900, 1'000, equili::TimeInForce::PostOnly)};
	Expect(postResting.orderId == 7 && postResting.rested == 1'000 && !postResting.doneReason.has_value(), "post-only one tick higher rests");
	engine.Book().Print(std::cout);
}

void TestSelfTradePrevention()
{
	equili::MatchingEngine engine{ethUsdc, TestAccount(99)}; // account 99 collects the fees
	FundAccounts(engine);
	std::cout << "\nSelf-trade prevention:\n";
	SubmitOrder(engine, 2, equili::Side::Sell, 315'000, 4'000); // order 1
	SubmitOrder(engine, 1, equili::Side::Sell, 315'000, 5'000); // order 2: A's own ask, behind order 1
	SubmitOrder(engine, 3, equili::Side::Sell, 315'100, 6'000); // order 3

	const equili::SubmitResult a1{SubmitOrder(engine, 1, equili::Side::Buy, 315'100, 12'000)};
	PrintTrades(a1.trades);
	engine.Book().Print(std::cout);
	Expect(a1.trades.size() == 1 && a1.trades[0].makerOrderId == 1 && a1.trades[0].quantity == 4'000, "A buys order 1 first");
	Expect(a1.doneReason == equili::DoneReason::SelfTradePrevented && a1.rested == 0, "matching stops at A's own order, and the rest of A's buy is cancelled");
	Expect(engine.Book().LevelOrderIds(equili::Side::Sell, 315'000) == std::vector<equili::OrderId>{2}, "A's own ask is untouched");
	Expect(engine.Book().LevelQuantity(equili::Side::Sell, 315'100) == 6'000 && !engine.Book().BestBid().has_value(), "order 3 is untouched and nothing rests");

	const equili::SubmitResult fok{SubmitOrder(engine, 1, equili::Side::Buy, 315'100, 3'000, equili::TimeInForce::Fok)};
	Expect(fok.rejectReason == equili::RejectReason::FokNotFillable, "FOK can't skip A's own ask, so it's rejected");
}

void TestBalances()
{
	equili::MatchingEngine engine{ethUsdc, TestAccount(99)}; // account 99 collects the fees
	const equili::AssetId eth{ethUsdc.baseAsset};
	const equili::AssetId usdc{ethUsdc.quoteAsset};
	std::cout << "\nBalances (spec 16):\n";

	engine.Deposit(TestAccount(1), usdc, 10'000 * equili::Pow10(6)); // A: 10,000 USDC
	engine.Deposit(TestAccount(2), eth, 5 * equili::Pow10(18));      // B: 5 ETH
	SubmitOrder(engine, 2, equili::Side::Sell, 315'025, 20'000);     // B sells 2.0 ETH at 3150.25
	Expect(engine.Balances().Get(TestAccount(2), eth).locked == 2 * equili::Pow10(18), "B's sell locks 2.0 ETH");

	const equili::SubmitResult a1{SubmitOrder(engine, 1, equili::Side::Buy, 315'100, 25'000)}; // A buys 2.5 ETH at 3151.00
	const equili::Trade& trade{a1.trades[0]};
	Expect(trade.quoteAmount == 6'300'500'000 && trade.takerFee == 6'300'500 && trade.makerFee == 0, "6300.50 USDC changes hands, the taker pays 6.3005 USDC in fees");

	PrintBalance(engine, "A", 1, usdc);
	PrintBalance(engine, "A", 1, eth);
	PrintBalance(engine, "B", 2, usdc);
	PrintBalance(engine, "B", 2, eth);
	PrintBalance(engine, "FEE", 99, usdc);
	const equili::Balance aUsdc{engine.Balances().Get(TestAccount(1), usdc)};
	Expect(aUsdc.available == 2'116'124'000 && aUsdc.locked == 1'577'075'500, "A: 2116.124 USDC available, 1577.0755 locked for the 0.5 ETH bid");
	Expect(engine.Balances().Get(TestAccount(1), eth).available == 2 * equili::Pow10(18), "A has 2.0 ETH");
	Expect(engine.Balances().Get(TestAccount(2), usdc).available == 6'300'500'000, "B has 6300.5 USDC");
	Expect(engine.Balances().Get(TestAccount(2), eth).available == 3 * equili::Pow10(18) && engine.Balances().Get(TestAccount(2), eth).locked == 0, "B has 3.0 ETH, nothing locked");
	Expect(engine.Balances().Get(TestAccount(99), usdc).available == 6'300'500, "the fee account has 6.3005 USDC");
	Expect(engine.Balances().Total(usdc) == 10'000 * equili::Pow10(6) && engine.Balances().Total(eth) == 5 * equili::Pow10(18), "no money appeared or disappeared (spec 10.5)");
	Expect(LocksMatchOrders(engine, 1) && LocksMatchOrders(engine, 2), "locked balances match the resting orders (spec 10.2)");

	Expect(!engine.Cancel(TestAccount(2), a1.orderId), "B can't cancel A's order");
	Expect(engine.Cancel(TestAccount(1), a1.orderId), "A cancels the 0.5 ETH bid");
	Expect(engine.Balances().Get(TestAccount(1), usdc).available == 3'693'199'500 && engine.Balances().Get(TestAccount(1), usdc).locked == 0, "the cancel returns all 1577.0755 USDC");

	const equili::SubmitResult tooBig{SubmitOrder(engine, 1, equili::Side::Buy, 315'100, 20'000)};
	Expect(tooBig.rejectReason == equili::RejectReason::InsufficientBalance, "A can't buy 2.0 ETH more: it would lock 6308.302 USDC");
	Expect(SubmitOrder(engine, 7, equili::Side::Buy, 315'100, 1'000).rejectReason == equili::RejectReason::UnknownAccount, "account 7 never deposited");
	Expect(engine.Submit(equili::NewOrder{.account = TestAccount(1), .side = equili::Side::Buy, .price = 315'100, .quantity = 1'000, .maxFeeBps = 5}).rejectReason == equili::RejectReason::FeeLimitTooLow, "a fee cap below the taker fee is rejected");
	Expect(engine.Submit(equili::NewOrder{.account = TestAccount(1), .side = equili::Side::Buy, .price = 315'100, .quantity = 1'000, .maxFeeBps = 1'001}).rejectReason == equili::RejectReason::FeeLimitTooHigh, "a fee cap above 10% is rejected");

	const equili::SubmitResult ioc{SubmitOrder(engine, 1, equili::Side::Buy, 315'100, 1'000, equili::TimeInForce::Ioc)};
	Expect(ioc.doneReason == equili::DoneReason::IocRemainderCancelled && engine.Balances().Get(TestAccount(1), usdc).available == 3'693'199'500, "an IOC with nothing to buy gives its whole lock back");

	std::cout << "\nA resting buy gets its unused fee back:\n";
	engine.Deposit(TestAccount(3), usdc, 10'000 * equili::Pow10(6)); // C: 10,000 USDC
	engine.Deposit(TestAccount(4), eth, equili::Pow10(18));          // D: 1 ETH
	SubmitOrder(engine, 3, equili::Side::Buy, 315'000, 10'000);      // C bids for 1.0 ETH at 3150.00 and locks 3153.15 USDC
	SubmitOrder(engine, 4, equili::Side::Sell, 315'000, 4'000);      // D sells 0.4 ETH into it
	PrintBalance(engine, "C", 3, usdc);
	PrintBalance(engine, "D", 4, usdc);
	const equili::Balance cUsdc{engine.Balances().Get(TestAccount(3), usdc)};
	Expect(cUsdc.locked == 1'891'890'000, "C keeps exactly the lock for its 0.6 ETH");
	Expect(cUsdc.available == 6'848'110'000, "the 1.26 USDC fee C reserved for the filled 0.4 ETH comes back: maker fee is 0");
	Expect(engine.Balances().Get(TestAccount(4), usdc).available == 1'258'740'000, "D gets 1260 USDC minus its 1.26 USDC taker fee");
	Expect(LocksMatchOrders(engine, 3) && LocksMatchOrders(engine, 4), "locked balances still match the resting orders");
	Expect(engine.Balances().Total(usdc) == 20'000 * equili::Pow10(6) && engine.Balances().Total(eth) == 6 * equili::Pow10(18), "still no money from nowhere");
}

void TestEvents()
{
	equili::MatchingEngine engine{ethUsdc, TestAccount(99)}; // account 99 collects the fees
	std::cout << "\nEvents (spec 16):\n";
	engine.Deposit(TestAccount(1), ethUsdc.quoteAsset, 10'000 * equili::Pow10(6)); // A: 10,000 USDC
	engine.Deposit(TestAccount(2), ethUsdc.baseAsset, 5 * equili::Pow10(18));      // B: 5 ETH
	const std::vector<equili::Event> deposits{engine.TakeEvents()};
	PrintEvents(deposits);
	Expect(deposits.size() == 2 && std::holds_alternative<equili::DepositCredited>(deposits[0]), "each deposit reports DepositCredited");

	SubmitOrder(engine, 2, equili::Side::Sell, 315'025, 20'000); // B sells 2.0 ETH at 3150.25
	const std::vector<equili::Event> sell{engine.TakeEvents()};
	PrintEvents(sell);
	Expect(sell.size() == 2 && std::holds_alternative<equili::OrderAccepted>(sell[0]) && std::holds_alternative<equili::OrderRested>(sell[1]), "B's sell: accepted, then rested");

	SubmitOrder(engine, 1, equili::Side::Buy, 315'100, 25'000); // A buys 2.5 ETH at 3151.00
	const std::vector<equili::Event> buy{engine.TakeEvents()};
	PrintEvents(buy);
	Expect(buy.size() == 4, "A's buy: four events");
	const auto* trade{std::get_if<equili::Trade>(&buy[1])};
	Expect(trade != nullptr && trade->quantity == 20'000 && trade->price == 315'025 && trade->takerFee == 6'300'500, "then the trade");
	const auto* makerDone{std::get_if<equili::OrderDone>(&buy[2])};
	Expect(makerDone != nullptr && makerDone->orderId == 1 && makerDone->reason == equili::DoneReason::Filled && makerDone->filled == 20'000, "then B's order is done: filled");
	const auto* rested{std::get_if<equili::OrderRested>(&buy[3])};
	Expect(rested != nullptr && rested->orderId == 2 && rested->remaining == 5'000, "then A's 0.5 ETH rests");

	engine.Cancel(TestAccount(2), 2); // B tries to cancel A's order
	engine.Cancel(TestAccount(1), 2); // A cancels it
	const std::vector<equili::Event> cancels{engine.TakeEvents()};
	PrintEvents(cancels);
	const auto* rejected{std::get_if<equili::CancelRejected>(&cancels[0])};
	Expect(cancels.size() == 2 && rejected != nullptr && rejected->reason == equili::RejectReason::UnknownOrder, "B's cancel is rejected");
	const auto* cancelled{std::get_if<equili::OrderDone>(&cancels[1])};
	Expect(cancelled != nullptr && cancelled->reason == equili::DoneReason::Cancelled && cancelled->filled == 20'000 && cancelled->remaining == 5'000, "A's cancel: done, 2.0 ETH filled, 0.5 ETH cancelled");

	SubmitOrder(engine, 1, equili::Side::Buy, 315'100, 30'000); // 3.0 ETH: more than A can pay for
	const std::vector<equili::Event> tooBig{engine.TakeEvents()};
	PrintEvents(tooBig);
	const auto* orderRejected{std::get_if<equili::OrderRejected>(&tooBig[0])};
	Expect(tooBig.size() == 1 && orderRejected != nullptr && orderRejected->reason == equili::RejectReason::InsufficientBalance, "a rejected order reports only OrderRejected");
	Expect(engine.TakeEvents().empty(), "taking the events empties the list");
}

void Expect(const bool condition, const char* description)
{
	if (!condition)
	{
		std::cerr << "  FAILED: " << description << '\n';
		std::exit(1);
	}
}

void FundAccounts(equili::MatchingEngine& engine)
{
	for (std::uint8_t account{1}; account <= 8; ++account)
	{
		engine.Deposit(TestAccount(account), ethUsdc.baseAsset, equili::Pow10(21));  // 1,000 ETH
		engine.Deposit(TestAccount(account), ethUsdc.quoteAsset, equili::Pow10(12)); // 1,000,000 USDC
	}
}

equili::SubmitResult SubmitOrder(equili::MatchingEngine& engine, const std::uint8_t account, const equili::Side side, const equili::Price price, const equili::Quantity quantity, const equili::TimeInForce timeInForce)
{
	return engine.Submit(equili::NewOrder{.account = TestAccount(account), .side = side, .timeInForce = timeInForce, .price = price, .quantity = quantity, .maxFeeBps = ethUsdc.takerFeeBps});
}

void PrintTrades(const std::vector<equili::Trade>& trades)
{
	for (const equili::Trade& trade : trades)
	{
		std::cout << "  TRADE " << trade.id << ": " << trade.quantity << " at " << trade.price << " (maker " << trade.makerOrderId << ", taker " << trade.takerOrderId << ")\n";
	}
}

void PrintBalance(const equili::MatchingEngine& engine, const char* name, const std::uint8_t account, const equili::AssetId asset)
{
	const equili::Balance balance{engine.Balances().Get(TestAccount(account), asset)};
	std::cout << "  " << name << (asset == ethUsdc.baseAsset ? " ETH" : " USDC") << ": available " << equili::ToString(balance.available) << ", locked " << equili::ToString(balance.locked) << '\n';
}

bool LocksMatchOrders(const equili::MatchingEngine& engine, const std::uint8_t account)
{
	equili::Amount usdcInOrders{};
	equili::Amount ethInOrders{};
	engine.Book().ForEachOrder(equili::Side::Buy, [&](const equili::Order& order)
	{
		if (order.account == TestAccount(account)) usdcInOrders += equili::BuyLock(ethUsdc, order.price, order.remaining, order.maxFeeBps);
		return true;
	});
	engine.Book().ForEachOrder(equili::Side::Sell, [&](const equili::Order& order)
	{
		if (order.account == TestAccount(account)) ethInOrders += equili::BaseAmount(ethUsdc, order.remaining);
		return true;
	});
	return engine.Balances().Get(TestAccount(account), ethUsdc.quoteAsset).locked == usdcInOrders && engine.Balances().Get(TestAccount(account), ethUsdc.baseAsset).locked == ethInOrders;
}

struct EventPrinter
{
	void operator()(const equili::DepositCredited& event) const
	{
		std::cout << "  deposit: account " << static_cast<int>(event.account.back()) << ", asset " << event.asset << ", amount " << equili::ToString(event.amount) << '\n';
	}

	void operator()(const equili::OrderAccepted& event) const
	{
		std::cout << "  accepted: order " << event.orderId << ", account " << static_cast<int>(event.account.back()) << ", " << (event.side == equili::Side::Buy ? "buy " : "sell ") << event.quantity << " at " << event.price << '\n';
	}

	void operator()(const equili::OrderRejected& event) const
	{
		std::cout << "  rejected: account " << static_cast<int>(event.account.back()) << ", " << equili::Name(event.reason) << '\n';
	}

	void operator()(const equili::Trade& event) const
	{
		std::cout << "  trade " << event.id << ": " << event.quantity << " at " << event.price << ", maker order " << event.makerOrderId << ", taker order " << event.takerOrderId << ", taker fee " << equili::ToString(event.takerFee) << '\n';
	}

	void operator()(const equili::OrderRested& event) const
	{
		std::cout << "  rested: order " << event.orderId << ", " << event.remaining << " at " << event.price << '\n';
	}

	void operator()(const equili::OrderDone& event) const
	{
		std::cout << "  done: order " << event.orderId << ", " << equili::Name(event.reason) << ", filled " << event.filled << ", remaining " << event.remaining << '\n';
	}

	void operator()(const equili::CancelRejected& event) const
	{
		std::cout << "  cancel rejected: order " << event.orderId << ", " << equili::Name(event.reason) << '\n';
	}
};

void PrintEvents(const std::vector<equili::Event>& events)
{
	for (const equili::Event& event : events)
	{
		std::visit(EventPrinter{}, event);
	}
}

equili::Address TestAccount(const std::uint8_t number)
{
	equili::Address address{};
	address.back() = number;
	return address;
}
