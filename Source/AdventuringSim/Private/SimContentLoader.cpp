// Adventuring - headless rules core.

#include "SimContentLoader.h"

#include "SimGeo.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "SimContent.h"
#include "SimFormulas.h"
#include "SimGrid.h"
#include "SimRarePool.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonWriter.h"

namespace
{
	using FSimJsonArray = TArray<TSharedPtr<FJsonValue>>;

	/** Error sink that prefixes every message with the file and entry being read. */
	struct FSimJsonReader
	{
		FString File;
		FString Entry;
		TArray<FString>& Errors;
		int32 StartCount;

		FSimJsonReader(const FString& InFile, TArray<FString>& InErrors)
			: File(InFile), Errors(InErrors), StartCount(InErrors.Num())
		{
		}

		void Error(const FString& Message)
		{
			Errors.Add(Entry.IsEmpty()
				? FString::Printf(TEXT("%s: %s"), *File, *Message)
				: FString::Printf(TEXT("%s [%s]: %s"), *File, *Entry, *Message));
		}

		bool HasNewErrors() const { return Errors.Num() > StartCount; }

		// ---- Field readers. Required fields report an error when missing. ----

		bool String(const FJsonObject& Obj, const TCHAR* Field, FString& Out, bool bRequired)
		{
			if (Obj.TryGetStringField(Field, Out))
			{
				return true;
			}
			if (bRequired)
			{
				Error(FString::Printf(TEXT("missing string field '%s'"), Field));
			}
			return false;
		}

		bool Name(const FJsonObject& Obj, const TCHAR* Field, FName& Out, bool bRequired)
		{
			FString Text;
			if (String(Obj, Field, Text, bRequired))
			{
				Out = FName(*Text);
				if (Out.IsNone() && !Text.IsEmpty())
				{
					// FName is case-insensitive, so "none" / "None" become NAME_None and read as unset.
					Error(FString::Printf(TEXT("field '%s' can't be '%s': 'none' is reserved, pick another id"), Field, *Text));
					return false;
				}
				return true;
			}
			return false;
		}

		bool Int(const FJsonObject& Obj, const TCHAR* Field, int32& Out, bool bRequired)
		{
			double Value = 0.0;
			if (Obj.TryGetNumberField(Field, Value))
			{
				if (FMath::Frac(Value) != 0.0)
				{
					Error(FString::Printf(TEXT("field '%s' must be a whole number"), Field));
					return false;
				}
				Out = static_cast<int32>(Value);
				return true;
			}
			if (bRequired)
			{
				Error(FString::Printf(TEXT("missing number field '%s'"), Field));
			}
			return false;
		}

		bool OptionalInt(const FJsonObject& Obj, const TCHAR* Field, TOptional<int32>& Out)
		{
			int32 Value = 0;
			if (Obj.HasField(Field) && Int(Obj, Field, Value, true))
			{
				Out = Value;
				return true;
			}
			return false;
		}

		bool Bool(const FJsonObject& Obj, const TCHAR* Field, bool& Out)
		{
			return Obj.TryGetBoolField(Field, Out);
		}

		bool Number(const FJsonObject& Obj, const TCHAR* Field, double& Out, bool bRequired)
		{
			if (Obj.TryGetNumberField(Field, Out))
			{
				return true;
			}
			if (bRequired)
			{
				Error(FString::Printf(TEXT("missing number field '%s'"), Field));
			}
			return false;
		}

		/**
		 * A rolled range: "4-9", "4.5-9", a bare number for a flat amount, or the old dice text ("2d6", read as
		 * 2-12; OutStep then gets one die, 1-6, if asked for).
		 */
		bool Range(const FJsonObject& Obj, const TCHAR* Field, FSimRange& Out, bool bRequired, FSimRange* OutStep = nullptr)
		{
			double Flat = 0.0;
			if (Obj.TryGetNumberField(Field, Flat))
			{
				Out = FSimRange::Flat(Flat);
				return true;
			}

			FString Text;
			if (!String(Obj, Field, Text, bRequired))
			{
				return false;
			}
			FSimRange Step;
			if (!FSimRange::Parse(Text, Out, &Step))
			{
				Error(FString::Printf(TEXT("field '%s' is not a range (\"4-9\"): '%s'"), Field, *Text));
				return false;
			}
			if (OutStep && !Step.IsZero())
			{
				*OutStep = Step;
			}
			return true;
		}

		template <typename EnumType>
		bool Enum(const FJsonObject& Obj, const TCHAR* Field, EnumType& Out, bool bRequired)
		{
			FString Text;
			if (!String(Obj, Field, Text, bRequired))
			{
				return false;
			}
			if (!SimEnums::Parse(Text, Out))
			{
				Error(FString::Printf(TEXT("field '%s' has unknown value '%s'"), Field, *Text));
				return false;
			}
			return true;
		}

		template <typename EnumType>
		bool OptionalEnum(const FJsonObject& Obj, const TCHAR* Field, TOptional<EnumType>& Out)
		{
			EnumType Value{};
			if (Obj.HasField(Field) && Enum(Obj, Field, Value, true))
			{
				Out = Value;
				return true;
			}
			return false;
		}

		/** A pair of numbers, [x, y]. False with an error if the field is there but isn't one; false quietly if it's missing. */
		bool Pair(const FJsonObject& Obj, const TCHAR* Field, double& OutX, double& OutY)
		{
			if (!Obj.HasField(Field))
			{
				return false;
			}
			const FSimJsonArray* Values = nullptr;
			if (!Obj.TryGetArrayField(Field, Values) || !Values || Values->Num() != 2
				|| !(*Values)[0]->TryGetNumber(OutX) || !(*Values)[1]->TryGetNumber(OutY))
			{
				Error(FString::Printf(TEXT("field '%s' must be [x, y] numbers"), Field));
				return false;
			}
			return true;
		}

		/** A placement's spot: "pos": [x, y] in metres, or "at": [column, row] of the character map. */
		bool Spot(const FJsonObject& Obj, FSimPos& Out)
		{
			double X = 0.0;
			double Y = 0.0;
			const int32 ErrorsBefore = Errors.Num();
			if (Pair(Obj, TEXT("pos"), X, Y))
			{
				Out = FSimPos(X, Y);
				return true;
			}
			if (Pair(Obj, TEXT("at"), X, Y))
			{
				if (X != FMath::RoundToDouble(X) || Y != FMath::RoundToDouble(Y))
				{
					Error(TEXT("field 'at' is a column and row of the map: whole numbers (use 'pos' for metres)"));
					return false;
				}
				Out = FSimGrid::MapPoint(FMath::RoundToInt(X), FMath::RoundToInt(Y));
				return true;
			}
			if (Errors.Num() == ErrorsBefore)
			{
				Error(TEXT("placement needs 'pos': [x, y] in metres or 'at': [column, row]"));
			}
			return false;
		}

