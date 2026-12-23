#include "order_book.hpp"
#include "types.hpp"

#include <iterator>
#include <vector>

namespace equili
{
	bool OrderBook::Add(const Order& order)
	{
		if (order.remaining <= 0 || index.contains(order.id)) return false;
		Touch(order.side, order.price);
		Level& level{SideLevels(order.side)[order.price]};
		level.orders.push_back(order);
		level.total += order.remaining;
		index.emplace(order.id, Locator{order.side, order.price, std::prev(level.orders.end())});
		return true;
	}

	bool OrderBook::Cancel(const OrderId id)
	{
		const auto found{index.find(id)};
		if (found == index.end()) return false;
		const Locator locator{found->second};
		Touch(locator.side, locator.price);
		Levels& levels{SideLevels(locator.side)};
		const auto levelIt{levels.find(locator.price)};
		Level& level{levelIt->second};
		level.total -= locator.position->remaining;
		level.orders.erase(locator.position);
		if (level.orders.empty()) levels.erase(levelIt);
		index.erase(found);
		return true;
	}

	const Order* OrderBook::Find(const OrderId id) const
	{
		const auto found{index.find(id)};
		if (found == index.end()) return nullptr;
		return &*found->second.position;
	}

	std::optional<Price> OrderBook::BestBid() const
	{
		if (bids.empty()) return std::nullopt;
		return bids.begin()->first;
	}

	std::optional<Price> OrderBook::BestAsk() const
	{
		if (asks.empty()) return std::nullopt;
		return asks.begin()->first;
	}

	Quantity OrderBook::LevelQuantity(const Side side, const Price price) const
	{
		const Level* level{FindLevel(side, price)};
		return level == nullptr ? 0 : level->total;
	}

	std::size_t OrderBook::LevelOrderCount(const Side side, const Price price) const
	{
		const Level* level{FindLevel(side, price)};
		return level == nullptr ? 0 : level->orders.size();
	}

	std::vector<OrderId> OrderBook::LevelOrderIds(const Side side, const Price price) const
	{
		std::vector<OrderId> ids{};
		const Level* level{FindLevel(side, price)};
		if (level != nullptr)
		{
			for (const Order& order : level->orders) ids.push_back(order.id);
		}
		return ids;
	}

	void OrderBook::Print(std::ostream& out) const
	{
		for (auto it{asks.rbegin()}; it != asks.rend(); ++it) out << "  ASK " << it->first << " x " << it->second.total << " (" << it->second.orders.size() << ")\n";
		out << "  ------\n";
		for (const auto& [price, level] : bids) out << "  BID " << price << " x " << level.total << " (" << level.orders.size() << ")\n";
	}

	const Order* OrderBook::BestOrder(const Side side) const
	{
		const Levels& levels{SideLevels(side)};
		if (levels.empty()) return nullptr;
		return &levels.begin()->second.orders.front();
	}

	void OrderBook::FillBest(const Side side, const Quantity quantity)
	{
		Levels& levels{SideLevels(side)};
		if (levels.empty()) return;
		const auto levelIt{levels.begin()};
		Touch(side, levelIt->first);
		Level& level{levelIt->second};
		Order& order{level.orders.front()};
		order.remaining -= quantity;
		level.total -= quantity;
		if (order.remaining == 0)
		{
			index.erase(order.id);
			level.orders.pop_front();
		}
		if (level.orders.empty()) levels.erase(levelIt);
	}

	void OrderBook::ForEachOrder(const Side side, const std::function<bool(const Order&)>& visit) const
	{
		for (const auto& [price, level] : SideLevels(side))
		{
			for (const Order& order : level.orders)
			{
				if (!visit(order)) return;
			}
		}
	}

	std::vector<LevelChange> OrderBook::TakeChanges()
	{
		std::vector<LevelChange> changes{};
		for (const Side side : {Side::Buy, Side::Sell})
		{
			Touched& touched{side == Side::Buy ? touchedBids : touchedAsks};
			for (const auto& [price, old] : touched)
			{
				const LevelState now{StateOf(side, price)};
				if (now != old) changes.push_back(LevelChange{.side = side, .price = price, .totalQuantity = now.total, .orderCount = static_cast<std::uint32_t>(now.orders)});
			}
			touched.clear();
		}
		return changes;
	}

	OrderBook::Levels& OrderBook::SideLevels(const Side side)
	{
		return side == Side::Buy ? bids : asks;
	}

	const OrderBook::Levels& OrderBook::SideLevels(const Side side) const
	{
		return side == Side::Buy ? bids : asks;
	}

	OrderBook::LevelState OrderBook::StateOf(const Side side, const Price price) const
	{
		return LevelState{.total = LevelQuantity(side, price), .orders = LevelOrderCount(side, price)};
	}

	void OrderBook::Touch(const Side side, const Price price)
	{
		Touched& touched{side == Side::Buy ? touchedBids : touchedAsks};
		touched.try_emplace(price, StateOf(side, price));
	}

	const OrderBook::Level* OrderBook::FindLevel(const Side side, const Price price) const
	{
		const Levels& levels{SideLevels(side)};
		const auto found{levels.find(price)};
		return found == levels.end() ? nullptr : &found->second;
	}
}
