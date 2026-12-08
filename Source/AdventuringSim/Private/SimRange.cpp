// Adventuring - headless rules core.

#include "SimRange.h"
#include "SimRng.h"

namespace
{
	/** Reads a non-negative decimal number ("12", "4.5") starting at Index. */
	bool ReadDecimal(const FString& Text, int32& Index, double& OutValue)
	{
		const int32 Start = Index;
		double Value = 0.0;
		while (Index < Text.Len() && FChar::IsDigit(Text[Index]))
		{
			Value = Value * 10.0 + (Text[Index] - TEXT('0'));
			if (Value > 1.0e6)
			{
				return false;
			}
			++Index;
		}
		const bool bWhole = Index > Start;
		if (Index < Text.Len() && Text[Index] == TEXT('.'))
		{
			++Index;
			double Scale = 0.1;
			const int32 FractionStart = Index;
			while (Index < Text.Len() && FChar::IsDigit(Text[Index]))
			{
				Value += (Text[Index] - TEXT('0')) * Scale;
				Scale *= 0.1;
				++Index;
			}
			if (Index == FractionStart)
			{
				return false;
			}
		}
		else if (!bWhole)
		{
			return false;
		}
		OutValue = Value;
		return true;
	}

	/** A signed decimal: "-2", "+3", "4.5". */
	bool ReadSigned(const FString& Text, int32& Index, double& OutValue)
	{
		double Sign = 1.0;
		if (Index < Text.Len() && (Text[Index] == TEXT('-') || Text[Index] == TEXT('+')))
		{
			Sign = Text[Index] == TEXT('-') ? -1.0 : 1.0;
			++Index;
		}
		double Value = 0.0;
		if (!ReadDecimal(Text, Index, Value))
		{
			return false;
		}
		OutValue = Sign * Value;
		return true;
	}

	/** The old dice text: "d8", "2d6", "1d4+1", "2d6-1". */
	bool ParseDice(const FString& Clean, FSimRange& OutRange, FSimRange* OutStep)
	{
		const int32 DPos = Clean.Find(TEXT("d"));
		if (DPos == INDEX_NONE)
		{
			return false;
		}
		int32 Index = 0;
		double Count = 1.0;
		if (DPos > 0 && (!ReadDecimal(Clean, Index, Count) || Index != DPos || Count != FMath::FloorToDouble(Count)))
		{
			return false;
		}
		Index = DPos + 1;
		double Sides = 0.0;
		if (!ReadDecimal(Clean, Index, Sides) || Sides < 1.0 || Sides != FMath::FloorToDouble(Sides))
		{
			return false;
		}
		double Bonus = 0.0;
		if (Index < Clean.Len())
		{
			if (Clean[Index] != TEXT('+') && Clean[Index] != TEXT('-'))
			{
				return false;
			}
			if (!ReadSigned(Clean, Index, Bonus) || Index != Clean.Len() || Bonus != FMath::FloorToDouble(Bonus))
			{
				return false;
			}
		}
		OutRange = FSimRange(Count + Bonus, Count * Sides + Bonus);
		if (OutStep)
		{
			*OutStep = FSimRange(1.0, Sides);
		}
		return true;
	}
}

bool FSimRange::Parse(const FString& Text, FSimRange& OutRange, FSimRange* OutStep)
{
	const FString Clean = Text.Replace(TEXT(" "), TEXT("")).ToLower();
	if (Clean.IsEmpty())
	{
		return false;
	}
	if (Clean.Contains(TEXT("d")))
	{
		return ParseDice(Clean, OutRange, OutStep);
	}
	if (OutStep)
	{
		*OutStep = FSimRange();
	}

	int32 Index = 0;
	double Low = 0.0;
	if (!ReadSigned(Clean, Index, Low))
	{
		return false;
	}
	if (Index == Clean.Len())
	{
		OutRange = Flat(Low);
		return true;
	}
	if (Clean[Index] != TEXT('-'))
	{
		return false;
	}
	++Index;
	double High = 0.0;
	if (!ReadSigned(Clean, Index, High) || Index != Clean.Len() || High < Low)
	{
		return false;
	}
	OutRange = FSimRange(Low, High);
	return true;
}

double FSimRange::Roll(FSimRng& Rng) const
{
	return Max > Min ? Rng.Uniform(Min, Max) : Min;
}

int32 FSimRange::RollWhole(FSimRng& Rng) const
{
	return SimRange::Whole(Roll(Rng));
}

FSimRange FSimRange::Tenths() const
{
	return FSimRange(FMath::RoundToDouble(Min * 10.0) / 10.0, FMath::RoundToDouble(Max * 10.0) / 10.0);
}

FString FSimRange::ToString() const
{
	if (IsFlat())
	{
		return SimRange::Number(Min);
	}
	return SimRange::Number(Min) + TEXT("-") + SimRange::Number(Max);
}

int32 SimRange::Whole(double Amount)
{
	return Amount >= 0.0 ? static_cast<int32>(FMath::FloorToDouble(Amount + 0.5)) : -static_cast<int32>(FMath::FloorToDouble(-Amount + 0.5));
}

FString SimRange::Number(double Value)
{
	const double Tenths = FMath::RoundToDouble(Value * 10.0);
	if (FMath::Fmod(Tenths, 10.0) == 0.0)
	{
		return FString::Printf(TEXT("%d"), static_cast<int32>(Tenths / 10.0));
	}
	return FString::Printf(TEXT("%.1f"), Tenths / 10.0);
}