		bool StringArray(const FJsonObject& Obj, const TCHAR* Field, TArray<FString>& Out)
		{
			Out.Reset();
			const FSimJsonArray* Values = nullptr;
			if (!Obj.TryGetArrayField(Field, Values) || !Values)
			{
				return false;
			}
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				FString Text;
				if (!Value.IsValid() || !Value->TryGetString(Text))
				{
					Error(FString::Printf(TEXT("field '%s' must be an array of strings"), Field));
					return false;
				}
				Out.Add(Text);
			}
			return true;
		}
	};

	void ReadReactionList(FSimJsonReader& R, const FJsonObject& Obj, TArray<ESimReaction>& Out)
	{
		TArray<FString> Names;
		R.StringArray(Obj, TEXT("reactions"), Names);
		for (const FString& Name : Names)
		{
			ESimReaction Reaction = ESimReaction::None;
			if (SimEnums::Parse(Name, Reaction) && Reaction != ESimReaction::None)
			{
				Out.AddUnique(Reaction);
			}
			else
			{
				R.Error(FString::Printf(TEXT("unknown reaction '%s'"), *Name));
			}
		}
	}

	/** Calls Fn(Reader, EntryObject) for every object in Root[Section]. */
	template <typename FnType>
	void ForEachEntry(FSimJsonReader& Reader, const FJsonObject& Root, const TCHAR* Section, FnType&& Fn)
	{
		const FSimJsonArray* Entries = nullptr;
		if (!Root.TryGetArrayField(Section, Entries) || !Entries)
		{
			Reader.Error(FString::Printf(TEXT("expected a top-level array named '%s'"), Section));
			return;
		}

		for (int32 Index = 0; Index < Entries->Num(); ++Index)
		{
			const TSharedPtr<FJsonValue>& Value = (*Entries)[Index];
			const TSharedPtr<FJsonObject>* Obj = nullptr;
			Reader.Entry = FString::Printf(TEXT("#%d"), Index);
			if (!Value.IsValid() || !Value->TryGetObject(Obj) || !Obj || !Obj->IsValid())
			{
				Reader.Error(TEXT("entry is not an object"));
				continue;
			}

			FString Id;
			if ((*Obj)->TryGetStringField(TEXT("id"), Id))
			{
				Reader.Entry = Id;
			}
			Fn(Reader, **Obj);
		}
		Reader.Entry.Reset();
	}

	template <typename DefType>
	void AddDef(FSimJsonReader& Reader, TMap<FName, DefType>& Map, DefType&& Def)
	{
		if (Def.Id.IsNone())
		{
			Reader.Error(TEXT("missing 'id'"));
			return;
		}
		if (Map.Contains(Def.Id))
		{
			Reader.Error(TEXT("duplicate id"));
			return;
		}
		const FName Id = Def.Id;
		Map.Add(Id, MoveTemp(Def));
	}

	void ReadWeapons(FSimJsonReader& Reader, const FJsonObject& Root, FSimContent& Content)
	{
		ForEachEntry(Reader, Root, TEXT("weapons"), [&Content](FSimJsonReader& R, const FJsonObject& Obj)
		{
			const int32 Before = R.Errors.Num();
			FSimWeaponDef Def;
			R.Name(Obj, TEXT("id"), Def.Id, true);
			R.String(Obj, TEXT("name"), Def.Name, false);
			R.Range(Obj, TEXT("damage"), Def.Damage, true);
			R.Range(Obj, TEXT("twoHandedDamage"), Def.TwoHandedDamage, false);
			R.Number(Obj, TEXT("range"), Def.Range, false);
			R.Number(Obj, TEXT("throwRange"), Def.ThrowRange, false);
			R.Int(Obj, TEXT("piercing"), Def.Piercing, false);
			R.Int(Obj, TEXT("armorBonus"), Def.ArmorBonus, false);
			R.Number(Obj, TEXT("arc"), Def.SwingArc, false);

			TArray<FString> TagNames;
			R.StringArray(Obj, TEXT("tags"), TagNames);
			for (const FString& TagName : TagNames)
			{
				ESimWeaponTags Tag = ESimWeaponTags::None;
				if (SimEnums::ParseWeaponTag(TagName, Tag))
				{
					Def.Tags |= Tag;
				}
				else
				{
					R.Error(FString::Printf(TEXT("unknown weapon tag '%s'"), *TagName));
				}
			}

			// Reach weapons default to 3 m unless a range is given.
			if (Def.HasTag(ESimWeaponTags::Reach) && !Obj.HasField(TEXT("range")))
			{
				Def.Range = SimGeo::ReachWeaponReach;
			}
			if (Def.IsRanged() && !Obj.HasField(TEXT("range")))
			{
				R.Error(TEXT("ranged weapons need a 'range'"));
			}
			if (Def.HasTag(ESimWeaponTags::Versatile) && Def.TwoHandedDamage.IsZero())
			{
				R.Error(TEXT("Versatile weapons need 'twoHandedDamage'"));
			}

			if (R.Errors.Num() == Before)
			{
				AddDef(R, Content.Weapons, MoveTemp(Def));
			}
		});
	}

	void ReadArmor(FSimJsonReader& Reader, const FJsonObject& Root, FSimContent& Content)
	{
		ForEachEntry(Reader, Root, TEXT("armor"), [&Content](FSimJsonReader& R, const FJsonObject& Obj)
		{
			const int32 Before = R.Errors.Num();
			FSimArmorDef Def;
			R.Name(Obj, TEXT("id"), Def.Id, true);
			R.String(Obj, TEXT("name"), Def.Name, false);
			R.Enum(Obj, TEXT("category"), Def.Category, true);
			R.Int(Obj, TEXT("armor"), Def.Armor, true);
			R.Int(Obj, TEXT("evasionAdjust"), Def.EvasionAdjust, true);
			R.Int(Obj, TEXT("initiativePenalty"), Def.InitiativePenalty, false);
			R.Number(Obj, TEXT("movePenalty"), Def.MovePenalty, false);
			if (R.Errors.Num() == Before)
			{
				AddDef(R, Content.Armors, MoveTemp(Def));
			}
		});
	}

	void ReadClasses(FSimJsonReader& Reader, const FJsonObject& Root, FSimContent& Content)
	{
		ForEachEntry(Reader, Root, TEXT("classes"), [&Content](FSimJsonReader& R, const FJsonObject& Obj)
		{
			const int32 Before = R.Errors.Num();
			FSimClassDef Def;
			R.Name(Obj, TEXT("id"), Def.Id, true);
			R.String(Obj, TEXT("name"), Def.Name, false);
			R.Enum(Obj, TEXT("governingAttribute"), Def.GoverningAttribute, true);
			R.Int(Obj, TEXT("baseHP"), Def.BaseHP, true);
			R.Int(Obj, TEXT("hpGrowth"), Def.HPGrowth, true);
			R.Name(Obj, TEXT("resource"), Def.Resource, false);
			R.Int(Obj, TEXT("resourceMax"), Def.ResourceMax, false);
			R.Bool(Obj, TEXT("resourceMaxAddsModifier"), Def.bResourceMaxAddsModifier);
			R.Int(Obj, TEXT("resourceMaxModifierScale"), Def.ResourceMaxModifierScale, false);
			R.Int(Obj, TEXT("resourceStart"), Def.ResourceStart, false);
			R.Int(Obj, TEXT("resourcePerTurn"), Def.ResourcePerTurn, false);
			R.Int(Obj, TEXT("resourceOnMeleeHit"), Def.ResourceOnMeleeHit, false);
			R.Int(Obj, TEXT("resourceOnDamaged"), Def.ResourceOnDamaged, false);
			R.Int(Obj, TEXT("resourceOnAllyDamaged"), Def.ResourceOnAllyDamaged, false);
			R.Int(Obj, TEXT("resourceOnSupport"), Def.ResourceOnSupport, false);
			ReadReactionList(R, Obj, Def.Reactions);
			TArray<FString> BasicActionNames;
			R.StringArray(Obj, TEXT("basicActions"), BasicActionNames);
			for (const FString& ActionName : BasicActionNames)
			{
				Def.BasicActions.AddUnique(FName(*ActionName));
			}
			TArray<FString> BaseDeckNames;
			R.StringArray(Obj, TEXT("baseDeck"), BaseDeckNames);
			for (const FString& CardName : BaseDeckNames)
			{
				Def.BaseDeck.Add(FName(*CardName));
			}
			if (R.Errors.Num() == Before)
			{
				AddDef(R, Content.Classes, MoveTemp(Def));
			}
		});
	}

	void ReadRaces(FSimJsonReader& Reader, const FJsonObject& Root, FSimContent& Content)
	{
		ForEachEntry(Reader, Root, TEXT("races"), [&Content](FSimJsonReader& R, const FJsonObject& Obj)
		{
			const int32 Before = R.Errors.Num();
			FSimRaceDef Def;
			R.Name(Obj, TEXT("id"), Def.Id, true);
			R.String(Obj, TEXT("name"), Def.Name, false);
			R.Enum(Obj, TEXT("size"), Def.Size, true);
			R.Number(Obj, TEXT("speed"), Def.Speed, true);
			R.Bool(Obj, TEXT("flexibleBonus"), Def.bFlexibleBonus);
			if (!Def.bFlexibleBonus)
			{
				R.Enum(Obj, TEXT("plusTwo"), Def.PlusTwo, true);
				R.Enum(Obj, TEXT("plusOne"), Def.PlusOne, true);
				if (Def.PlusTwo == Def.PlusOne)
				{
					R.Error(TEXT("plusTwo and plusOne must differ"));
				}
			}
			R.Name(Obj, TEXT("trait"), Def.Trait, false);
			if (R.Errors.Num() == Before)
			{
				AddDef(R, Content.Races, MoveTemp(Def));
			}
		});
	}

	void ReadUnits(FSimJsonReader& Reader, const FJsonObject& Root, FSimContent& Content)
	{
		ForEachEntry(Reader, Root, TEXT("units"), [&Content](FSimJsonReader& R, const FJsonObject& Obj)
		{
			const int32 Before = R.Errors.Num();
			FSimUnitTemplate Def;
			R.Name(Obj, TEXT("id"), Def.Id, true);
			R.String(Obj, TEXT("name"), Def.Name, false);
			R.Name(Obj, TEXT("class"), Def.Class, false);
			R.Name(Obj, TEXT("race"), Def.Race, false);
			R.OptionalEnum(Obj, TEXT("racePlusTwo"), Def.RacePlusTwo);
			R.OptionalEnum(Obj, TEXT("racePlusOne"), Def.RacePlusOne);
			R.Int(Obj, TEXT("level"), Def.Level, false);

			if (Def.IsHero())
			{
				if (Def.Race.IsNone())
				{
					R.Error(TEXT("heroes need a 'race'"));
				}
			}
			else
			{
				R.Enum(Obj, TEXT("tier"), Def.Tier, true);
				R.Enum(Obj, TEXT("governingAttribute"), Def.GoverningAttribute, true);
				R.Enum(Obj, TEXT("size"), Def.Size, false);
			}

			const TSharedPtr<FJsonObject>* AttributesObj = nullptr;
			if (Obj.TryGetObjectField(TEXT("attributes"), AttributesObj) && AttributesObj && AttributesObj->IsValid())
			{
				for (int32 Index = 0; Index < FSimAttributes::Num; ++Index)
				{
					const ESimAttribute Attribute = static_cast<ESimAttribute>(Index);
					const FString Key = FString(SimEnums::ToString(Attribute)).ToLower();
					int32 Score = 10;
					if (R.Int(**AttributesObj, *Key, Score, true))
					{
						Def.Attributes.Set(Attribute, Score);
					}
				}
			}
			else
			{
				R.Error(TEXT("missing 'attributes' object"));
			}

			R.Name(Obj, TEXT("mainHand"), Def.MainHand, true);
			R.Name(Obj, TEXT("offHand"), Def.OffHand, false);
			R.Name(Obj, TEXT("ranged"), Def.Ranged, false);
			R.Bool(Obj, TEXT("preferRanged"), Def.bPreferRanged);
			R.Name(Obj, TEXT("armor"), Def.Armor, false);

			R.OptionalInt(Obj, TEXT("maxHP"), Def.MaxHPOverride);
			R.OptionalInt(Obj, TEXT("armorValue"), Def.ArmorOverride);
			R.OptionalInt(Obj, TEXT("evasion"), Def.EvasionOverride);
			R.OptionalInt(Obj, TEXT("accuracy"), Def.AccuracyOverride);
			double SpeedOverride = 0.0;
			if (R.Number(Obj, TEXT("speed"), SpeedOverride, false))
			{
				Def.SpeedOverride = SpeedOverride;
			}

			TArray<FString> TagNames;
			R.StringArray(Obj, TEXT("tags"), TagNames);
			for (const FString& TagName : TagNames)
			{
				Def.Tags.Add(FName(*TagName));
			}

			TArray<FString> CardNames;
			R.StringArray(Obj, TEXT("deck"), CardNames);
			for (const FString& CardName : CardNames)
			{
				Def.Deck.Add(FName(*CardName));
			}
			TArray<FString> SwapNames;
			R.StringArray(Obj, TEXT("deckSwaps"), SwapNames);
			for (const FString& CardName : SwapNames)
			{
				Def.DeckSwaps.Add(FName(*CardName));
			}
			const TSharedPtr<FJsonObject>* TiersObj = nullptr;
			if (Obj.TryGetObjectField(TEXT("deckTiers"), TiersObj) && TiersObj && TiersObj->IsValid())
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& Entry : (*TiersObj)->Values)
				{
					FString TierName;
					const int32 Tier = Entry.Value.IsValid() && Entry.Value->TryGetString(TierName) ? SimFormulas::RarityTier(FName(*TierName)) : -1;
					if (Tier < 0)
					{
						R.Error(FString::Printf(TEXT("deckTiers '%s' needs Common, Uncommon, Rare or Legendary"), *Entry.Key));
						continue;
					}
					Def.DeckTiers.Add(FName(*Entry.Key), Tier);
				}
			}

			R.Name(Obj, TEXT("resource"), Def.Resource, false);
			R.Int(Obj, TEXT("resourceMax"), Def.ResourceMax, false);
			R.Int(Obj, TEXT("resourceStart"), Def.ResourceStart, false);
			R.Int(Obj, TEXT("resourcePerTurn"), Def.ResourcePerTurn, false);
			R.Int(Obj, TEXT("resourceOnMeleeHit"), Def.ResourceOnMeleeHit, false);
			R.Int(Obj, TEXT("resourceOnDamaged"), Def.ResourceOnDamaged, false);
			ReadReactionList(R, Obj, Def.Reactions);
			R.Enum(Obj, TEXT("path"), Def.Path, false);

			if (R.Errors.Num() == Before)
			{
				AddDef(R, Content.Units, MoveTemp(Def));
			}
		});
	}

	void ReadScenarios(FSimJsonReader& Reader, const FJsonObject& Root, FSimContent& Content)
	{
		ForEachEntry(Reader, Root, TEXT("scenarios"), [&Content](FSimJsonReader& R, const FJsonObject& Obj)
		{
			const int32 Before = R.Errors.Num();
			FSimScenarioDef Def;
			R.Name(Obj, TEXT("id"), Def.Id, true);
			R.String(Obj, TEXT("name"), Def.Name, false);
			R.Int(Obj, TEXT("drawInterval"), Def.DrawInterval, false);
			R.Enum(Obj, TEXT("encounter"), Def.Encounter, false);
			if (Def.DrawInterval < 1)
			{
				R.Error(TEXT("drawInterval must be at least 1"));
			}
			if (!R.StringArray(Obj, TEXT("map"), Def.MapRows))
			{
				R.Error(TEXT("missing 'map' (array of row strings)"));
			}

			const FSimJsonArray* Placements = nullptr;
			if (Obj.TryGetArrayField(TEXT("placements"), Placements) && Placements)
			{
				for (const TSharedPtr<FJsonValue>& Value : *Placements)
				{
					const TSharedPtr<FJsonObject>* PlacementObj = nullptr;
					if (!Value.IsValid() || !Value->TryGetObject(PlacementObj) || !PlacementObj || !PlacementObj->IsValid())
					{
						R.Error(TEXT("placement is not an object"));
						continue;
					}
					FSimPlacementDef Placement;
					R.Name(**PlacementObj, TEXT("unit"), Placement.Template, true);
					R.Enum(**PlacementObj, TEXT("team"), Placement.Team, true);
					R.Spot(**PlacementObj, Placement.Position);
					R.OptionalInt(**PlacementObj, TEXT("level"), Placement.Level);
					Def.Placements.Add(Placement);
				}
			}
			else
			{
				R.Error(TEXT("missing 'placements' array"));
			}

			if (R.Errors.Num() == Before)
			{
				AddDef(R, Content.Scenarios, MoveTemp(Def));
			}
		});
	}
	/** bEdit: fields on top of an existing effect (a rarity patch's "editEffects"): no type needed, no defaults. */
	bool ReadCardEffect(FSimJsonReader& R, const FJsonObject& Obj, FSimCardEffect& Effect, bool bEdit = false)
	{
		const int32 Before = R.Errors.Num();
		const ESimEffectType OldType = Effect.Type;
		R.Enum(Obj, TEXT("type"), Effect.Type, !bEdit);
		R.Enum(Obj, TEXT("who"), Effect.Who, false);
		R.Number(Obj, TEXT("radius"), Effect.Radius, false);

		// Defaults that differ by type (an edit that changes the type gets the new type's defaults too).
		const bool bTypeDefaults = !bEdit || Effect.Type != OldType;
		if (bTypeDefaults && Effect.Type != ESimEffectType::Attack)
		{
			Effect.Weapon = 0.0;
		}
		if (bTypeDefaults && (Effect.Type == ESimEffectType::Heal || Effect.Type == ESimEffectType::Guard || Effect.Type == ESimEffectType::Damage))
		{
			Effect.bAddModifier = false;
		}

		// "weaponDice" and "dice" are the old names (before ranges replaced dice, Sam 2026-11-30).
		if (!R.Number(Obj, TEXT("weapon"), Effect.Weapon, false))
		{
			R.Number(Obj, TEXT("weaponDice"), Effect.Weapon, false);
		}
		if (!R.Range(Obj, TEXT("value"), Effect.Value, false))
		{
			// Old dice text: one die is the step ("2d6" steps 1-6).
			R.Range(Obj, TEXT("dice"), Effect.Value, false, &Effect.Step);
		}
		R.Range(Obj, TEXT("step"), Effect.Step, false);
		R.Int(Obj, TEXT("accuracy"), Effect.Accuracy, false);
		R.Int(Obj, TEXT("piercing"), Effect.Piercing, false);
		R.Bool(Obj, TEXT("addModifier"), Effect.bAddModifier);
		R.Bool(Obj, TEXT("halfDamage"), Effect.bHalfDamage);
		if (!R.Bool(Obj, TEXT("valueAddModifier"), Effect.bValueAddModifier))
		{
			R.Bool(Obj, TEXT("diceAddModifier"), Effect.bValueAddModifier);
		}
		R.Bool(Obj, TEXT("omen"), Effect.bUseOmen);
		if (!R.Int(Obj, TEXT("valuePerSteal"), Effect.ValuePerSteal, false))
		{
			R.Int(Obj, TEXT("dicePerSteal"), Effect.ValuePerSteal, false);
		}
		R.Enum(Obj, TEXT("status"), Effect.Status, false);
		R.Int(Obj, TEXT("duration"), Effect.Duration, false);
		R.Int(Obj, TEXT("magnitude"), Effect.Magnitude, false);
		R.Number(Obj, TEXT("distance"), Effect.Distance, false);
		R.Bool(Obj, TEXT("jump"), Effect.bJump);
		R.Bool(Obj, TEXT("noProvoke"), Effect.bNoProvoke);
		R.Enum(Obj, TEXT("terrain"), Effect.Terrain, false);
		R.Int(Obj, TEXT("amount"), Effect.Amount, false);
		R.Bool(Obj, TEXT("perAllyNear"), Effect.bPerAllyNear);
		R.Int(Obj, TEXT("maxAmount"), Effect.MaxAmount, false);
		R.Enum(Obj, TEXT("modifier"), Effect.ModifierAttribute, false);
		// Deck rework (2026-12-02).
		R.Bool(Obj, TEXT("ignoreGuard"), Effect.bIgnoreGuard);
		R.Bool(Obj, TEXT("retarget"), Effect.bRetarget);
		R.Bool(Obj, TEXT("split"), Effect.bSplit);
		R.Bool(Obj, TEXT("revisit"), Effect.bRevisit);
		FString From;
		if (R.String(Obj, TEXT("from"), From, false))
		{
			if (From == TEXT("Impact")) { Effect.bFromImpact = true; }
			else if (From != TEXT("Self")) { R.Error(TEXT("'from' must be \"Self\" or \"Impact\"")); }
		}
		R.Enum(Obj, TEXT("slamStatus"), Effect.SlamStatus, false);
		R.Int(Obj, TEXT("slamDuration"), Effect.SlamDuration, false);
		R.Range(Obj, TEXT("slamDamage"), Effect.SlamDamage, false);
		R.Bool(Obj, TEXT("sourcePick"), Effect.bSourcePick);
		R.Bool(Obj, TEXT("atSelf"), Effect.bAtSelf);
		R.Int(Obj, TEXT("stackPercent"), Effect.StackPercent, false);
		R.Number(Obj, TEXT("critBeyond"), Effect.CritBeyond, false);
		R.Bool(Obj, TEXT("alwaysCrit"), Effect.bAlwaysCrit);
		R.Int(Obj, TEXT("valuePerStatus"), Effect.ValuePerStatus, false);
		R.Bool(Obj, TEXT("spreads"), Effect.bSpreads);
		R.Bool(Obj, TEXT("weakens"), Effect.bWeakens);
		// Phase A mechanics (2026-12-03).
		R.Int(Obj, TEXT("ricochet"), Effect.Ricochet, false);
		R.Int(Obj, TEXT("fork"), Effect.Fork, false);
		R.Number(Obj, TEXT("bounceRange"), Effect.BounceRange, false);
		R.Int(Obj, TEXT("bouncePercent"), Effect.BouncePercent, false);
		R.Bool(Obj, TEXT("returns"), Effect.bReturns);
		R.Int(Obj, TEXT("returnPercent"), Effect.ReturnPercent, false);
		R.Bool(Obj, TEXT("detonates"), Effect.bDetonates);
		R.Bool(Obj, TEXT("overkill"), Effect.bOverkill);
		R.Int(Obj, TEXT("momentum"), Effect.MomentumGain, false);
		R.Bool(Obj, TEXT("finisher"), Effect.bMomentumFinisher);
		R.Name(Obj, TEXT("summon"), Effect.SummonKind, false);
		const TSharedPtr<FJsonObject>* ZoneObj = nullptr;
		if (Obj.TryGetObjectField(TEXT("zone"), ZoneObj) && ZoneObj && ZoneObj->IsValid())
		{
			const FJsonObject& Z = **ZoneObj;
			FSimZoneSpec& Zone = Effect.Zone;
			R.Number(Z, TEXT("radius"), Zone.Radius, !bEdit);
			R.Int(Z, TEXT("rounds"), Zone.Rounds, !bEdit);
			R.Range(Z, TEXT("damage"), Zone.Damage, false);
			R.Bool(Z, TEXT("direct"), Zone.bDirect);
			R.Range(Z, TEXT("heal"), Zone.Heal, false);
			R.Int(Z, TEXT("guard"), Zone.Guard, false);
			R.Enum(Z, TEXT("status"), Zone.Status, false);
			R.Int(Z, TEXT("statusDuration"), Zone.StatusDuration, false);
			R.Int(Z, TEXT("magnitude"), Zone.Magnitude, false);
			R.Bool(Z, TEXT("strikeNearest"), Zone.bStrikeNearest);
			R.Enum(Z, TEXT("terrain"), Zone.Terrain, false);
			FString Affects;
			if (R.String(Z, TEXT("affects"), Affects, false))
			{
				if (Affects == TEXT("Enemies")) { Zone.Affects = ESimZoneAffects::Enemies; }
				else if (Affects == TEXT("Allies")) { Zone.Affects = ESimZoneAffects::Allies; }
				else if (Affects == TEXT("All")) { Zone.Affects = ESimZoneAffects::All; }
				else { R.Error(TEXT("zone 'affects' must be \"Enemies\", \"Allies\" or \"All\"")); }
			}
			if (!bEdit && (Zone.Radius <= 0.0 || Zone.Rounds <= 0))
			{
				R.Error(TEXT("a zone needs a radius and rounds above 0"));
			}
		}
		if (!bEdit && (Effect.Type == ESimEffectType::CreateZone) && !Effect.Zone.IsSet())
		{
			R.Error(TEXT("CreateZone needs a 'zone'"));
		}
		if (!bEdit && Effect.Type == ESimEffectType::Summon && Effect.SummonKind.IsNone())
		{
			R.Error(TEXT("Summon needs a 'summon' kind (totem, turret, spectral_ally ...)"));
		}

		const TSharedPtr<FJsonObject>* ConditionObj = nullptr;
		if (Obj.TryGetObjectField(TEXT("if"), ConditionObj) && ConditionObj && ConditionObj->IsValid())
		{
			R.Enum(**ConditionObj, TEXT("type"), Effect.Condition.Type, true);
			R.Int(**ConditionObj, TEXT("value"), Effect.Condition.Value, false);
			R.Enum(**ConditionObj, TEXT("status"), Effect.Condition.Status, false);
		}
		return R.Errors.Num() == Before;
	}

	/**
	 * A card's fields from Obj. bPatch (a Rare or Legendary option's "patch"): nothing is required, fields present
	 * replace the card's, "delivery" merges field by field, "effects" replaces the list and "addEffects" appends to it.
	 */
	void ReadCardFields(FSimJsonReader& R, const FJsonObject& Obj, FSimCardDef& Def, bool bPatch)
	{
		const bool bRequired = !bPatch;
		if (!bPatch)
		{
			R.Name(Obj, TEXT("id"), Def.Id, true);
		}
		R.String(Obj, TEXT("name"), Def.Name, false);
		R.String(Obj, TEXT("text"), Def.Text, false);
		R.String(Obj, TEXT("flavor"), Def.Flavor, false);
		R.Name(Obj, TEXT("pool"), Def.Pool, bRequired);
		R.Name(Obj, TEXT("rarity"), Def.Rarity, false);
		R.Name(Obj, TEXT("variantOf"), Def.VariantOf, false);
		R.Int(Obj, TEXT("number"), Def.Number, false);
		R.Enum(Obj, TEXT("slot"), Def.Slot, bRequired);
		R.Name(Obj, TEXT("resource"), Def.Resource, false);
		R.Int(Obj, TEXT("cost"), Def.Cost, false);
		R.Enum(Obj, TEXT("target"), Def.Target, bRequired);
		R.Enum(Obj, TEXT("reaction"), Def.Reaction, false);
		R.Enum(Obj, TEXT("picks"), Def.PickKind, false);
		R.Int(Obj, TEXT("shots"), Def.Shots, false);
		R.Int(Obj, TEXT("echo"), Def.EchoPercent, false);

		// "range": "weapon" | "melee" | metres.
		if (Obj.HasField(TEXT("range")))
		{
			double Metres = 0.0;
			FString RangeText;
			if (Obj.TryGetNumberField(TEXT("range"), Metres))
			{
				Def.RangeKind = ESimCardRange::Fixed;
				Def.Range = Metres;
			}
			else if (Obj.TryGetStringField(TEXT("range"), RangeText) && SimEnums::Parse(RangeText, Def.RangeKind) && Def.RangeKind != ESimCardRange::Fixed)
			{
			}
			else
			{
				R.Error(TEXT("'range' must be \"weapon\", \"melee\" or a number of metres"));
			}
		}

		// "delivery": { "kind": "Bolt" | "Lob" | "Spray" | "Drop" | "Swing" | "Shot" | "Throw" | "Seek" | "Nova" | "Sweep", "spread", "pellets", "cone", "burst", "pierce", "falloff",
		// "shrapnel", "shrapnelRange", "strikes", "area", "arc", "selective", "ramp", "pierceLoss", "ignoreCover", "throughWalls" } (how the card reaches its targets).
		const TSharedPtr<FJsonObject>* DeliveryObj = nullptr;
		if (Obj.TryGetObjectField(TEXT("delivery"), DeliveryObj) && DeliveryObj && DeliveryObj->IsValid())
		{
			const FJsonObject& D = **DeliveryObj;
			R.Enum(D, TEXT("kind"), Def.Delivery.Kind, bRequired);
			R.Number(D, TEXT("spread"), Def.Delivery.Spread, false);
			R.Int(D, TEXT("pellets"), Def.Delivery.Pellets, false);
			R.Number(D, TEXT("cone"), Def.Delivery.Cone, false);
			R.Number(D, TEXT("burst"), Def.Delivery.Burst, false);
			R.Int(D, TEXT("pierce"), Def.Delivery.Pierce, false);
			R.Number(D, TEXT("falloff"), Def.Delivery.Falloff, false);
			R.Int(D, TEXT("shrapnel"), Def.Delivery.Shrapnel, false);
			R.Number(D, TEXT("shrapnelRange"), Def.Delivery.ShrapnelRange, false);
			R.Int(D, TEXT("strikes"), Def.Delivery.Strikes, false);
			R.Number(D, TEXT("area"), Def.Delivery.Area, false);
			R.Number(D, TEXT("arc"), Def.Delivery.Arc, false);
			R.Bool(D, TEXT("selective"), Def.Delivery.bSelective);
			R.Bool(D, TEXT("heavySweep"), Def.Delivery.bHeavySweep);
			R.Number(D, TEXT("ramp"), Def.Delivery.Ramp, false);
			R.Number(D, TEXT("pierceLoss"), Def.Delivery.PierceLoss, false);
			R.Bool(D, TEXT("ignoreCover"), Def.Delivery.bIgnoreCover);
			R.Bool(D, TEXT("throughWalls"), Def.Delivery.bThroughWalls);
		}
		else if (Obj.HasField(TEXT("delivery")))
		{
			R.Error(TEXT("'delivery' must be an object"));
		}

		if (Obj.HasField(TEXT("requires")))
		{
			Def.RequiresWeapon = ESimWeaponTags::None;
			TArray<FString> Requires;
			R.StringArray(Obj, TEXT("requires"), Requires);
			for (const FString& TagName : Requires)
			{
				ESimWeaponTags Tag = ESimWeaponTags::None;
				if (SimEnums::ParseWeaponTag(TagName, Tag))
				{
					Def.RequiresWeapon |= Tag;
				}
				else
				{
					R.Error(FString::Printf(TEXT("unknown weapon tag '%s' in 'requires'"), *TagName));
				}
			}
		}

		if (Obj.HasField(TEXT("tags")))
		{
			Def.Tags.Reset();
			TArray<FString> TagNames;
			R.StringArray(Obj, TEXT("tags"), TagNames);
			for (const FString& TagName : TagNames)
			{
				Def.Tags.Add(FName(*TagName));
			}
		}

		auto ReadEffectList = [&R, &Def](const FSimJsonArray& List)
		{
			for (const TSharedPtr<FJsonValue>& Value : List)
			{
				const TSharedPtr<FJsonObject>* EffectObj = nullptr;
				if (!Value.IsValid() || !Value->TryGetObject(EffectObj) || !EffectObj || !EffectObj->IsValid())
				{
					R.Error(TEXT("effect is not an object"));
					continue;
				}
				FSimCardEffect Effect;
				if (ReadCardEffect(R, **EffectObj, Effect))
				{
					Def.Effects.Add(Effect);
				}
			}
		};
		const FSimJsonArray* Effects = nullptr;
		const bool bHasEffects = Obj.TryGetArrayField(TEXT("effects"), Effects) && Effects && Effects->Num() > 0;
		if (bHasEffects)
		{
			Def.Effects.Reset();
			ReadEffectList(*Effects);
		}
		else if (!bPatch && Def.Reaction == ESimReaction::None && Def.Id != FName(SimFormulas::SteadyCardId))
		{
			// (Steady's whole effect is in the rules: it trades the turn's movement for a steady aim.)
			R.Error(TEXT("missing 'effects' (a non-empty array)"));
		}
		// "editEffects": [{ "index": n, ...fields }]: changes to the card's effect n (0 first), the rest left as they are.
		const FSimJsonArray* EditEffects = nullptr;
		if (bPatch && Obj.TryGetArrayField(TEXT("editEffects"), EditEffects) && EditEffects)
		{
			for (const TSharedPtr<FJsonValue>& Value : *EditEffects)
			{
				const TSharedPtr<FJsonObject>* EditObj = nullptr;
				int32 Index = INDEX_NONE;
				if (!Value.IsValid() || !Value->TryGetObject(EditObj) || !EditObj || !EditObj->IsValid()
					|| !R.Int(**EditObj, TEXT("index"), Index, true) || !Def.Effects.IsValidIndex(Index))
				{
					R.Error(TEXT("an 'editEffects' entry needs an 'index' of one of the card's effects"));
					continue;
				}
				ReadCardEffect(R, **EditObj, Def.Effects[Index], true);
			}
		}
		// "everyAttack": { ...fields } (shared Rares, Sam 2026-12-03): set on every Attack and Damage effect the card has, so a
		// rider (fork, ricochet, overkill ...) fits any card without knowing where its attack sits in the list.
		const TSharedPtr<FJsonObject>* EveryAttack = nullptr;
		if (bPatch && Obj.TryGetObjectField(TEXT("everyAttack"), EveryAttack) && EveryAttack && EveryAttack->IsValid())
		{
			for (FSimCardEffect& Effect : Def.Effects)
			{
				if (Effect.Type == ESimEffectType::Attack || Effect.Type == ESimEffectType::Damage)
				{
					ReadCardEffect(R, **EveryAttack, Effect, true);
				}
			}
		}
		const FSimJsonArray* AddEffects = nullptr;
		if (bPatch && Obj.TryGetArrayField(TEXT("addEffects"), AddEffects) && AddEffects)
		{
			ReadEffectList(*AddEffects);
		}
	}

	/** One Rare or Legendary option: its name, text and flavor, and the card patched by its "patch". */
	bool ReadAuthoredTier(FSimJsonReader& R, const FJsonObject& Obj, const FSimCardDef& From, FSimAuthoredTier& Out)
	{
		const int32 Before = R.Errors.Num();
		R.String(Obj, TEXT("name"), Out.Name, true);
		R.String(Obj, TEXT("text"), Out.Text, true);
		R.String(Obj, TEXT("flavor"), Out.Flavor, false);
		R.String(Obj, TEXT("family"), Out.Family, false);
		Out.Card = From;
		const TSharedPtr<FJsonObject>* PatchObj = nullptr;
		if (Obj.TryGetObjectField(TEXT("patch"), PatchObj) && PatchObj && PatchObj->IsValid())
		{
			ReadCardFields(R, **PatchObj, Out.Card, true);
		}
		else
		{
			R.Error(FString::Printf(TEXT("'%s' needs a 'patch' object"), *Out.Name));
		}
		return R.Errors.Num() == Before;
	}

	/** One "fits" entry of a shared Rare. */
	void ReadRareFit(FSimJsonReader& R, const FJsonObject& Obj, FSimRareFit& Fit)
	{
		static const TSet<FString> Modes = { TEXT("melee"), TEXT("ranged"), TEXT("weapon"), TEXT("spell"), TEXT("none") };
		static const TSet<FString> Roles = { TEXT("damage"), TEXT("heal"), TEXT("guard"), TEXT("buff"), TEXT("control"), TEXT("move"), TEXT("zone"), TEXT("draw") };
		TArray<FString> Names;
		auto Words = [&R, &Obj, &Names](const TCHAR* Field, const TSet<FString>& Allowed, TArray<FName>& Out)
		{
			R.StringArray(Obj, Field, Names);
			for (const FString& Name : Names)
			{
				if (!Allowed.Contains(Name))
				{
					R.Error(FString::Printf(TEXT("'%s' has unknown value '%s'"), Field, *Name));
				}
				Out.Add(FName(*Name));
			}
		};
		auto Enums = [&R, &Obj, &Names](const TCHAR* Field, auto& Out)
		{
			R.StringArray(Obj, Field, Names);
			for (const FString& Name : Names)
			{
				typename TRemoveReference<decltype(Out)>::Type::ElementType Value{};
				if (SimEnums::Parse(Name, Value))
				{
					Out.Add(Value);
				}
				else
				{
					R.Error(FString::Printf(TEXT("'%s' has unknown value '%s'"), Field, *Name));
				}
			}
		};
		Words(TEXT("modes"), Modes, Fit.Modes);
		Words(TEXT("roles"), Roles, Fit.Roles);
		Enums(TEXT("deliveries"), Fit.Deliveries);
		Enums(TEXT("targets"), Fit.Targets);
		Enums(TEXT("notEffects"), Fit.NotEffects);
		Enums(TEXT("slots"), Fit.Slots);
		Enums(TEXT("notSlots"), Fit.NotSlots);
		FString Shape;
		if (R.String(Obj, TEXT("shape"), Shape, false))
		{
			if (Shape != TEXT("single") && Shape != TEXT("area"))
			{
				R.Error(TEXT("'shape' must be single or area"));
			}
			Fit.Shape = FName(*Shape);
		}
		R.Bool(Obj, TEXT("attack"), Fit.bAttack);
		R.Bool(Obj, TEXT("weaponAttack"), Fit.bWeaponAttack);
		R.Bool(Obj, TEXT("noDamage"), Fit.bNoDamage);
		R.Int(Obj, TEXT("minCost"), Fit.MinCost, false);
		R.StringArray(Obj, TEXT("requires"), Names);
		for (const FString& TagName : Names)
		{
			ESimWeaponTags Tag = ESimWeaponTags::None;
			if (SimEnums::ParseWeaponTag(TagName, Tag))
			{
				Fit.Requires |= Tag;
			}
			else
			{
				R.Error(FString::Printf(TEXT("unknown weapon tag '%s' in 'requires'"), *TagName));
			}
		}
	}

	/** rares.json: the shared Rare pool. Loaded before cards.json; each card takes the ones that fit it as it is read. */
	void ReadSharedRares(FSimJsonReader& R, const FJsonObject& Root, FSimContent& Content)
	{
		const FSimJsonArray* Entries = nullptr;
		if (!Root.TryGetArrayField(TEXT("sharedRares"), Entries) || !Entries)
		{
			R.Error(TEXT("missing 'sharedRares' array"));
			return;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Entries)
		{
			const TSharedPtr<FJsonObject>* EntryObj = nullptr;
			if (!Value.IsValid() || !Value->TryGetObject(EntryObj) || !EntryObj || !EntryObj->IsValid())
			{
				R.Error(TEXT("a shared Rare is not an object"));
				continue;
			}
			const FJsonObject& Obj = **EntryObj;
			const int32 Before = R.Errors.Num();
			FSimSharedRare Rare;
			R.String(Obj, TEXT("name"), Rare.Name, true);
			R.Entry = Rare.Name;
			R.String(Obj, TEXT("family"), Rare.Family, true);
			R.String(Obj, TEXT("text"), Rare.Text, true);
			const TSharedPtr<FJsonObject>* FitObj = nullptr;
			const FSimJsonArray* FitList = nullptr;
			if (Obj.TryGetObjectField(TEXT("fits"), FitObj) && FitObj && FitObj->IsValid())
			{
				ReadRareFit(R, **FitObj, Rare.Fits.AddDefaulted_GetRef());
			}
			else if (Obj.TryGetArrayField(TEXT("fits"), FitList) && FitList)
			{
				for (const TSharedPtr<FJsonValue>& Each : *FitList)
				{
					const TSharedPtr<FJsonObject>* One = nullptr;
					if (Each.IsValid() && Each->TryGetObject(One) && One && One->IsValid())
					{
						ReadRareFit(R, **One, Rare.Fits.AddDefaulted_GetRef());
					}
					else
					{
						R.Error(TEXT("a 'fits' entry is not an object"));
					}
				}
			}
			if (Rare.Fits.Num() == 0)
			{
				R.Error(TEXT("needs 'fits' (an object or an array of them)"));
			}
			const TSharedPtr<FJsonObject>* PatchObj = nullptr;
			if (!Obj.TryGetObjectField(TEXT("patch"), PatchObj) || !PatchObj || !PatchObj->IsValid())
			{
				R.Error(TEXT("needs a 'patch' object"));
			}
			else
			{
				const FJsonObject& Patch = **PatchObj;
				// A shared Rare fits many cards: it can't name one card's effects by index or replace the list.
				if (Patch.HasField(TEXT("editEffects")) || Patch.HasField(TEXT("effects")))
				{
					R.Error(TEXT("a shared Rare's patch can't use 'editEffects' or 'effects' (use 'addEffects' and 'everyAttack')"));
				}
				const FSimJsonArray* Adds = nullptr;
				if (Patch.TryGetArrayField(TEXT("addEffects"), Adds) && Adds)
				{
					for (const TSharedPtr<FJsonValue>& Add : *Adds)
					{
						const TSharedPtr<FJsonObject>* AddObj = nullptr;
						FString Type;
						FString StatusName;
						ESimStatus Status = ESimStatus::Count;
						if (Add.IsValid() && Add->TryGetObject(AddObj) && AddObj && AddObj->IsValid() && (*AddObj)->TryGetStringField(TEXT("type"), Type)
							&& Type == TEXT("ApplyStatus") && (*AddObj)->TryGetStringField(TEXT("status"), StatusName) && SimEnums::Parse(StatusName, Status))
						{
							Rare.AddsStatuses.AddUnique(Status);
						}
					}
				}
				const TSharedPtr<FJsonObject>* Every = nullptr;
				if (Patch.TryGetObjectField(TEXT("everyAttack"), Every) && Every && Every->IsValid())
				{
					for (const TPair<FString, TSharedPtr<FJsonValue>>& Field : (*Every)->Values)
					{
						Rare.AttackRiders.Add(FName(*Field.Key));
					}
				}
				Rare.bEcho = Patch.HasField(TEXT("echo"));
				// Read the patch once on a blank card now, so its errors name the shared Rare once.
				FSimCardDef Probe;
				Probe.Effects.AddDefaulted();
				ReadCardFields(R, Patch, Probe, true);
			}
			const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer = TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Rare.EntryJson);
			FJsonSerializer::Serialize(EntryObj->ToSharedRef(), Writer);
			if (Content.SharedRares.ContainsByPredicate([&Rare](const FSimSharedRare& Other) { return Other.Name == Rare.Name; }))
			{
				R.Error(TEXT("two shared Rares share this name"));
			}
			if (R.Errors.Num() == Before)
			{
				Content.SharedRares.Add(MoveTemp(Rare));
			}
			R.Entry.Reset();
		}
	}

	void ReadCards(FSimJsonReader& Reader, const FJsonObject& Root, FSimContent& Content)
	{
		ForEachEntry(Reader, Root, TEXT("cards"), [&Content](FSimJsonReader& R, const FJsonObject& Obj)
		{
			const int32 Before = R.Errors.Num();
			FSimCardDef Def;
			ReadCardFields(R, Obj, Def, false);

			if (Def.Slot == ESimCardSlot::Reaction && Def.Reaction == ESimReaction::None)
			{
				R.Error(TEXT("Reaction cards need a 'reaction' (Intercept, Overwatch ...)"));
			}

			// The card's own Rare options ("rares") and Legendary ("legendary"), deck rework 2026-12-02.
			FSimAuthoredRarity Authored;
			const FSimJsonArray* Rares = nullptr;
			if (Obj.TryGetArrayField(TEXT("rares"), Rares) && Rares)
			{
				for (const TSharedPtr<FJsonValue>& Value : *Rares)
				{
					const TSharedPtr<FJsonObject>* RareObj = nullptr;
					FSimAuthoredTier Tier;
					if (!Value.IsValid() || !Value->TryGetObject(RareObj) || !RareObj || !RareObj->IsValid())
					{
						R.Error(TEXT("a Rare option is not an object"));
					}
					else if (ReadAuthoredTier(R, **RareObj, Def, Tier))
					{
						Authored.Rares.Add(MoveTemp(Tier));
					}
				}
			}
			// Then every shared Rare that fits the card (rares.json, Sam 2026-12-03): only cards with Rares of their own (the
			// class cards) take them, so monsters and basics stay as they are.
			Authored.OwnRares = Authored.Rares.Num();
			if (Authored.OwnRares > 0)
			{
				for (const FSimSharedRare& Shared : Content.SharedRares)
				{
					if (!SimRarePool::SharedRareFits(Shared, Def, Authored.Rares))
					{
						continue;
					}
					TSharedPtr<FJsonObject> SharedObj;
					const TSharedRef<TJsonReader<>> SharedReader = TJsonReaderFactory<>::Create(Shared.EntryJson);
					FSimAuthoredTier Tier;
					if (FJsonSerializer::Deserialize(SharedReader, SharedObj) && SharedObj.IsValid()
						&& ReadAuthoredTier(R, *SharedObj, Def, Tier))
					{
						Tier.Family = Shared.Family;
						Tier.bShared = true;
						Authored.Rares.Add(MoveTemp(Tier));
					}
				}
			}
			// "legendaries": the card's Legendaries (3 each since Sam 2026-12-02); the older single "legendary" still reads.
			TArray<TSharedPtr<FJsonObject>> LegendObjs;
			const FSimJsonArray* Legends = nullptr;
			const TSharedPtr<FJsonObject>* LegendObj = nullptr;
			if (Obj.TryGetArrayField(TEXT("legendaries"), Legends) && Legends)
			{
				for (const TSharedPtr<FJsonValue>& Value : *Legends)
				{
					const TSharedPtr<FJsonObject>* Each = nullptr;
					if (!Value.IsValid() || !Value->TryGetObject(Each) || !Each || !Each->IsValid())
					{
						R.Error(TEXT("a Legendary option is not an object"));
					}
					else
					{
						LegendObjs.Add(*Each);
					}
				}
			}
			else if (Obj.TryGetObjectField(TEXT("legendary"), LegendObj) && LegendObj && LegendObj->IsValid())
			{
				LegendObjs.Add(*LegendObj);
			}
			// Each Legendary keeps the Rare it grew from: one built on each Rare (or on the Common when there are none).
			for (const TSharedPtr<FJsonObject>& Each : LegendObjs)
			{
				const int32 Bases = Authored.Bases();
				for (int32 Index = 0; Index < Bases; ++Index)
				{
					FSimAuthoredTier Legend;
					const FSimCardDef& From = Authored.Rares.IsValidIndex(Index) ? Authored.Rares[Index].Card : Def;
					ReadAuthoredTier(R, *Each, From, Legend);
					Authored.Legendaries.Add(MoveTemp(Legend));
				}
				++Authored.LegendaryKinds;
			}

			if (R.Errors.Num() == Before)
			{
				const FName Id = Def.Id;
				AddDef(R, Content.Cards, MoveTemp(Def));
				if (Authored.Rares.Num() > 0 || Authored.Legendaries.Num() > 0)
				{
					Content.AuthoredRarity.Add(Id, MoveTemp(Authored));
				}
			}
		});
	}
}

