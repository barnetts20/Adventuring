// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"

/**
 * AdventuringSim is the deterministic combat and rules core.
 *
 * Rules for code in this module:
 *  - No UObjects, no UWorld, no engine subsystems. Core (and Json, privately) only.
 *  - No wall-clock time and no global RNG. All randomness comes from FSimRng
 *    streams owned by the sim state, so a fight replays from seed + commands.
 *  - Commands in, events out. Presentation observes events; it never reaches in.
 */
