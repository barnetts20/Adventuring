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

	/** One die with the given number of sides: 1..Sides. */
	int32 RollDie(int32 Sides) { return RangeInclusive(1, Sides); }

	/** Sum of Count dice of the given size (e.g. 2d6 -> RollDice(2, 6)). */
	int32 RollDice(int32 Count, int32 Sides);

	/** Raw state, for save games and replay checks. */
	uint64 GetState() const { return State; }
	uint64 GetIncrement() const { return Increment; }

private:
	/** Uniform integer in [0, Bound). Bound must be > 0. */
	uint32 NextBounded(uint32 Bound);

	uint64 State = 0;
	uint64 Increment = 1;
};