const TArray<FString>& FSimContentLoader::KnownFiles()
{
	static const TArray<FString> Files =
	{
		TEXT("weapons.json"),
		TEXT("armor.json"),
		TEXT("classes.json"),
		TEXT("races.json"),
		TEXT("rares.json"), // before cards.json: each card takes the shared Rares that fit it as it is read
		TEXT("cards.json"),
		TEXT("units.json"),
		TEXT("scenarios.json"),
	};
	return Files;
}

bool FSimContentLoader::LoadFromString(const FString& FileName, const FString& JsonText, FSimContent& InOutContent, TArray<FString>& OutErrors)
{
	FSimJsonReader Reader(FileName, OutErrors);

	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> JsonReader = TJsonReaderFactory<>::Create(JsonText);
	if (!FJsonSerializer::Deserialize(JsonReader, Root) || !Root.IsValid())
	{
		Reader.Error(FString::Printf(TEXT("invalid JSON: %s"), *JsonReader->GetErrorMessage()));
		return false;
	}

	const FString Lower = FPaths::GetCleanFilename(FileName).ToLower();
	if (Lower == TEXT("weapons.json"))        { ReadWeapons(Reader, *Root, InOutContent); }
	else if (Lower == TEXT("armor.json"))     { ReadArmor(Reader, *Root, InOutContent); }
	else if (Lower == TEXT("classes.json"))   { ReadClasses(Reader, *Root, InOutContent); }
	else if (Lower == TEXT("races.json"))     { ReadRaces(Reader, *Root, InOutContent); }
	else if (Lower == TEXT("rares.json"))     { ReadSharedRares(Reader, *Root, InOutContent); }
	else if (Lower == TEXT("cards.json"))     { ReadCards(Reader, *Root, InOutContent); }
	else if (Lower == TEXT("units.json"))     { ReadUnits(Reader, *Root, InOutContent); }
	else if (Lower == TEXT("scenarios.json")) { ReadScenarios(Reader, *Root, InOutContent); }
	else
	{
		Reader.Error(TEXT("unknown content file name"));
	}

	return !Reader.HasNewErrors();
}

