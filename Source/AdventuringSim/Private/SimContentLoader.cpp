// Adventuring - headless rules core.

#include "SimContentLoader.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "SimContent.h"
#include "SimGrid.h"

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

		bool Dice(const FJsonObject& Obj, const TCHAR* Field, FSimDice& Out, bool bRequired)
		{
			// A bare number is a flat amount: "dice": 3 is the same as "dice": "3".
			double Flat = 0.0;
			if (Obj.TryGetNumberField(Field, Flat))
			{
				Out = FSimDice();
				Out.Bonus = static_cast<int32>(Flat);
				return true;
			}

			FString Text;
			if (!String(Obj, Field, Text, bRequired))
			{
				return false;
			}
			if (!FSimDice::Parse(Text, Out))
			{
				Error(FString::Printf(TEXT("field '%s' is not a dice expression: '%s'"), Field, *Text));
				return false;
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

		bool Point(const FJsonObject& Obj, const TCHAR* Field, FIntPoint& Out)
		{
			const FSimJsonArray* Values = nullptr;
			if (!Obj.TryGetArrayField(Field, Values) || !Values || Values->Num() != 2)
			{
				Error(FString::Printf(TEXT("field '%s' must be [x, y]"), Field));
				return false;
			}
			double X = 0.0;
			double Y = 0.0;
			if (!(*Values)[0]->TryGetNumber(X) || !(*Values)[1]->TryGetNumber(Y))
			{
				Error(FString::Printf(TEXT("field '%s' must be [x, y] numbers"), Field));
				return false;
			}
			Out = FIntPoint(static_cast<int32>(X), static_cast<int32>(Y));
			return true;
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
			R.Dice(Obj, TEXT("damage"), Def.Damage, true);
			R.Dice(Obj, TEXT("twoHandedDamage"), Def.TwoHandedDamage, false);
			R.Int(Obj, TEXT("range"), Def.Range, false);
			R.Int(Obj, TEXT("piercing"), Def.Piercing, false);
			R.Int(Obj, TEXT("armorBonus"), Def.ArmorBonus, false);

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

			// Reach weapons default to 2 tiles unless a range is given.
			if (Def.HasTag(ESimWeaponTags::Reach) && !Obj.HasField(TEXT("range")))
			{
				Def.Range = 2;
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
			R.Int(Obj, TEXT("movePenalty"), Def.MovePenalty, false);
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
			R.Int(Obj, TEXT("resourceStart"), Def.ResourceStart, false);
			R.Int(Obj, TEXT("resourcePerTurn"), Def.ResourcePerTurn, false);
			R.Int(Obj, TEXT("resourceOnMeleeHit"), Def.ResourceOnMeleeHit, false);
			R.Int(Obj, TEXT("resourceOnDamaged"), Def.ResourceOnDamaged, false);
			ReadReactionList(R, Obj, Def.Reactions);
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
			R.Int(Obj, TEXT("speed"), Def.Speed, true);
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
			R.Name(Obj, TEXT("armor"), Def.Armor, false);

			R.OptionalInt(Obj, TEXT("maxHP"), Def.MaxHPOverride);
			R.OptionalInt(Obj, TEXT("armorValue"), Def.ArmorOverride);
			R.OptionalInt(Obj, TEXT("evasion"), Def.EvasionOverride);
			R.OptionalInt(Obj, TEXT("accuracy"), Def.AccuracyOverride);
			R.OptionalInt(Obj, TEXT("speed"), Def.SpeedOverride);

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
					R.Point(**PlacementObj, TEXT("at"), Placement.Position);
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
	bool ReadCardEffect(FSimJsonReader& R, const FJsonObject& Obj, FSimCardEffect& Effect)
	{
		const int32 Before = R.Errors.Num();
		R.Enum(Obj, TEXT("type"), Effect.Type, true);
		R.Enum(Obj, TEXT("who"), Effect.Who, false);
		R.Int(Obj, TEXT("radius"), Effect.Radius, false);

		// Defaults that differ by type.
		if (Effect.Type != ESimEffectType::Attack)
		{
			Effect.WeaponDice = 0;
		}
		if (Effect.Type == ESimEffectType::Heal || Effect.Type == ESimEffectType::Guard || Effect.Type == ESimEffectType::Damage)
		{
			Effect.bAddModifier = false;
		}

		R.Int(Obj, TEXT("weaponDice"), Effect.WeaponDice, false);
		R.Dice(Obj, TEXT("dice"), Effect.Dice, false);
		R.Int(Obj, TEXT("accuracy"), Effect.Accuracy, false);
		R.Int(Obj, TEXT("piercing"), Effect.Piercing, false);
		R.Bool(Obj, TEXT("addModifier"), Effect.bAddModifier);
		R.Bool(Obj, TEXT("halfDamage"), Effect.bHalfDamage);
		R.Enum(Obj, TEXT("status"), Effect.Status, false);
		R.Int(Obj, TEXT("duration"), Effect.Duration, false);
		R.Int(Obj, TEXT("magnitude"), Effect.Magnitude, false);
		R.Int(Obj, TEXT("distance"), Effect.Distance, false);
		R.Bool(Obj, TEXT("jump"), Effect.bJump);
		R.Bool(Obj, TEXT("noProvoke"), Effect.bNoProvoke);
		R.Enum(Obj, TEXT("terrain"), Effect.Terrain, false);
		R.Int(Obj, TEXT("amount"), Effect.Amount, false);

		const TSharedPtr<FJsonObject>* ConditionObj = nullptr;
		if (Obj.TryGetObjectField(TEXT("if"), ConditionObj) && ConditionObj && ConditionObj->IsValid())
		{
			R.Enum(**ConditionObj, TEXT("type"), Effect.Condition.Type, true);
			R.Int(**ConditionObj, TEXT("value"), Effect.Condition.Value, false);
			R.Enum(**ConditionObj, TEXT("status"), Effect.Condition.Status, false);
		}
		return R.Errors.Num() == Before;
	}

	void ReadCards(FSimJsonReader& Reader, const FJsonObject& Root, FSimContent& Content)
	{
		ForEachEntry(Reader, Root, TEXT("cards"), [&Content](FSimJsonReader& R, const FJsonObject& Obj)
		{
			const int32 Before = R.Errors.Num();
			FSimCardDef Def;
			R.Name(Obj, TEXT("id"), Def.Id, true);
			R.String(Obj, TEXT("name"), Def.Name, false);
			R.String(Obj, TEXT("text"), Def.Text, false);
			R.Name(Obj, TEXT("pool"), Def.Pool, true);
			R.Enum(Obj, TEXT("slot"), Def.Slot, true);
			R.Name(Obj, TEXT("resource"), Def.Resource, false);
			R.Int(Obj, TEXT("cost"), Def.Cost, false);
			R.Enum(Obj, TEXT("target"), Def.Target, true);
			R.Enum(Obj, TEXT("reaction"), Def.Reaction, false);

			// "range": "weapon" | "melee" | a number of tiles.
			if (Obj.HasField(TEXT("range")))
			{
				double Tiles = 0.0;
				FString RangeText;
				if (Obj.TryGetNumberField(TEXT("range"), Tiles))
				{
					Def.RangeKind = ESimCardRange::Fixed;
					Def.Range = static_cast<int32>(Tiles);
				}
				else if (Obj.TryGetStringField(TEXT("range"), RangeText) && SimEnums::Parse(RangeText, Def.RangeKind) && Def.RangeKind != ESimCardRange::Fixed)
				{
				}
				else
				{
					R.Error(TEXT("'range' must be \"weapon\", \"melee\" or a number of tiles"));
				}
			}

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

			TArray<FString> TagNames;
			R.StringArray(Obj, TEXT("tags"), TagNames);
			for (const FString& TagName : TagNames)
			{
				Def.Tags.Add(FName(*TagName));
			}

			const FSimJsonArray* Effects = nullptr;
			const bool bHasEffects = Obj.TryGetArrayField(TEXT("effects"), Effects) && Effects && Effects->Num() > 0;
			if (bHasEffects)
			{
				for (const TSharedPtr<FJsonValue>& Value : *Effects)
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
			}
			else if (Def.Reaction == ESimReaction::None)
			{
				R.Error(TEXT("missing 'effects' (a non-empty array)"));
			}

			if (Def.Slot == ESimCardSlot::Reaction && Def.Reaction == ESimReaction::None)
			{
				R.Error(TEXT("Reaction cards need a 'reaction' (Intercept, Overwatch ...)"));
			}

			if (R.Errors.Num() == Before)
			{
				AddDef(R, Content.Cards, MoveTemp(Def));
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
	}

	for (const TPair<FName, FSimCardDef>& Pair : Content.Cards)
	{
		const FSimCardDef& Card = Pair.Value;
		const FString Where = FString::Printf(TEXT("cards.json [%s]"), *Card.Id.ToString());

		if (Card.Cost > 0 && Card.Resource.IsNone())
		{
			OutErrors.Add(FString::Printf(TEXT("%s: has a cost but no 'resource'"), *Where));
		}
		if (Card.RangeKind == ESimCardRange::Fixed && Card.Range < 0)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: range can't be negative"), *Where));
		}

		for (const FSimCardEffect& Effect : Card.Effects)
		{
			const FString What = FString::Printf(TEXT("%s: %s effect"), *Where, SimEnums::ToString(Effect.Type));
			// On a Self card, "Target" means the player. Move and CreateTerrain use the tile, not a unit.
			const bool bUsesUnits = Effect.Type != ESimEffectType::Move && Effect.Type != ESimEffectType::CreateTerrain;
			const bool bNeedsUnitTarget = bUsesUnits && (Effect.Who == ESimEffectWho::Target || Effect.Who == ESimEffectWho::Arc);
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
			if (Effect.Type == ESimEffectType::Move && Card.Target != ESimCardTarget::Tile)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: Move needs a card that targets a Tile"), *What));
			}
			if (Effect.Type == ESimEffectType::Attack && Effect.WeaponDice <= 0 && Effect.Dice.Count <= 0)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: Attack needs weaponDice or dice"), *What));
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
			if (!Grid.IsPassable(Placement.Position))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: '%s' placed on blocked or out-of-bounds tile (%d, %d)"),
					*Where, *Placement.Template.ToString(), Placement.Position.X, Placement.Position.Y));
			}
		}
	}

	return OutErrors.Num() == StartErrors;
}
