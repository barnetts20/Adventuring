// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimCardDefs.h"

struct FSimRareFit;
struct FSimSharedRare;
struct FSimAuthoredTier;

/**
 * The shared Rare pool (rares.json, Sam 2026-12-03): Rares that any card they make sense on can roll, next to the card's
 * own two. A card's Rare options are its own Rares plus every shared Rare that fits it (aim: 6 to 12 in all). The loader
 * adds them to FSimAuthoredRarity::Rares, so the generator, packs, the deck manager and Birthright roll them like the
 * card's own. These are the questions a "fits" entry asks of a card.
 */
namespace SimRarePool
{
	/**
	 * How the card attacks: "spell" (tagged Spell), "melee" (a Swing or Sweep, melee range or tagged Melee), "ranged" (a
	 * Shot or Throw, a ranged or thrown weapon required, or tagged Ranged), "weapon" (a weapon attack that takes either
	 * loadout), else "none".
	 */
	ADVENTURINGSIM_API FName CardMode(const FSimCardDef& Card);
	/**
	 * What the card does, any of: damage (to enemies, not a cost paid in your own blood), heal, guard, buff (helpful
	 * statuses), control (hindering statuses, shoves, stripping), move, zone (terrain, zones, walls, summons), draw.
	 */
	ADVENTURINGSIM_API TArray<FName> CardRoles(const FSimCardDef& Card);
	/** A blast, cone, sweep, nova, storm, lob, chain or volley, or effects on everyone near: an area card. */
	ADVENTURINGSIM_API bool CardIsArea(const FSimCardDef& Card);
	/** Statuses the unit wants on itself (buffs); the rest hinder. */
	ADVENTURINGSIM_API bool IsHelpfulStatus(ESimStatus Status);

	/** True when one "fits" entry matches the card. */
	ADVENTURINGSIM_API bool FitMatches(const FSimRareFit& Fit, const FSimCardDef& Card);
	/**
	 * True when the shared Rare joins this card's Rare options: one of its fits matches, its name isn't one of the
	 * card's own Rares, and the card (or one of its own Rares) doesn't already apply its status, carry its attack rider
	 * or echo.
	 */
	ADVENTURINGSIM_API bool SharedRareFits(const FSimSharedRare& Rare, const FSimCardDef& Card, const TArray<FSimAuthoredTier>& OwnRares);
}
