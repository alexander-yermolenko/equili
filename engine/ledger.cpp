#include "ledger.hpp"
#include "fatal.hpp"

#include <utility>

namespace equili
{
	Ledger::Ledger(AccountBalances balances) : accounts{std::move(balances)}
	{
	}

	void Ledger::Open(const Address& account)
	{
		accounts.try_emplace(account);
	}

	void Ledger::Credit(const Address& account, const AssetId asset, const Amount amount)
	{
		Balance& balance{Touch(account, asset)};
		if (amount > ~Amount{} - balance.available - balance.locked) Fatal("a balance is more than an Amount can hold");
		balance.available += amount;
	}

	void Ledger::Debit(const Address& account, const AssetId asset, const Amount amount)
	{
		Balance& balance{Touch(account, asset)};
		if (balance.available < amount) Fatal("debiting more than is available");
		balance.available -= amount;
	}

	bool Ledger::Lock(const Address& account, const AssetId asset, const Amount amount)
	{
		Balance& balance{Touch(account, asset)};
		if (balance.available < amount) return false;
		balance.available -= amount;
		balance.locked += amount;
		return true;
	}

	void Ledger::Unlock(const Address& account, const AssetId asset, const Amount amount)
	{
		Balance& balance{Touch(account, asset)};
		if (balance.locked < amount) Fatal("unlocking more than is locked");
		balance.locked -= amount;
		balance.available += amount;
	}

	void Ledger::SpendLocked(const Address& account, const AssetId asset, const Amount amount)
	{
		Balance& balance{Touch(account, asset)};
		if (balance.locked < amount) Fatal("spending more than is locked");
		balance.locked -= amount;
	}

	bool Ledger::HasAccount(const Address & account) const
	{
		return accounts.contains(account);
	}

	Balance Ledger::Get(const Address& account, const AssetId asset) const
	{
		const auto found{accounts.find(account)};
		if (found == accounts.end()) return {};
		const auto balance{found->second.find(asset)};
		if (balance == found->second.end()) return {};
		return balance->second;
	}

	const AccountBalances& Ledger::Accounts() const
	{
		return accounts;
	}

	std::vector<BalanceChange> Ledger::TakeChanges()
	{
		std::vector<BalanceChange> changes{};
		for (const auto& [key, old] : before)
		{
			const Balance now{Get(key.first, key.second)};
			if (now != old) changes.push_back(BalanceChange{.account = key.first, .asset = key.second, .balance = now});
		}
		before.clear();
		return changes;
	}

	Balance& Ledger::Touch(const Address& account, const AssetId asset)
	{
		Balance& balance{accounts[account][asset]};
		before.try_emplace({account, asset}, balance);
		return balance;
	}

	Amount Ledger::Total(const AssetId asset) const
	{
		Amount total{};
		for (const auto& [account, balances] : accounts)
		{
			const auto found{balances.find(asset)};
			if (found != balances.end()) total += found->second.available + found->second.locked;
		}
		return total;
	}
}
