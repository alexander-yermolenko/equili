#include "events.hpp"

namespace equili
{
	const char* Name(const RejectReason reason)
	{
		switch (reason)
		{
			case RejectReason::UnknownAccount: return "UnknownAccount";
			case RejectReason::InvalidPrice: return "InvalidPrice";
			case RejectReason::InvalidQuantity: return "InvalidQuantity";
			case RejectReason::FeeLimitTooLow: return "FeeLimitTooLow";
			case RejectReason::FeeLimitTooHigh: return "FeeLimitTooHigh";
			case RejectReason::InsufficientBalance: return "InsufficientBalance";
			case RejectReason::PostOnlyWouldTake: return "PostOnlyWouldTake";
			case RejectReason::FokNotFillable: return "FokNotFillable";
			case RejectReason::UnknownOrder: return "UnknownOrder";
		}
		return "?";
	}

	const char* Name(const DoneReason reason)
	{
		switch (reason)
		{
			case DoneReason::Filled: return "Filled";
			case DoneReason::Cancelled: return "Cancelled";
			case DoneReason::IocRemainderCancelled: return "IocRemainderCancelled";
			case DoneReason::SelfTradePrevented: return "SelfTradePrevented";
		}
		return "?";
	}
}
