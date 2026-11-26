// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"

struct FSimContent;

/**
 * Loads SimData JSON into FSimContent.
 *
 * Expected files (each is optional; a missing file just contributes nothing):
 *   weapons.json   { "weapons":   [ ... ] }
 *   armor.json     { "armor":     [ ... ] }
 *   classes.json   { "classes":   [ ... ] }
 *   races.json     { "races":     [ ... ] }
 *   cards.json     { "cards":     [ ... ] }
 *   units.json     { "units":     [ ... ] }
 *   scenarios.json { "scenarios": [ ... ] }
 *
 * Field names are camelCase. Every problem is reported with its file and entry
 * id; loading continues past bad entries so one run shows every error.
 */
struct ADVENTURINGSIM_API FSimContentLoader
{
	/** Loads every known file from a directory, then validates cross-references. */
	static bool LoadFromDirectory(const FString& Directory, FSimContent& OutContent, TArray<FString>& OutErrors);

	/**
	 * Loads one JSON document. FileName decides which section it is read as
	 * (e.g. "weapons.json"). Used by LoadFromDirectory and by tests.
	 */
	static bool LoadFromString(const FString& FileName, const FString& JsonText, FSimContent& InOutContent, TArray<FString>& OutErrors);

	/** Checks that units, decks and scenarios only reference content that exists, and that cards make sense. */
	static bool Validate(const FSimContent& Content, TArray<FString>& OutErrors);

	/** The file names LoadFromDirectory looks for, in load order. */
	static const TArray<FString>& KnownFiles();
};
