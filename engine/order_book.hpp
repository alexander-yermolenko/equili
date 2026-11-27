#pragma once

#include "order.hpp"

#include <cstddef>
#include <functional>
#include <list>
#include <map>
#include <optional>
#include <ostream>
#include <unordered_map>
#include <vector>

namespace equili
{
	class OrderBook
	{
	public:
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

		struct Locator
		{
			Side side{};
			Price price{};
			std::list<Order>::iterator position{};
		};

		Levels& SideLevels(Side);
		const Levels& SideLevels(Side) const;
		const Level* FindLevel(Side, Price) const;

		Levels bids{BestFirst{Side::Buy}};
		Levels asks{BestFirst{Side::Sell}};
		std::unordered_map<OrderId, Locator> index{};
	};
}