bool FSimContentLoader::LoadFromDirectory(const FString& Directory, FSimContent& OutContent, TArray<FString>& OutErrors)
{
	const int32 StartErrors = OutErrors.Num();
	OutContent.Reset();

	if (!IFileManager::Get().DirectoryExists(*Directory))
	{
		OutErrors.Add(FString::Printf(TEXT("SimData directory not found: %s"), *Directory));
		return false;
	}

	for (const FString& File : KnownFiles())
	{
		const FString Path = FPaths::Combine(Directory, File);
		if (!FPaths::FileExists(Path))
		{
			continue;
		}

		FString Text;
		if (!FFileHelper::LoadFileToString(Text, *Path))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: could not read file"), *File));
			continue;
		}
		LoadFromString(File, Text, OutContent, OutErrors);
	}

	Validate(OutContent, OutErrors);
	return OutErrors.Num() == StartErrors;
}

bool FSimContentLoader::Validate(const FSimContent& Content, TArray<FString>& OutErrors)
{
	const int32 StartErrors = OutErrors.Num();

	for (const TPair<FName, FSimUnitTemplate>& Pair : Content.Units)
	{
		const FSimUnitTemplate& Unit = Pair.Value;
		const FString Where = FString::Printf(TEXT("units.json [%s]"), *Unit.Id.ToString());

		if (Unit.IsHero())
		{
			if (!Content.FindClass(Unit.Class))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: unknown class '%s'"), *Where, *Unit.Class.ToString()));
			}
			if (!Content.FindRace(Unit.Race))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: unknown race '%s'"), *Where, *Unit.Race.ToString()));
			}
		}
		if (!Content.FindWeapon(Unit.MainHand))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: unknown mainHand '%s'"), *Where, *Unit.MainHand.ToString()));
		}
		if (!Unit.OffHand.IsNone() && !Content.FindWeapon(Unit.OffHand))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: unknown offHand '%s'"), *Where, *Unit.OffHand.ToString()));
		}
		if (!Unit.Ranged.IsNone())
		{
			const FSimWeaponDef* RangedDef = Content.FindWeapon(Unit.Ranged);
			if (!RangedDef)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: unknown ranged weapon '%s'"), *Where, *Unit.Ranged.ToString()));
			}
			else if (!RangedDef->IsRanged() && !RangedDef->HasTag(ESimWeaponTags::Thrown))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: '%s' in the ranged slot is neither Ranged nor Thrown"), *Where, *Unit.Ranged.ToString()));
			}
		}
		if (Unit.bPreferRanged && Unit.Ranged.IsNone())
		{
			OutErrors.Add(FString::Printf(TEXT("%s: preferRanged needs a 'ranged' weapon"), *Where));
		}
		if (!Unit.Armor.IsNone() && !Content.FindArmor(Unit.Armor))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: unknown armor '%s'"), *Where, *Unit.Armor.ToString()));
		}

		TSet<FName> SeenCards;
		for (const FName CardId : Unit.Deck)
		{
			if (!Content.FindCard(CardId))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: deck has unknown card '%s'"), *Where, *CardId.ToString()));
			}
			bool bAlreadyInDeck = false;
			SeenCards.Add(CardId, &bAlreadyInDeck);
			if (bAlreadyInDeck)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: deck has '%s' twice (singleton rule)"), *Where, *CardId.ToString()));
			}
		}
		TSet<int32> SwappedSlots;
		for (const FName Entry : Unit.DeckSwaps)
		{
			FName CardId;
			int32 MutatedSlot = 0;
			const bool bParsed = SimDeck::ParseSwap(Entry, CardId, MutatedSlot);
			const FSimCardDef* Card = Content.FindCard(CardId);
			if (!bParsed || !Card || Card->Number <= 0 || MutatedSlot > SimFormulas::DeckSlots)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: deckSwaps '%s' isn't a numbered card (or card@slot, slot 1 to %d)"), *Where, *Entry.ToString(), SimFormulas::DeckSlots));
				continue;
			}
			const int32 Slot = MutatedSlot > 0 ? MutatedSlot : Card->Number;
			if (MutatedSlot > 0 && SimFormulas::SlotBand(MutatedSlot) != SimFormulas::SlotBand(Card->Number))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: deckSwaps '%s' mutates across role bands (slot %d to %d)"), *Where, *Entry.ToString(), Card->Number, MutatedSlot));
			}
			bool bTwice = false;
			SwappedSlots.Add(Slot, &bTwice);
			if (bTwice)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: deckSwaps has two cards for slot %d"), *Where, Slot));
			}
		}
		for (const TPair<FName, int32>& Tier : Unit.DeckTiers)
		{
			if (!Content.FindCard(Tier.Key))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: deckTiers names unknown card '%s'"), *Where, *Tier.Key.ToString()));
			}
		}
	}

	for (const TPair<FName, FSimClassDef>& Pair : Content.Classes)
	{
		for (const FName ActionId : Pair.Value.BasicActions)
		{
			const FSimCardDef* Action = Content.FindCard(ActionId);
			if (!Action)
			{
				OutErrors.Add(FString::Printf(TEXT("classes.json [%s]: unknown basic action '%s'"), *Pair.Key.ToString(), *ActionId.ToString()));
			}
			else if (Action->Slot == ESimCardSlot::Reaction)
			{
				OutErrors.Add(FString::Printf(TEXT("classes.json [%s]: basic action '%s' can't use the reaction slot"), *Pair.Key.ToString(), *ActionId.ToString()));
			}
		}
		// Base deck: exactly one card per slot, 1 to 25 in order, from the class's own pool.
		const TArray<FName>& BaseDeck = Pair.Value.BaseDeck;
		if (BaseDeck.Num() > 0 && BaseDeck.Num() != SimFormulas::DeckSlots)
		{
			OutErrors.Add(FString::Printf(TEXT("classes.json [%s]: baseDeck has %d cards, needs %d"), *Pair.Key.ToString(), BaseDeck.Num(), SimFormulas::DeckSlots));
		}
		for (int32 Index = 0; Index < BaseDeck.Num(); ++Index)
		{
			const FSimCardDef* Card = Content.FindCard(BaseDeck[Index]);
			if (!Card)
			{
				OutErrors.Add(FString::Printf(TEXT("classes.json [%s]: baseDeck has unknown card '%s'"), *Pair.Key.ToString(), *BaseDeck[Index].ToString()));
			}
			else if (Card->Number != Index + 1 || !Card->VariantOf.IsNone())
			{
				OutErrors.Add(FString::Printf(TEXT("classes.json [%s]: baseDeck slot %d holds '%s' (number %d); each slot needs its own numbered Common"),
					*Pair.Key.ToString(), Index + 1, *BaseDeck[Index].ToString(), Card->Number));
			}
		}
	}

	// Every card, and every card's own Rare and Legendary options as they play.
	TArray<TPair<const FSimCardDef*, FString>> ToCheck;
	for (const TPair<FName, FSimCardDef>& Pair : Content.Cards)
	{
		ToCheck.Emplace(&Pair.Value, FString::Printf(TEXT("cards.json [%s]"), *Pair.Key.ToString()));
	}
	for (const TPair<FName, FSimAuthoredRarity>& Pair : Content.AuthoredRarity)
	{
		for (const FSimAuthoredTier& Tier : Pair.Value.Rares)
		{
			ToCheck.Emplace(&Tier.Card, FString::Printf(TEXT("cards.json [%s] Rare '%s'"), *Pair.Key.ToString(), *Tier.Name));
		}
		for (const FSimAuthoredTier& Tier : Pair.Value.Legendaries)
		{
			ToCheck.Emplace(&Tier.Card, FString::Printf(TEXT("cards.json [%s] Legendary '%s'"), *Pair.Key.ToString(), *Tier.Name));
		}
	}
	for (const TPair<const FSimCardDef*, FString>& Checked : ToCheck)
	{
		const FSimCardDef& Card = *Checked.Key;
		const FString& Where = Checked.Value;

		if (Card.Cost > 0 && Card.Resource.IsNone())
		{
			OutErrors.Add(FString::Printf(TEXT("%s: has a cost but no 'resource'"), *Where));
		}
		if (SimFormulas::RarityTier(Card.Rarity) < 0)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: rarity '%s' isn't Common, Uncommon, Rare or Legendary"), *Where, *Card.Rarity.ToString()));
		}
		if (Card.Number < 0 || Card.Number > SimFormulas::DeckSlots)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: number must be 1 to %d"), *Where, SimFormulas::DeckSlots));
		}
		if (!Card.VariantOf.IsNone())
		{
			const FSimCardDef* Base = Content.FindCard(Card.VariantOf);
			if (!Base)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: variantOf names unknown card '%s'"), *Where, *Card.VariantOf.ToString()));
			}
			else if (SimFormulas::RarityTier(Card.Rarity) <= 0 || !Base->VariantOf.IsNone())
			{
				OutErrors.Add(FString::Printf(TEXT("%s: a variant needs a rarity above Common, of a card that isn't a variant itself"), *Where));
			}
		}
		if (Card.RangeKind == ESimCardRange::Fixed && Card.Range < 0)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: range can't be negative"), *Where));
		}
		if (Card.Delivery.HasDelivery())
		{
			const FSimCardDelivery& D = Card.Delivery;
			const ESimDeliveryKind K = D.Kind;
			// Where each delivery can be aimed: a Nova goes off around the caster (Self); weapon blows and Seek reach a
			// unit (Enemy, or Any); a Sweep is aimed at a unit or a point; the rest at a point or a unit.
			const bool bSelfOk = K == ESimDeliveryKind::Nova;
			const bool bUnitOk = K != ESimDeliveryKind::Nova;
			const bool bTileOk = K != ESimDeliveryKind::Nova && !D.IsWeaponDirect() && K != ESimDeliveryKind::Seek;
			const bool bUnitTarget = Card.Target == ESimCardTarget::Enemy || Card.Target == ESimCardTarget::Any;
			if (!((Card.Target == ESimCardTarget::Self && bSelfOk) || (bUnitTarget && bUnitOk) || (Card.Target == ESimCardTarget::Tile && bTileOk)))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: a %s delivery can't be aimed at %s (Nova: Self; Swing, Shot, Throw, Seek: an enemy; the rest: an enemy or a Tile)"),
					*Where, SimEnums::ToString(K), SimEnums::ToString(Card.Target)));
			}
			if (K == ESimDeliveryKind::Shot && Card.RequiresWeapon != ESimWeaponTags::Ranged)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: a Shot comes from a ranged weapon; the card should require Ranged (a spell is a Bolt, a thrown weapon a Throw)"), *Where));
			}
			if (D.Kind == ESimDeliveryKind::Spray && (D.Pellets < 1 || D.Cone <= 0.0))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: a Spray needs pellets of at least 1 and a cone above 0"), *Where));
			}
			if (D.Strikes < 1 || D.Strikes > 32)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: a delivery's strikes run from 1 to 32"), *Where));
			}
			if ((D.Strikes > 1 || D.Area > 0.0) && D.Kind != ESimDeliveryKind::Drop)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: strikes and area are for a Drop delivery (a strike from above, or a storm)"), *Where));
			}
			if (D.Spread < 0.0 || D.Burst < 0.0 || D.Pierce < 0 || D.Falloff < 0.0 || D.Shrapnel < 0 || D.ShrapnelRange < 0.0 || D.Area < 0.0
				|| D.Ramp < 0.0 || D.PierceLoss < 0.0)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: delivery numbers can't be negative"), *Where));
			}
			if (Card.PickKind == ESimCardPick::Point && (Card.Target != ESimCardTarget::Enemy || !Card.Effects.ContainsByPredicate(
				[](const FSimCardEffect& Effect) { return Effect.Type == ESimEffectType::Move; })))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: a Point pick is a leap before the shot: an Enemy card with a Move effect"), *Where));
			}
			if (Card.Shots < 1 || Card.Shots > 12)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: shots run from 1 to 12"), *Where));
			}
			if (D.Arc != 0.0 && (K != ESimDeliveryKind::Sweep || D.Arc < 0.0 || D.Arc > 360.0))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: 'arc' is a Sweep's width in degrees (above 0, up to 360)"), *Where));
			}
			if (D.Shrapnel > 0 && D.Burst <= 0.0)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: shrapnel comes from a burst; give the delivery a burst radius"), *Where));
			}
		}

		for (const FSimCardEffect& Effect : Card.Effects)
		{
			const FString What = FString::Printf(TEXT("%s: %s effect"), *Where, SimEnums::ToString(Effect.Type));
			// On a Self card, "Target" means the player. Move, CreateTerrain and the Phase A point effects (zones, summons,
			// walls; a decoy appears beside the player) use the tile, not a unit.
			const bool bUsesUnits = Effect.Type != ESimEffectType::Move && Effect.Type != ESimEffectType::CreateTerrain
				&& Effect.Type != ESimEffectType::GainMovement && Effect.Type != ESimEffectType::CreateZone
				&& Effect.Type != ESimEffectType::Summon && Effect.Type != ESimEffectType::CreateWall
				&& Effect.Type != ESimEffectType::SummonIllusion;
			if (Effect.Type == ESimEffectType::Swap && (Card.Target == ESimCardTarget::Self || Card.Target == ESimCardTarget::Tile || Card.IsAimed()))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: Swap needs a card aimed straight at a unit (not Self, Tile or a cast)"), *What));
			}
			// On an aimed card, "Target" means the units the shot struck, so it needs no unit target.
			const bool bNeedsUnitTarget = bUsesUnits && (Effect.Who == ESimEffectWho::Arc
				|| (Effect.Who == ESimEffectWho::Target && !Card.IsAimed() && Card.Target != ESimCardTarget::Self));
			if (bNeedsUnitTarget && (Card.Target == ESimCardTarget::Tile || (Card.Target == ESimCardTarget::Self && Effect.Who == ESimEffectWho::Arc)))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: who '%s' needs a unit target, but the card targets %s"),
					*What, SimEnums::ToString(Effect.Who), SimEnums::ToString(Card.Target)));
			}
			if ((Effect.Type == ESimEffectType::ApplyStatus || Effect.Type == ESimEffectType::RemoveStatus) && Effect.Status == ESimStatus::Count)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: needs a 'status'"), *What));
			}
			if ((Effect.Condition.Type == ESimConditionType::TargetHasStatus || Effect.Condition.Type == ESimConditionType::TargetLacksStatus)
				&& Effect.Condition.Status == ESimStatus::Count)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: condition needs a 'status'"), *What));
			}
			if (Effect.Type == ESimEffectType::Move && Card.Target != ESimCardTarget::Tile && Card.PickKind != ESimCardPick::Point)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: Move needs a card that targets a Tile (or picks a Point)"), *What));
			}
			if (Effect.Who == ESimEffectWho::Pick && Card.PickKind != ESimCardPick::Ally)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: who 'Pick' needs a card that picks an Ally"), *What));
			}
			if (Effect.bSourcePick && Card.PickKind != ESimCardPick::Ally)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: 'sourcePick' needs a card that picks an Ally"), *What));
			}
			// An Attack with no damage and addModifier false is a pure attack roll (a control spell that only
			// lands a status on a hit); with addModifier true it still needs something to roll.
			if (Effect.Type == ESimEffectType::Attack && Effect.Weapon <= 0.0 && !Effect.Value.IsRolled() && Effect.bAddModifier)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: Attack needs weapon or a value range, or addModifier false"), *What));
			}
			if (!Effect.Value.IsValid() || !Effect.Step.IsValid() || Effect.Weapon < 0.0)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: a range runs low to high, and weapon is not negative"), *What));
			}
			if (Effect.Duration < 1 || Effect.Distance < 0 || Effect.Radius < 0 || Effect.Amount < 0)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: duration must be 1 or more; distance, radius and amount can't be negative"), *What));
			}
		}
	}

	for (const TPair<FName, FSimScenarioDef>& Pair : Content.Scenarios)
	{
		const FSimScenarioDef& Scenario = Pair.Value;
		const FString Where = FString::Printf(TEXT("scenarios.json [%s]"), *Scenario.Id.ToString());

		FSimGrid Grid;
		FString GridError;
		if (!FSimGrid::FromAscii(Scenario.MapRows, Grid, GridError))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: %s"), *Where, *GridError));
			continue;
		}

		for (const FSimPlacementDef& Placement : Scenario.Placements)
		{
			if (!Content.FindUnit(Placement.Template))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: unknown unit '%s'"), *Where, *Placement.Template.ToString()));
			}
			const FSimUnitTemplate* Template = Content.FindUnit(Placement.Template);
			const double Radius = SimGeo::RadiusForSize(Template ? Template->Size : ESimSize::Medium);
			if (!Grid.IsCircleClear(Placement.Position, Radius))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: '%s' placed on blocked ground or off the map at %s"),
					*Where, *Placement.Template.ToString(), *Placement.Position.ToString()));
			}
		}
	}

	return OutErrors.Num() == StartErrors;
}
