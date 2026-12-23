#pragma once

#include "types.hpp"

#include <map>
#include <utility>
#include <vector>

namespace equili
{
	struct Balance
	{
		Amount available{};
		Amount locked{};

		bool operator==(const Balance&) const = default;
	};

	struct BalanceChange
	{
		Address account{};
		AssetId asset{};
		Balance balance{};
	};

	class Ledger
	{
	public:
		void Open(const Address&);
		void Credit(const Address&, AssetId, Amount);
		void Debit(const Address&, AssetId, Amount);
		bool Lock(const Address&, AssetId, Amount);
		void Unlock(const Address&, AssetId, Amount);
		void SpendLocked(const Address&, AssetId, Amount);

		bool HasAccount(const Address&) const;
		Balance Get(const Address&, AssetId) const;
		Amount Total(AssetId) const;
		std::vector<BalanceChange> TakeChanges();

	private:
		Balance& Touch(const Address&, AssetId);

		std::map<Address, std::map<AssetId, Balance>> accounts{};
		std::map<std::pair<Address, AssetId>, Balance> before{};
	};
}
