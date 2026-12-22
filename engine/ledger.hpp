#pragma once

#include "types.hpp"

#include <map>

namespace equili
{
	struct Balance
	{
		Amount available{};
		Amount locked{};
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
	
	private:
		std::map<Address, std::map<AssetId, Balance>> accounts{};
	};
}
