// Adventuring - headless rules core.

#include "SimRng.h"

FSimRng::FSimRng(uint64 InSeed, uint64 InStreamId)
{
	Seed(InSeed, InStreamId);
}

void FSimRng::Seed(uint64 InSeed, uint64 InStreamId)
{
	// Reference PCG32 seeding: the increment must be odd.
	State = 0;
	Increment = (InStreamId << 1u) | 1u;
	NextUInt32();
	State += InSeed;
	NextUInt32();
}

uint32 FSimRng::NextUInt32()
{
	const uint64 OldState = State;
	State = OldState * 6364136223846793005ULL + Increment;

	const uint32 XorShifted = static_cast<uint32>(((OldState >> 18u) ^ OldState) >> 27u);
	const uint32 Rot = static_cast<uint32>(OldState >> 59u);
	return (XorShifted >> Rot) | (XorShifted << ((0u - Rot) & 31u));
}

uint32 FSimRng::NextBounded(uint32 Bound)
{
	check(Bound > 0);

	// Rejection sampling (Lemire / PCG reference): discard the low values that
	// would make some results more likely than others.
	const uint32 Threshold = (0u - Bound) % Bound;
	for (;;)
	{
		const uint32 Value = NextUInt32();
		if (Value >= Threshold)
		{
			return Value % Bound;
		}
	}
}

int32 FSimRng::RangeInclusive(int32 Min, int32 Max)
{
	checkf(Max >= Min, TEXT("FSimRng::RangeInclusive called with Max (%d) < Min (%d)"), Max, Min);

	const uint64 Span = static_cast<uint64>(static_cast<int64>(Max) - static_cast<int64>(Min)) + 1u;
	if (Span > MAX_uint32)
	{
		// Full 32-bit range requested.
		return static_cast<int32>(NextUInt32());
	}

	return static_cast<int32>(static_cast<int64>(Min) + NextBounded(static_cast<uint32>(Span)));
}

double FSimRng::NextUnit()
{
	const uint64 High = NextUInt32() >> 5; // 27 bits
	const uint64 Low = NextUInt32() >> 6;  // 26 bits
	return static_cast<double>((High << 26) | Low) * (1.0 / 9007199254740992.0);
}

double FSimRng::Uniform(double Min, double Max)
{
	checkf(Max >= Min, TEXT("FSimRng::Uniform called with Max (%f) < Min (%f)"), Max, Min);
	return Min + (Max - Min) * NextUnit();
}
