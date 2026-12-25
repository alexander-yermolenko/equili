#pragma once

#include "order.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <optional>
#include <ostream>
#include <unordered_map>
#include <vector>

namespace equili
{
	struct LevelChange
	{
		Side side{};
		Price price{};
		Quantity totalQuantity{};
		std::uint32_t orderCount{};
	};

	class OrderBook
	{
	public:
		OrderBook() = default;
		OrderBook(const OrderBook&) = delete;
		OrderBook& operator=(const OrderBook&) = delete;
		OrderBook(OrderBook&&) = default;
		OrderBook& operator=(OrderBook&&) = default;

		bool Add(const Order&);
		bool Cancel(OrderId);
		const Order* Find(OrderId) const;

		std::optional<Price> BestBid() const;
		std::optional<Price> BestAsk() const;
		Quantity LevelQuantity(Side, Price) const;
		std::size_t LevelOrderCount(Side, Price) const;
		std::vector<OrderId> LevelOrderIds(Side, Price) const;
		void Print(std::ostream&) const;
		const Order* BestOrder(Side) const;
		void FillBest(Side, Quantity);
		void ForEachOrder(Side, const std::function<bool(const Order&)>&) const;
		std::vector<LevelChange> TakeChanges();

	private:
		struct Level
		{
			std::list<Order> orders{};
			Quantity total{};
		};

		struct BestFirst
		{
			Side side{};

			bool operator()(const Price left, const Price right) const
			{
				return side == Side::Buy ? left > right : left < right;
			}
		};

		using Levels = std::map<Price, Level, BestFirst>;

		struct LevelState
		{
			Quantity total{};
			std::size_t orders{};

			bool operator==(const LevelState&) const = default;
		};

		using Touched = std::map<Price, LevelState, BestFirst>;

		struct Locator
		{
			Side side{};
			Price price{};
			std::list<Order>::iterator position{};
		};

		Levels& SideLevels(Side);
		const Levels& SideLevels(Side) const;
		const Level* FindLevel(Side, Price) const;
		LevelState StateOf(Side, Price) const;
		void Touch(Side, Price);

		Levels bids{BestFirst{Side::Buy}};
		Levels asks{BestFirst{Side::Sell}};
		std::unordered_map<OrderId, Locator> index{};
		Touched touchedBids{BestFirst{Side::Buy}};
		Touched touchedAsks{BestFirst{Side::Sell}};
	};
}
