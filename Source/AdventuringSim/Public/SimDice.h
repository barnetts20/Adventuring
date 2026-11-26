// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"

struct FSimRng;

/**
 * A dice expression such as "d8", "2d6" or "1d4+1". A plain number ("3") is
 * zero dice plus a flat bonus.
 */
struct ADVENTURINGSIM_API FSimDice
{
	int32 Count = 0;
	int32 Sides = 0;
	int32 Bonus = 0;

	FSimDice() = default;
	FSimDice(int32 InCount, int32 InSides, int32 InBonus = 0)
		: Count(InCount), Sides(InSides), Bonus(InBonus)
	{
	}

	/** Parses "NdS", "dS", "NdS+B", "NdS-B" or "B". Whitespace and case are ignored. */
	static bool Parse(const FString& Text, FSimDice& OutDice);

	bool IsValid() const { return Count >= 0 && (Count == 0 || Sides >= 1); }
	bool IsZero() const { return Count == 0 && Bonus == 0; }

	int32 Roll(FSimRng& Rng) const;
	int32 Min() const { return Count + Bonus; }
	int32 Max() const { return Count * Sides + Bonus; }
	double Average() const { return Count * (Sides + 1) * 0.5 + Bonus; }

	FString ToString() const;

	bool operator==(const FSimDice& Other) const
	{
		return Count == Other.Count && Sides == Other.Sides && Bonus == Other.Bonus;
	}
	bool operator!=(const FSimDice& Other) const { return !(*this == Other); }
};
