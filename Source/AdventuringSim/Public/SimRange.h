// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"

struct FSimRng;

/**
 * A rolled amount: anything between Min and Max, uniformly, as a real number (Sam, 2026-11-30: ranges in the style
 * of Diablo 2 and Path of Exile instead of dice, so generation can vary every number continuously). Min == Max is a
 * flat amount. Damage, healing and Guard are summed as real numbers and rounded to whole points once, where they
 * land (SimRange::Whole).
 *
 * Text: "4-9", "4.5-9.2", "7", "-2". The loader also reads the old dice text ("2d6+1" is 3-13) so old data and saves
 * still load.
 */
struct ADVENTURINGSIM_API FSimRange
{
	double Min = 0.0;
	double Max = 0.0;

	FSimRange() = default;
	FSimRange(double InMin, double InMax)
		: Min(InMin), Max(InMax)
	{
	}

	static FSimRange Flat(double Value) { return FSimRange(Value, Value); }
	/** Count steps of 1 to Size each, as one range (Count 2, Size 6: 2-12). The old "2d6" as a range. */
	static FSimRange Steps(int32 Count, int32 Size) { return FSimRange(Count, static_cast<double>(Count) * Size); }

	/**
	 * Parses "A-B", "A" or the old dice text. Whitespace is ignored. False (OutRange untouched) on anything else.
	 * OutStep, if given, gets one die of old dice text ("2d6": 1-6) and is zeroed for everything else.
	 */
	static bool Parse(const FString& Text, FSimRange& OutRange, FSimRange* OutStep = nullptr);

	bool IsValid() const { return Max >= Min; }
	bool IsZero() const { return Min == 0.0 && Max == 0.0; }
	/** True when the range rolls anything above zero (Max > 0). */
	bool IsPositive() const { return Max > 0.0; }
	bool IsFlat() const { return Min == Max; }
	/** Has a spread to roll (what "has dice" used to mean). */
	bool IsRolled() const { return Max > Min; }
	double Average() const { return (Min + Max) * 0.5; }

	/** Uniform in [Min, Max]. Uses the stream only when the range has a spread. */
	double Roll(FSimRng& Rng) const;
	/** Roll, rounded to a whole number (SimRange::Whole). */
	int32 RollWhole(FSimRng& Rng) const;

	/** Both ends times Factor. */
	FSimRange operator*(double Factor) const { return FSimRange(Min * Factor, Max * Factor); }
	FSimRange operator+(const FSimRange& Other) const { return FSimRange(Min + Other.Min, Max + Other.Max); }
	FSimRange& operator+=(const FSimRange& Other) { Min += Other.Min; Max += Other.Max; return *this; }
	/** Shifts both ends. */
	FSimRange operator+(double Flat) const { return FSimRange(Min + Flat, Max + Flat); }
	FSimRange& operator+=(double Flat) { Min += Flat; Max += Flat; return *this; }

	/** Both ends rounded to tenths (what generated cards store, so the text shows exactly what rolls). */
	FSimRange Tenths() const;

	/** "4-9", "4.5-9.2", "7". Tenths at most. */
	FString ToString() const;

	bool operator==(const FSimRange& Other) const { return Min == Other.Min && Max == Other.Max; }
	bool operator!=(const FSimRange& Other) const { return !(*this == Other); }
};

namespace SimRange
{
	/** A real amount as whole points: rounded half away from zero. */
	ADVENTURINGSIM_API int32 Whole(double Amount);
	/** A number as text: whole numbers bare, otherwise one decimal ("7", "4.5"). */
	ADVENTURINGSIM_API FString Number(double Value);
}
