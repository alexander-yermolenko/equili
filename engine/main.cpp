#include "matching_engine.hpp"
#include "units.hpp"

#include <cstdint>
#include <cstdlib>
#include <iostream>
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
void Expect(bool, const char*);
equili::SubmitResult SubmitOrder(equili::MatchingEngine&, std::uint8_t, equili::Side, equili::Price, equili::Quantity, equili::TimeInForce = equili::TimeInForce::Gtc);
void PrintTrades(const std::vector<equili::Trade>&);
equili::Address TestAccount(std::uint8_t);

int main()
{
	TestLimitOrders();
	TestTimeInForce();
	TestSelfTradePrevention();
	std::cout << "\nAll checks passed\n";
	return 0;
}

void TestLimitOrders()
{
	equili::MatchingEngine engine{ethUsdc};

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
	Expect(!engine.Cancel(1), "B's filled order is gone, so it can't be cancelled");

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
	Expect(engine.Cancel(8) && !engine.Book().BestBid().has_value(), "cancel works through the engine");
}

void TestTimeInForce()
{
	equili::MatchingEngine engine{ethUsdc};
	std::cout << "\nIOC, FOK and post-only:\n";
	SubmitOrder(engine, 2, equili::Side::Sell, 315'000, 10'000); // order 1
	SubmitOrder(engine, 3, equili::Side::Sell, 315'100, 10'000); // order 2

	const equili::SubmitResult ioc{SubmitOrder(engine, 4, equili::Side::Buy, 315'000, 15'000, equili::TimeInForce::Ioc)};
	PrintTrades(ioc.trades);
	Expect(ioc.orderId == 3 && ioc.trades.size() == 1 && ioc.trades[0].quantity == 10'000, "IOC buys the 1.0 ETH at 3150.00");
	Expect(ioc.doneReason == equili::DoneReason::IocRemainderCancelled && ioc.rested == 0, "IOC cancels the other 0.5 ETH instead of resting it");
	Expect(!engine.Book().BestBid().has_value(), "no bid was left behind");

	const equili::SubmitResult market{SubmitOrder(engine, 4, equili::Side::Buy, ethUsdc.maxPrice, 3'000, equili::TimeInForce::Ioc)};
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
	equili::MatchingEngine engine{ethUsdc};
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

void Expect(const bool condition, const char* description)
{
	if (!condition)
	{
		std::cerr << "  FAILED: " << description << '\n';
		std::exit(1);
	}
}

equili::SubmitResult SubmitOrder(equili::MatchingEngine& engine, const std::uint8_t account, const equili::Side side, const equili::Price price, const equili::Quantity quantity, const equili::TimeInForce timeInForce)
{
	return engine.Submit(equili::NewOrder{.account = TestAccount(account), .side = side, .timeInForce = timeInForce, .price = price, .quantity = quantity});
}

void PrintTrades(const std::vector<equili::Trade>& trades)
{
	for (const equili::Trade& trade : trades)
	{
		std::cout << "  TRADE " << trade.id << ": " << trade.quantity << " at " << trade.price << " (maker " << trade.makerOrderId << ", taker " << trade.takerOrderId << ")\n";
	}
}

equili::Address TestAccount(const std::uint8_t number)
{
	equili::Address address{};
	address.back() = number;
	return address;
}
