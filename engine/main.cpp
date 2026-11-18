#include "order_book.hpp"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <vector>

void Expect(bool, const char*);
void AddOrder(equili::OrderBook&, equili::OrderId, std::uint8_t, equili::Side, equili::Price, equili::Quantity);
equili::Address TestAccount(std::uint8_t);

int main()
{
    const equili::OrderBook empty{};
    Expect(!empty.BestBid().has_value(), "an empty book has no best bid");
    Expect(!empty.BestAsk().has_value(), "an empty book has no best ask");

    equili::OrderBook book{};
    AddOrder(book, 1, 2, equili::Side::Sell, 315'025, 20'000); // 2.0 ETH at 3150.25
    AddOrder(book, 2, 3, equili::Side::Sell, 315'200, 10'000); // 1.0 ETH at 3152.00
    AddOrder(book, 3, 4, equili::Side::Sell, 315'025, 5'000);  // 0.5 ETH at 3150.25, behind order 1
    AddOrder(book, 4, 1, equili::Side::Buy, 314'900, 15'000);  // 1.5 ETH at 3149.00
    AddOrder(book, 5, 5, equili::Side::Buy, 314'950, 3'000);   // 0.3 ETH at 3149.50

    const equili::Order duplicate{.id = 2, .account = TestAccount(3), .side = equili::Side::Sell, .price = 316'000, .quantity = 1, .remaining = 1};
    Expect(!book.Add(duplicate), "a second order with id 2 is rejected");

    std::cout << "Book after five orders:\n";
    book.Print(std::cout);

    Expect(book.BestAsk() == 315'025, "best ask is 315025");
    Expect(book.BestBid() == 314'950, "best bid is 314950");
    Expect(book.LevelQuantity(equili::Side::Sell, 315'025) == 25'000, "ask level 315025 holds 25000 lots");
    Expect(book.LevelOrderCount(equili::Side::Sell, 315'025) == 2, "ask level 315025 holds 2 orders");
    Expect(book.LevelOrderIds(equili::Side::Sell, 315'025) == std::vector<equili::OrderId>{1, 3}, "order 1 is ahead of order 3");

        Expect(book.Cancel(1), "order 1 is cancelled");
    Expect(book.Cancel(5), "order 5 is cancelled");
    Expect(!book.Cancel(5), "order 5 cannot be cancelled twice");
    Expect(!book.Cancel(99), "unknown order 99 cannot be cancelled");

    std::cout << "Book after cancelling orders 1 and 5:\n";
    book.Print(std::cout);

    Expect(book.LevelQuantity(equili::Side::Sell, 315'025) == 5'000, "ask level 315025 holds 5000 lots");
    Expect(book.LevelOrderIds(equili::Side::Sell, 315'025) == std::vector<equili::OrderId>{3}, "only order 3 is left at 315025");
    Expect(book.BestBid() == 314'900, "best bid is now 314900");
    Expect(book.LevelOrderCount(equili::Side::Buy, 314'950) == 0, "bid level 314950 is gone");

    std::cout << "All order book checks passed\n";
    return 0;
}

void Expect(const bool condition, const char* const description)
{
    if (!condition)
    {
        std::cerr << "  FAILED: " << description << '\n';
        std::exit(1);
    }
}

void AddOrder(equili::OrderBook& book, const equili::OrderId id, const std::uint8_t account, const equili::Side side, const equili::Price price, const equili::Quantity quantity)
{
    const equili::Order order{.id = id, .account = TestAccount(account), .side = side, .price = price, .quantity = quantity, .remaining = quantity};
    Expect(book.Add(order), "the order is added");
}

equili::Address TestAccount(const std::uint8_t number)
{
    equili::Address address{}; // 20 zero bytes
    address.back() = number;   // 0x00…0N
    return address;
}
