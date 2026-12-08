// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"

/**
 * Deterministic random stream for the sim (PCG32, O'Neill 2014).
 *
 * Small, fast, and identical on every platform and compiler, which is what the
 * sim needs for replays and for host-authoritative co-op later. Each consumer
 * (combat, loot, generation) owns its own stream so that, for example, rolling
 * extra loot never shifts the combat dice.
 */
struct ADVENTURINGSIM_API FSimRng
{
public:
	/** Seeds the stream. Streams with the same seed but a different StreamId are independent. */
	explicit FSimRng(uint64 InSeed = 0, uint64 InStreamId = 1);

	void Seed(uint64 InSeed, uint64 InStreamId = 1);

	/** Next raw 32-bit value. */
	uint32 NextUInt32();

	/** Uniform integer in [Min, Max], without modulo bias. Requires Max >= Min. */
	int32 RangeInclusive(int32 Min, int32 Max);

	/** Uniform real in [0, 1), 53 bits from two draws. */
	double NextUnit();

	/** Uniform real in [Min, Max). Requires Max >= Min. */
	double Uniform(double Min, double Max);

	/** Percentile roll, 1..100, higher is better. Hit, crit, check and quality chances are read off it. */
	int32 RollPercent() { return RangeInclusive(1, 100); }

	/** Raw state, for save games and replay checks. */
	uint64 GetState() const { return State; }
	uint64 GetIncrement() const { return Increment; }
	/** Puts back a state read with GetState and GetIncrement (save games): the stream carries on exactly where it was. */
	void SetRawState(uint64 InState, uint64 InIncrement)
	{
		State = InState;
		Increment = InIncrement | 1u;
	}

private:
	/** Uniform integer in [0, Bound). Bound must be > 0. */
	uint32 NextBounded(uint32 Bound);

	uint64 State = 0;
	uint64 Increment = 1;
};
