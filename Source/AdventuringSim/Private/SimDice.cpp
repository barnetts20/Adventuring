// Adventuring - headless rules core.

#include "SimDice.h"
#include "SimRng.h"

namespace
{
	/** Reads a run of digits starting at Index. Returns false if there are none. */
	bool ReadNumber(const FString& Text, int32& Index, int32& OutValue)
	{
		const int32 Start = Index;
		int64 Value = 0;
		while (Index < Text.Len() && FChar::IsDigit(Text[Index]))
		{
			Value = Value * 10 + (Text[Index] - TEXT('0'));
			if (Value > 100000)
			{
				return false;
			}
			++Index;
		}
		OutValue = static_cast<int32>(Value);
		return Index > Start;
	}
}

bool FSimDice::Parse(const FString& Text, FSimDice& OutDice)
{
	FString Clean = Text.Replace(TEXT(" "), TEXT("")).ToLower();
	if (Clean.IsEmpty())
	{
		return false;
	}

	FSimDice Result;
	int32 Index = 0;

	const int32 DPos = Clean.Find(TEXT("d"));
	if (DPos == INDEX_NONE)
	{
		// Flat number, optionally signed.
		int32 Sign = 1;
		if (Clean[0] == TEXT('-') || Clean[0] == TEXT('+'))
		{
			Sign = Clean[0] == TEXT('-') ? -1 : 1;
			Index = 1;
		}
		int32 Value = 0;
		if (!ReadNumber(Clean, Index, Value) || Index != Clean.Len())
		{
			return false;
		}
		Result.Bonus = Sign * Value;
		OutDice = Result;
		return true;
	}

	// Count (optional, defaults to 1).
	if (DPos == 0)
	{
		Result.Count = 1;
	}
	else if (!ReadNumber(Clean, Index, Result.Count) || Index != DPos)
	{
		return false;
	}

	// Sides.
	Index = DPos + 1;
	if (!ReadNumber(Clean, Index, Result.Sides) || Result.Sides < 1)
	{
		return false;
	}

	// Optional bonus.
	if (Index < Clean.Len())
	{
		const TCHAR SignChar = Clean[Index];
		if (SignChar != TEXT('+') && SignChar != TEXT('-'))
		{
			return false;
		}
		++Index;
		int32 Value = 0;
		if (!ReadNumber(Clean, Index, Value) || Index != Clean.Len())
		{
			return false;
		}
		Result.Bonus = SignChar == TEXT('-') ? -Value : Value;
	}

	if (!Result.IsValid())
	{
		return false;
	}

	OutDice = Result;
	return true;
}

int32 FSimDice::Roll(FSimRng& Rng) const
{
	return (Count > 0 ? Rng.RollDice(Count, Sides) : 0) + Bonus;
}

FString FSimDice::ToString() const
{
	if (Count == 0)
	{
		return FString::Printf(TEXT("%d"), Bonus);
	}

	FString Result = FString::Printf(TEXT("%dd%d"), Count, Sides);
	if (Bonus > 0)
	{
		Result += FString::Printf(TEXT("+%d"), Bonus);
	}
	else if (Bonus < 0)
	{
		Result += FString::Printf(TEXT("%d"), Bonus);
	}
	return Result;
}
