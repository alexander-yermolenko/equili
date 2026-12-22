#include "events.hpp"
#include "types.hpp"

namespace equili
{
	const char* Name(const RejectReason reason)
	{
		switch (reason)
		{
			case RejectReason::UnknownMarket: return "UnknownMarket";
			case RejectReason::MarketHalted: return "MarketHalted";
			case RejectReason::UnknownAccount: return "UnknownAccount";
			case RejectReason::UnknownAsset: return "UnknownAsset";
			case RejectReason::InvalidPrice: return "InvalidPrice";
			case RejectReason::InvalidQuantity: return "InvalidQuantity";
			case RejectReason::InvalidAmount: return "InvalidAmount";
			case RejectReason::FeeLimitTooLow: return "FeeLimitTooLow";
			case RejectReason::FeeLimitTooHigh: return "FeeLimitTooHigh";
			case RejectReason::Expired: return "Expired";
			case RejectReason::ExpiryTooFar: return "ExpiryTooFar";
			case RejectReason::DuplicateOrder: return "DuplicateOrder";
			case RejectReason::TooManyOpenOrders: return "TooManyOpenOrders";
			case RejectReason::InsufficientBalance: return "InsufficientBalance";
			case RejectReason::PostOnlyWouldTake: return "PostOnlyWouldTake";
			case RejectReason::FokNotFillable: return "FokNotFillable";
			case RejectReason::UnknownOrder: return "UnknownOrder";
			case RejectReason::DuplicateAsset: return "DuplicateAsset";
			case RejectReason::InvalidAsset: return "InvalidAsset";
			case RejectReason::DuplicateMarket: return "DuplicateMarket";
			case RejectReason::InvalidMarket: return "InvalidMarket";
		}
		return "?";
	}

	const char* Name(const DoneReason reason)
	{
		switch (reason)
		{
			case DoneReason::Filled: return "Filled";
			case DoneReason::Cancelled: return "Cancelled";
			case DoneReason::Expired: return "Expired";
			case DoneReason::IocRemainderCancelled: return "IocRemainderCancelled";
			case DoneReason::SelfTradePrevented: return "SelfTradePrevented";
			case DoneReason::ChainCancelled: return "ChainCancelled";
			case DoneReason::ForcedExit: return "ForcedExit";
		}
		return "?";
	}

	const char* Name(const MarketStatus status)
	{
		switch (status)
		{
			case MarketStatus::Open: return "Open";
			case MarketStatus::Halted: return "Halted";
		}
		return "?";
	}

	const char* Name(const CommandType command)
	{
		switch (command)
		{
			case CommandType::AddAsset: return "AddAsset";
			case CommandType::AddMarket: return "AddMarket";
			case CommandType::SetMarketStatus: return "SetMarketStatus";
			case CommandType::SetMarketFees: return "SetMarketFees";
		}
		return "?";
	}
}
