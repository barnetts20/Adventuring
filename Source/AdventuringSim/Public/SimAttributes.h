// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimTypes.h"

/** The six attribute scores. Defaults to 10 across the board. */
struct ADVENTURINGSIM_API FSimAttributes
{
	static constexpr int32 Num = static_cast<int32>(ESimAttribute::Count);

	FSimAttributes();

	int32 Get(ESimAttribute Attribute) const { return Scores[Index(Attribute)]; }
	void Set(ESimAttribute Attribute, int32 Score) { Scores[Index(Attribute)] = Score; }
	void Add(ESimAttribute Attribute, int32 Delta) { Scores[Index(Attribute)] += Delta; }

	/** (score - 10) / 2, rounded down. */
	int32 Modifier(ESimAttribute Attribute) const;

	/** Total point-buy cost of these scores, or -1 if any score is outside 8..15. */
	int32 PointBuyTotal() const;

	bool operator==(const FSimAttributes& Other) const;

private:
	static int32 Index(ESimAttribute Attribute)
	{
		const int32 Value = static_cast<int32>(Attribute);
		check(Value >= 0 && Value < Num);
		return Value;
	}

	int32 Scores[Num];
};
