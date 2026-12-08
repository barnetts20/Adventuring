// Adventuring - headless rules core.

#include "SimSave.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/Crc.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "SimCampaign.h"
#include "SimSaga.h"
#include "SimWorldCampaign.h"

namespace
{
	const TCHAR* const CampaignFormat = TEXT("adventuring-campaign");
	const TCHAR* const ProfileFormat = TEXT("adventuring-profile");

	// ---------------------------------------------------------------- Writing

	/**
	 * A small JSON writer: objects and arrays, one value per line, tabs for depth. The sim only reads JSON through the
	 * DOM, so writing text directly keeps saves free of engine writer types (and the same in the editor and the shim).
	 */
	class FSaveWriter
	{
	public:
		FString Text;

		void BeginObject() { Open(TEXT('{')); }
		void EndObject() { Close(TEXT('}')); }
		void BeginArray() { Open(TEXT('[')); }
		void EndArray() { Close(TEXT(']')); }

		FSaveWriter& Key(const TCHAR* Name)
		{
			Separate();
			AppendString(Name);
			Text += TEXT(": ");
			bAfterKey = true;
			return *this;
		}

		void Str(const FString& Value) { Separate(); AppendString(Value); }
		void Name(FName Value) { Str(Value.IsNone() ? FString() : Value.ToString()); }
		void Int(int64 Value) { Separate(); Text += FString::Printf(TEXT("%lld"), static_cast<long long>(Value)); }
		void Num(double Value) { Separate(); Text += FString::Printf(TEXT("%.17g"), Value); }
		void Bool(bool bValue) { Separate(); Text += bValue ? TEXT("true") : TEXT("false"); }
		/** 64-bit values go as hex text: JSON numbers are doubles and would lose the low bits. */
		void U64(uint64 Value) { Str(FString::Printf(TEXT("%016llx"), static_cast<unsigned long long>(Value))); }

		void Names(const TArray<FName>& Values) { BeginArray(); for (const FName Value : Values) { Name(Value); } EndArray(); }
		void Ints(const TArray<int32>& Values) { BeginArray(); for (const int32 Value : Values) { Int(Value); } EndArray(); }
		void Strs(const TArray<FString>& Values) { BeginArray(); for (const FString& Value : Values) { Str(Value); } EndArray(); }

	private:
		/** Per open container: whether it has had an entry yet. */
		TArray<bool> HasEntry;
		bool bAfterKey = false;

		void Indent()
		{
			Text += TEXT('\n');
			for (int32 Depth = 0; Depth < HasEntry.Num(); ++Depth)
			{
				Text += TEXT('\t');
			}
		}

		/** Before a key, or a value that has no key: the comma and the new line. */
		void Separate()
		{
			if (bAfterKey)
			{
				bAfterKey = false;
				return;
			}
			if (HasEntry.Num() > 0)
			{
				if (HasEntry.Last())
				{
					Text += TEXT(',');
				}
				HasEntry.Last() = true;
				Indent();
			}
		}

		void Open(TCHAR Bracket)
		{
			Separate();
			Text += Bracket;
			HasEntry.Add(false);
		}

		void Close(TCHAR Bracket)
		{
			const bool bHad = HasEntry.Num() > 0 && HasEntry.Last();
			HasEntry.Pop();
			if (bHad)
			{
				Indent();
			}
			Text += Bracket;
		}

		void AppendString(const FString& Value)
		{
			Text += TEXT('"');
			for (int32 Index = 0; Index < Value.Len(); ++Index)
			{
				const TCHAR Ch = Value[Index];
				switch (Ch)
				{
				case TEXT('"'): Text += TEXT("\\\""); break;
				case TEXT('\\'): Text += TEXT("\\\\"); break;
				case TEXT('\n'): Text += TEXT("\\n"); break;
				case TEXT('\r'): Text += TEXT("\\r"); break;
				case TEXT('\t'): Text += TEXT("\\t"); break;
				default:
					if (static_cast<uint32>(Ch) < 0x20)
					{
						Text += FString::Printf(TEXT("\\u%04x"), static_cast<uint32>(Ch));
					}
					else
					{
						Text += Ch;
					}
					break;
				}
			}
			Text += TEXT('"');
		}
	};

	// ---------------------------------------------------------------- Reading

	/** Field readers over the DOM. A missing field keeps the default, so a save from before a field existed still loads. */
	struct FSaveReader
	{
		TArray<FString>& Errors;
		FString Where;

		explicit FSaveReader(TArray<FString>& InErrors) : Errors(InErrors) {}

		void Error(const FString& Text) { Errors.Add(Where.IsEmpty() ? Text : FString::Printf(TEXT("%s: %s"), *Where, *Text)); }

		static int32 Int(const FJsonObject& Obj, const TCHAR* Key, int32 Default = 0)
		{
			double Value = 0.0;
			return Obj.TryGetNumberField(Key, Value) ? static_cast<int32>(FMath::RoundToDouble(Value)) : Default;
		}
		static double Num(const FJsonObject& Obj, const TCHAR* Key, double Default = 0.0)
		{
			double Value = 0.0;
			return Obj.TryGetNumberField(Key, Value) ? Value : Default;
		}
		static bool Bool(const FJsonObject& Obj, const TCHAR* Key, bool bDefault = false)
		{
			bool bValue = false;
			return Obj.TryGetBoolField(Key, bValue) ? bValue : bDefault;
		}
		static FString Str(const FJsonObject& Obj, const TCHAR* Key)
		{
			FString Value;
			Obj.TryGetStringField(Key, Value);
			return Value;
		}
		static FName Name(const FJsonObject& Obj, const TCHAR* Key)
		{
			const FString Value = Str(Obj, Key);
			return Value.IsEmpty() ? NAME_None : FName(*Value);
		}
		static bool ParseHex(const FString& Text, uint64& Out)
		{
			if (Text.IsEmpty() || Text.Len() > 16)
			{
				return false;
			}
			uint64 Value = 0;
			for (int32 Index = 0; Index < Text.Len(); ++Index)
			{
				const TCHAR Ch = Text[Index];
				uint64 Digit = 0;
				if (Ch >= TEXT('0') && Ch <= TEXT('9')) { Digit = Ch - TEXT('0'); }
				else if (Ch >= TEXT('a') && Ch <= TEXT('f')) { Digit = 10 + (Ch - TEXT('a')); }
				else if (Ch >= TEXT('A') && Ch <= TEXT('F')) { Digit = 10 + (Ch - TEXT('A')); }
				else { return false; }
				Value = (Value << 4) | Digit;
			}
			Out = Value;
			return true;
		}
		bool U64(const FJsonObject& Obj, const TCHAR* Key, uint64& Out)
		{
			const FString Text = Str(Obj, Key);
			if (!ParseHex(Text, Out))
			{
				Error(FString::Printf(TEXT("%s is not a 64-bit hex value"), Key));
				return false;
			}
			return true;
		}
		static const TArray<TSharedPtr<FJsonValue>>* Array(const FJsonObject& Obj, const TCHAR* Key)
		{
			const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
			return Obj.TryGetArrayField(Key, Values) ? Values : nullptr;
		}
		static const FJsonObject* Object(const FJsonObject& Obj, const TCHAR* Key)
		{
			const TSharedPtr<FJsonObject>* Child = nullptr;
			return Obj.TryGetObjectField(Key, Child) && Child && Child->IsValid() ? Child->Get() : nullptr;
		}
		static const FJsonObject* AsObject(const TSharedPtr<FJsonValue>& Value)
		{
			const TSharedPtr<FJsonObject>* Child = nullptr;
			return Value.IsValid() && Value->TryGetObject(Child) && Child && Child->IsValid() ? Child->Get() : nullptr;
		}
		static TArray<FName> Names(const FJsonObject& Obj, const TCHAR* Key)
		{
			TArray<FName> Out;
			if (const TArray<TSharedPtr<FJsonValue>>* Values = Array(Obj, Key))
			{
				for (const TSharedPtr<FJsonValue>& Value : *Values)
				{
					FString Text;
					if (Value.IsValid() && Value->TryGetString(Text))
					{
						Out.Add(Text.IsEmpty() ? NAME_None : FName(*Text));
					}
				}
			}
			return Out;
		}
		static TArray<FString> Strs(const FJsonObject& Obj, const TCHAR* Key)
		{
			TArray<FString> Out;
			if (const TArray<TSharedPtr<FJsonValue>>* Values = Array(Obj, Key))
			{
				for (const TSharedPtr<FJsonValue>& Value : *Values)
				{
					FString Text;
					if (Value.IsValid() && Value->TryGetString(Text))
					{
						Out.Add(Text);
					}
				}
			}
			return Out;
		}
		static TArray<int32> Ints(const FJsonObject& Obj, const TCHAR* Key)
		{
			TArray<int32> Out;
			if (const TArray<TSharedPtr<FJsonValue>>* Values = Array(Obj, Key))
			{
				for (const TSharedPtr<FJsonValue>& Value : *Values)
				{
					double Number = 0.0;
					if (Value.IsValid() && Value->TryGetNumber(Number))
					{
						Out.Add(static_cast<int32>(FMath::RoundToDouble(Number)));
					}
				}
			}
			return Out;
		}
	};

	bool ParseRoot(const FString& Json, const TCHAR* Format, int32 MaxVersion, TSharedPtr<FJsonObject>& OutRoot, int32& OutVersion,
		TArray<FString>& OutErrors)
	{
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
		if (!FJsonSerializer::Deserialize(Reader, OutRoot) || !OutRoot.IsValid())
		{
			OutErrors.Add(TEXT("The save is not valid JSON"));
			return false;
		}
		FString Found;
		OutRoot->TryGetStringField(TEXT("format"), Found);
		if (Found != Format)
		{
			OutErrors.Add(FString::Printf(TEXT("Not a %s save (format \"%s\")"), Format, *Found));
			return false;
		}
		OutVersion = FSaveReader::Int(*OutRoot, TEXT("version"));
		if (OutVersion < 1 || OutVersion > MaxVersion)
		{
			OutErrors.Add(FString::Printf(TEXT("Save version %d can't be read by this build (it reads 1 to %d)"), OutVersion, MaxVersion));
			return false;
		}
		return true;
	}

	// ---------------------------------------------------------------- Pieces

	/** Map keys go out sorted by name, so the same state always writes the same text. */
	bool NameOrder(const FName& A, const FName& B)
	{
		return A.ToString() < B.ToString();
	}

	void WriteRng(FSaveWriter& W, const TCHAR* Key, const FSimRng& Rng)
	{
		W.Key(Key).BeginObject();
		W.Key(TEXT("state")).U64(Rng.GetState());
		W.Key(TEXT("inc")).U64(Rng.GetIncrement());
		W.EndObject();
	}

	void ReadRng(FSaveReader& R, const FJsonObject& Parent, const TCHAR* Key, FSimRng& Out)
	{
		const FJsonObject* Obj = FSaveReader::Object(Parent, Key);
		uint64 State = 0;
		uint64 Inc = 0;
		if (!Obj || !R.U64(*Obj, TEXT("state"), State) || !R.U64(*Obj, TEXT("inc"), Inc))
		{
			R.Error(FString::Printf(TEXT("random stream %s is missing"), Key));
			return;
		}
		Out.SetRawState(State, Inc);
	}

	void WriteIntVector(FSaveWriter& W, const TCHAR* Key, const FIntVector& V)
	{
		W.Key(Key).BeginArray();
		W.Int(V.X);
		W.Int(V.Y);
		W.Int(V.Z);
		W.EndArray();
	}

	FIntVector ReadIntVector(const FJsonObject& Obj, const TCHAR* Key)
	{
		const TArray<int32> Values = FSaveReader::Ints(Obj, Key);
		return Values.Num() == 3 ? FIntVector(Values[0], Values[1], Values[2]) : FIntVector::NoneValue;
	}

	void WritePos(FSaveWriter& W, const TCHAR* Key, const FSimPos& Pos)
	{
		W.Key(Key).BeginArray();
		W.Num(Pos.X);
		W.Num(Pos.Y);
		W.EndArray();
	}

	FSimPos ReadPos(const FJsonObject& Obj, const TCHAR* Key)
	{
		const TArray<TSharedPtr<FJsonValue>>* Values = FSaveReader::Array(Obj, Key);
		double X = 0.0;
		double Y = 0.0;
		if (!Values || Values->Num() != 2 || !(*Values)[0].IsValid() || !(*Values)[1].IsValid() || !(*Values)[0]->TryGetNumber(X)
			|| !(*Values)[1]->TryGetNumber(Y))
		{
			return FSimPos::Unset();
		}
		return FSimPos(X, Y);
	}

	void WriteNpc(FSaveWriter& W, const FSimNpc& Npc)
	{
		W.BeginObject();
		W.Key(TEXT("id")).Name(Npc.Id);
		W.Key(TEXT("name")).Str(Npc.Name);
		W.Key(TEXT("role")).Str(Npc.Role);
		W.Key(TEXT("archetype")).Name(Npc.Archetype);
		W.Key(TEXT("named")).Bool(Npc.bNamed);
		W.Key(TEXT("zone")).Int(Npc.Zone);
		W.Key(TEXT("location")).Int(Npc.Location);
		W.Key(TEXT("personality")).BeginObject();
		TArray<FName> Axes;
		Npc.Personality.GetKeys(Axes);
		Axes.Sort(NameOrder);
		for (const FName Axis : Axes)
		{
			W.Key(*Axis.ToString()).Int(Npc.Personality.FindRef(Axis));
		}
		W.EndObject();
		W.Key(TEXT("attitude")).Int(Npc.Attitude);
		W.Key(TEXT("coin")).Int(Npc.Coin);
		W.Key(TEXT("rumours")).Int(Npc.Rumours);
		W.Key(TEXT("knowsSecrets")).Bool(Npc.bKnowsSecrets);
		W.Key(TEXT("services")).Names(Npc.Services);
		W.Key(TEXT("roomPrice")).Int(Npc.RoomPrice);
		W.Key(TEXT("healPrice")).Int(Npc.HealPrice);
		W.Key(TEXT("fight")).Name(Npc.Fight);
		W.Key(TEXT("dialogue")).Name(Npc.Dialogue);
		W.Key(TEXT("guardsSecret")).Bool(Npc.bGuardsSecret);
		W.Key(TEXT("exposedFlag")).Name(Npc.ExposedFlag);
		W.Key(TEXT("tags")).Names(Npc.Tags);
		W.Key(TEXT("home")).Name(Npc.HomeLocation);
		W.Key(TEXT("met")).Bool(Npc.bMet);
		W.Key(TEXT("personalityKnown")).Bool(Npc.bPersonalityKnown);
		W.Key(TEXT("memory")).Names(Npc.Memory);
		W.Key(TEXT("verbsUsed")).Names(Npc.VerbsUsed);
		W.Key(TEXT("verbDay")).BeginObject();
		TArray<FName> Verbs;
		Npc.VerbDay.GetKeys(Verbs);
		Verbs.Sort(NameOrder);
		for (const FName Verb : Verbs)
		{
			W.Key(*Verb.ToString()).Int(Npc.VerbDay.FindRef(Verb));
		}
		W.EndObject();
		W.Key(TEXT("optionsUsed")).Strs(Npc.OptionsUsed);
		W.EndObject();
	}

	FSimNpc ReadNpc(const FJsonObject& Obj)
	{
		FSimNpc Npc;
		Npc.Id = FSaveReader::Name(Obj, TEXT("id"));
		Npc.Name = FSaveReader::Str(Obj, TEXT("name"));
		Npc.Role = FSaveReader::Str(Obj, TEXT("role"));
		Npc.Archetype = FSaveReader::Name(Obj, TEXT("archetype"));
		Npc.bNamed = FSaveReader::Bool(Obj, TEXT("named"));
		Npc.Zone = FSaveReader::Int(Obj, TEXT("zone"), INDEX_NONE);
		Npc.Location = FSaveReader::Int(Obj, TEXT("location"), INDEX_NONE);
		if (const FJsonObject* Traits = FSaveReader::Object(Obj, TEXT("personality")))
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Field : Traits->Values)
			{
				double Value = 0.0;
				if (Field.Value.IsValid() && Field.Value->TryGetNumber(Value))
				{
					Npc.Personality.Add(FName(*Field.Key), static_cast<int32>(FMath::RoundToDouble(Value)));
				}
			}
		}
		Npc.Attitude = FSaveReader::Int(Obj, TEXT("attitude"));
		Npc.Coin = FSaveReader::Int(Obj, TEXT("coin"));
		Npc.Rumours = FSaveReader::Int(Obj, TEXT("rumours"));
		Npc.bKnowsSecrets = FSaveReader::Bool(Obj, TEXT("knowsSecrets"));
		Npc.Services = FSaveReader::Names(Obj, TEXT("services"));
		Npc.RoomPrice = FSaveReader::Int(Obj, TEXT("roomPrice"));
		Npc.HealPrice = FSaveReader::Int(Obj, TEXT("healPrice"));
		Npc.Fight = FSaveReader::Name(Obj, TEXT("fight"));
		Npc.Dialogue = FSaveReader::Name(Obj, TEXT("dialogue"));
		Npc.bGuardsSecret = FSaveReader::Bool(Obj, TEXT("guardsSecret"));
		Npc.ExposedFlag = FSaveReader::Name(Obj, TEXT("exposedFlag"));
		Npc.Tags = FSaveReader::Names(Obj, TEXT("tags"));
		Npc.HomeLocation = FSaveReader::Name(Obj, TEXT("home"));
		Npc.bMet = FSaveReader::Bool(Obj, TEXT("met"));
		Npc.bPersonalityKnown = FSaveReader::Bool(Obj, TEXT("personalityKnown"));
		Npc.Memory = FSaveReader::Names(Obj, TEXT("memory"));
		Npc.VerbsUsed = FSaveReader::Names(Obj, TEXT("verbsUsed"));
		if (const FJsonObject* Days = FSaveReader::Object(Obj, TEXT("verbDay")))
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Field : Days->Values)
			{
				double Value = 0.0;
				if (Field.Value.IsValid() && Field.Value->TryGetNumber(Value))
				{
					Npc.VerbDay.Add(FName(*Field.Key), static_cast<int32>(FMath::RoundToDouble(Value)));
				}
			}
		}
		Npc.OptionsUsed = FSaveReader::Strs(Obj, TEXT("optionsUsed"));
		return Npc;
	}

	void WriteZoneState(FSaveWriter& W, int32 ZoneIndex, const FSimZoneState& State)
	{
		W.BeginObject();
		W.Key(TEXT("zone")).Int(ZoneIndex);
		W.Key(TEXT("entered")).Bool(State.bEntered);
		W.Key(TEXT("secretsSpotted")).Ints(State.SecretsSpotted);
		W.Key(TEXT("secretsMissed")).Ints(State.SecretsMissed);
		W.Key(TEXT("locations")).BeginArray();
		for (const FSimLocationState& Place : State.Locations)
		{
			// Five flags in one number keeps a big area's list short: visited, event, perceived, searched, wander.
			W.Int((Place.bVisited ? 1 : 0) | (Place.bEventDone ? 2 : 0) | (Place.bPerceived ? 4 : 0) | (Place.bActiveSearched ? 8 : 0)
				| (Place.bWanderDone ? 16 : 0));
		}
		W.EndArray();
		W.Key(TEXT("dungeonFights")).Names(State.DungeonFights);
		W.Key(TEXT("dungeonRooms")).Strs(State.DungeonRooms);
		W.Key(TEXT("dungeonCleared")).Int(State.DungeonCleared);
		W.Key(TEXT("dungeonBuilt")).Bool(State.bDungeonBuilt);
		W.Key(TEXT("dungeonDone")).Bool(State.bDungeonDone);
		WriteIntVector(W, TEXT("lastCell"), State.LastCell);
		WritePos(W, TEXT("lastPos"), State.LastPos);
		W.Key(TEXT("linksFound")).Ints(State.LinksFound);
		W.Key(TEXT("linksRolled")).Ints(State.LinksRolled);
		W.Key(TEXT("linksSearched")).Ints(State.LinksSearched);
		W.EndObject();
	}

	FSimZoneState ReadZoneState(const FJsonObject& Obj)
	{
		FSimZoneState State;
		State.bEntered = FSaveReader::Bool(Obj, TEXT("entered"));
		State.SecretsSpotted = FSaveReader::Ints(Obj, TEXT("secretsSpotted"));
		State.SecretsMissed = FSaveReader::Ints(Obj, TEXT("secretsMissed"));
		for (const int32 Bits : FSaveReader::Ints(Obj, TEXT("locations")))
		{
			FSimLocationState& Place = State.Locations.AddDefaulted_GetRef();
			Place.bVisited = (Bits & 1) != 0;
			Place.bEventDone = (Bits & 2) != 0;
			Place.bPerceived = (Bits & 4) != 0;
			Place.bActiveSearched = (Bits & 8) != 0;
			Place.bWanderDone = (Bits & 16) != 0;
		}
		State.DungeonFights = FSaveReader::Names(Obj, TEXT("dungeonFights"));
		State.DungeonRooms = FSaveReader::Strs(Obj, TEXT("dungeonRooms"));
		State.DungeonCleared = FSaveReader::Int(Obj, TEXT("dungeonCleared"));
		State.bDungeonBuilt = FSaveReader::Bool(Obj, TEXT("dungeonBuilt"));
		State.bDungeonDone = FSaveReader::Bool(Obj, TEXT("dungeonDone"));
		State.LastCell = ReadIntVector(Obj, TEXT("lastCell"));
		State.LastPos = ReadPos(Obj, TEXT("lastPos"));
		State.LinksFound = FSaveReader::Ints(Obj, TEXT("linksFound"));
		State.LinksRolled = FSaveReader::Ints(Obj, TEXT("linksRolled"));
		State.LinksSearched = FSaveReader::Ints(Obj, TEXT("linksSearched"));
		return State;
	}

	void WriteHero(FSaveWriter& W, const FSimHeroState& Hero)
	{
		W.BeginObject();
		W.Key(TEXT("template")).Name(Hero.TemplateId);
		W.Key(TEXT("name")).Str(Hero.Name);
		W.Key(TEXT("resource")).Name(Hero.Resource);
		W.Key(TEXT("trait")).Name(Hero.Trait);
		W.Key(TEXT("baseMaxHP")).Int(Hero.BaseMaxHP);
		W.Key(TEXT("hp")).Int(Hero.HP);
		W.Key(TEXT("resourceMax")).Int(Hero.ResourceMax);
		W.Key(TEXT("resourceCurrent")).Int(Hero.ResourceCurrent);
		W.Key(TEXT("injuries")).Int(Hero.Injuries);
		W.Key(TEXT("timesDowned")).Int(Hero.TimesDowned);
		W.Key(TEXT("exhausted")).Names(Hero.Exhausted);
		W.Key(TEXT("dead")).Bool(Hero.bDead);
		W.Key(TEXT("personality")).BeginObject();
		TArray<FName> Axes;
		Hero.Personality.GetKeys(Axes);
		Axes.Sort(NameOrder);
		for (const FName Axis : Axes)
		{
			W.Key(*Axis.ToString()).Int(Hero.Personality.FindRef(Axis));
		}
		W.EndObject();
		W.Key(TEXT("background")).Name(Hero.Background);
		W.Key(TEXT("utilityDeck")).Names(Hero.UtilityDeck);
		W.Key(TEXT("utilityDraw")).Names(Hero.UtilityDraw);
		W.Key(TEXT("utilityHand")).Names(Hero.UtilityHand);
		W.Key(TEXT("utilityDiscard")).Names(Hero.UtilityDiscard);
		W.EndObject();
	}

	FSimHeroState ReadHero(const FJsonObject& Obj)
	{
		FSimHeroState Hero;
		Hero.TemplateId = FSaveReader::Name(Obj, TEXT("template"));
		Hero.Name = FSaveReader::Str(Obj, TEXT("name"));
		Hero.Resource = FSaveReader::Name(Obj, TEXT("resource"));
		Hero.Trait = FSaveReader::Name(Obj, TEXT("trait"));
		Hero.BaseMaxHP = FSaveReader::Int(Obj, TEXT("baseMaxHP"), 1);
		Hero.HP = FSaveReader::Int(Obj, TEXT("hp"), 1);
		Hero.ResourceMax = FSaveReader::Int(Obj, TEXT("resourceMax"));
		Hero.ResourceCurrent = FSaveReader::Int(Obj, TEXT("resourceCurrent"), -1);
		Hero.Injuries = FSaveReader::Int(Obj, TEXT("injuries"));
		Hero.TimesDowned = FSaveReader::Int(Obj, TEXT("timesDowned"));
		Hero.Exhausted = FSaveReader::Names(Obj, TEXT("exhausted"));
		Hero.bDead = FSaveReader::Bool(Obj, TEXT("dead"));
		if (const FJsonObject* Traits = FSaveReader::Object(Obj, TEXT("personality")))
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Field : Traits->Values)
			{
				double Value = 0.0;
				if (Field.Value.IsValid() && Field.Value->TryGetNumber(Value))
				{
					Hero.Personality.Add(FName(*Field.Key), static_cast<int32>(FMath::RoundToDouble(Value)));
				}
			}
		}
		Hero.Background = FSaveReader::Name(Obj, TEXT("background"));
		Hero.UtilityDeck = FSaveReader::Names(Obj, TEXT("utilityDeck"));
		Hero.UtilityDraw = FSaveReader::Names(Obj, TEXT("utilityDraw"));
		Hero.UtilityHand = FSaveReader::Names(Obj, TEXT("utilityHand"));
		Hero.UtilityDiscard = FSaveReader::Names(Obj, TEXT("utilityDiscard"));
		return Hero;
	}

	void WriteParty(FSaveWriter& W, const FSimPartyState& Party)
	{
		W.Key(TEXT("party")).BeginObject();
		W.Key(TEXT("day")).Int(Party.Day);
		W.Key(TEXT("shortRestsToday")).Int(Party.ShortRestsToday);
		W.Key(TEXT("supplies")).Int(Party.Supplies);
		W.Key(TEXT("seed")).U64(Party.Seed);
		WriteRng(W, TEXT("utilityRng"), Party.UtilityRng);
		WriteRng(W, TEXT("recoveryRng"), Party.RecoveryRng);
		W.Key(TEXT("heroes")).BeginArray();
		for (const FSimHeroState& Hero : Party.Heroes)
		{
			WriteHero(W, Hero);
		}
		W.EndArray();
		W.EndObject();
	}

	void ReadParty(FSaveReader& R, const FJsonObject& Obj, FSimPartyState& Out)
	{
		Out = FSimPartyState();
		Out.Day = FSaveReader::Int(Obj, TEXT("day"), 1);
		Out.ShortRestsToday = FSaveReader::Int(Obj, TEXT("shortRestsToday"));
		Out.Supplies = FSaveReader::Int(Obj, TEXT("supplies"));
		R.U64(Obj, TEXT("seed"), Out.Seed);
		ReadRng(R, Obj, TEXT("utilityRng"), Out.UtilityRng);
		ReadRng(R, Obj, TEXT("recoveryRng"), Out.RecoveryRng);
		if (const TArray<TSharedPtr<FJsonValue>>* Heroes = FSaveReader::Array(Obj, TEXT("heroes")))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Heroes)
			{
				if (const FJsonObject* Hero = FSaveReader::AsObject(Value))
				{
					Out.Heroes.Add(ReadHero(*Hero));
				}
			}
		}
	}

	/** Enum values go out as their words (SimStory::ToString), so adding a value never shifts old saves. */
	template <typename EnumType>
	bool EnumFromWord(const FString& Word, EnumType& Out)
	{
		for (int32 Index = 0; Index < static_cast<int32>(EnumType::Count); ++Index)
		{
			if (Word == SimStory::ToString(static_cast<EnumType>(Index)))
			{
				Out = static_cast<EnumType>(Index);
				return true;
			}
		}
		return false;
	}

	void WriteReward(FSaveWriter& W, const FSimRewardSpec& Reward)
	{
		W.BeginObject();
		W.Key(TEXT("coin")).Int(Reward.Coin);
		W.Key(TEXT("pick")).Int(Reward.Pick);
		W.Key(TEXT("packs")).Int(Reward.Packs);
		W.Key(TEXT("band")).Name(Reward.Band);
		W.Key(TEXT("card")).Name(Reward.Card);
		W.Key(TEXT("gear")).Name(Reward.Gear);
		W.Key(TEXT("rank")).Bool(Reward.bRank);
		W.EndObject();
	}

	FSimRewardSpec ReadReward(const FJsonObject& Obj)
	{
		FSimRewardSpec Reward;
		Reward.Coin = FSaveReader::Int(Obj, TEXT("coin"));
		Reward.Pick = FSaveReader::Int(Obj, TEXT("pick"));
		Reward.Packs = FSaveReader::Int(Obj, TEXT("packs"));
		Reward.Band = FSaveReader::Name(Obj, TEXT("band"));
		Reward.Card = FSaveReader::Name(Obj, TEXT("card"));
		Reward.Gear = FSaveReader::Name(Obj, TEXT("gear"));
		Reward.bRank = FSaveReader::Bool(Obj, TEXT("rank"));
		return Reward;
	}

	/** Quests, clues, the typed history and the rewards waiting (SimStory). */
	void WriteStory(FSaveWriter& W, const FSimStory& Story)
	{
		W.Key(TEXT("story")).BeginObject();
		W.Key(TEXT("quests")).BeginArray();
		for (const FSimQuestState& Quest : Story.Quests)
		{
			W.BeginObject();
			W.Key(TEXT("quest")).Name(Quest.Quest);
			W.Key(TEXT("status")).Str(SimStory::ToString(Quest.Status));
			W.Key(TEXT("step")).Name(Quest.Step);
			W.Key(TEXT("progress")).Ints(Quest.Progress);
			W.Key(TEXT("bindings")).BeginObject();
			TArray<FName> Roles;
			Quest.Bindings.GetKeys(Roles);
			Roles.Sort(NameOrder);
			for (const FName Role : Roles)
			{
				W.Key(*Role.ToString()).Int(Quest.Bindings.FindRef(Role));
			}
			W.EndObject();
			W.Key(TEXT("dayOffered")).Int(Quest.DayOffered);
			W.Key(TEXT("dayStarted")).Int(Quest.DayStarted);
			W.Key(TEXT("deadlineDay")).Int(Quest.DeadlineDay);
			W.Key(TEXT("dayEnded")).Int(Quest.DayEnded);
			W.Key(TEXT("outcome")).Name(Quest.Outcome);
			W.EndObject();
		}
		W.EndArray();
		W.Key(TEXT("clues")).Names(Story.Clues);
		W.Key(TEXT("conclusionClues")).BeginObject();
		TArray<FName> Conclusions;
		Story.ConclusionClues.GetKeys(Conclusions);
		Conclusions.Sort(NameOrder);
		for (const FName Conclusion : Conclusions)
		{
			W.Key(*Conclusion.ToString()).Int(Story.ConclusionClues.FindRef(Conclusion));
		}
		W.EndObject();
		W.Key(TEXT("events")).BeginArray();
		for (const FSimStoryEvent& Event : Story.Events)
		{
			W.BeginObject();
			W.Key(TEXT("type")).Str(SimStory::ToString(Event.Type));
			W.Key(TEXT("day")).Int(Event.Day);
			W.Key(TEXT("hour")).Num(Event.Hour);
			W.Key(TEXT("zone")).Int(Event.Zone);
			W.Key(TEXT("heroes")).Strs(Event.Heroes);
			W.Key(TEXT("npc")).Int(Event.Npc);
			W.Key(TEXT("unit")).Name(Event.Unit);
			W.Key(TEXT("quest")).Name(Event.Quest);
			W.Key(TEXT("value")).Int(Event.Value);
			W.Key(TEXT("text")).Str(Event.Text);
			W.EndObject();
		}
		W.EndArray();
		W.Key(TEXT("rewards")).BeginArray();
		for (const FSimRewardGrant& Grant : Story.Rewards)
		{
			W.BeginObject();
			W.Key(TEXT("reward"));
			WriteReward(W, Grant.Reward);
			W.Key(TEXT("quest")).Name(Grant.Quest);
			W.Key(TEXT("why")).Str(Grant.Why);
			W.Key(TEXT("day")).Int(Grant.Day);
			W.EndObject();
		}
		W.EndArray();
		// Story step 2: reputation, threat clocks, hooks, what portents did to zones, and the faction-turn dice.
		const auto WriteIntMap = [&W](const TCHAR* Key, const TMap<FName, int32>& Map)
		{
			W.Key(Key).BeginObject();
			TArray<FName> Keys;
			Map.GetKeys(Keys);
			Keys.Sort(NameOrder);
			for (const FName Each : Keys)
			{
				W.Key(*Each.ToString()).Int(Map.FindRef(Each));
			}
			W.EndObject();
		};
		WriteIntMap(TEXT("reputation"), Story.Reputation);
		WriteIntMap(TEXT("hooks"), Story.Hooks);
		W.Key(TEXT("clocks")).BeginArray();
		for (const FSimClockState& Clock : Story.Clocks)
		{
			W.BeginObject();
			W.Key(TEXT("clock")).Name(Clock.Clock);
			W.Key(TEXT("filled")).Int(Clock.Filled);
			W.Key(TEXT("revealed")).Bool(Clock.bRevealed);
			W.Key(TEXT("portentsFired")).Ints(Clock.PortentsFired);
			W.Key(TEXT("doom")).Bool(Clock.bDoom);
			W.Key(TEXT("stopped")).Bool(Clock.bStopped);
			W.Key(TEXT("restsSinceTick")).Int(Clock.RestsSinceTick);
			WriteIntMap(TEXT("bindings"), Clock.Bindings);
			W.EndObject();
		}
		W.EndArray();
		W.Key(TEXT("zoneChanges")).BeginArray();
		for (const FSimZoneChange& Change : Story.ZoneChanges)
		{
			W.BeginObject();
			W.Key(TEXT("zone")).Int(Change.Zone);
			W.Key(TEXT("kind")).Str(SimStory::ToString(Change.Kind));
			W.Key(TEXT("name")).Name(Change.Name);
			W.Key(TEXT("amount")).Int(Change.Amount);
			W.EndObject();
		}
		W.EndArray();
		WriteRng(W, TEXT("turnRng"), Story.Rng);
		W.Key(TEXT("ending")).BeginObject();
		W.Key(TEXT("kind")).Str(SimStory::ToString(Story.Ending));
		W.Key(TEXT("day")).Int(Story.EndingDay);
		W.Key(TEXT("epilogue")).Str(Story.Epilogue);
		W.Key(TEXT("pending")).Bool(Story.bEpiloguePending);
		W.Key(TEXT("continued")).Bool(Story.bContinued);
		W.EndObject();
		// Personal hooks: who holds each now, and the lines of those that closed.
		W.Key(TEXT("hookOwners")).BeginArray();
		for (const FSimHookOwner& Owner : Story.HookOwners)
		{
			W.BeginObject();
			W.Key(TEXT("quest")).Name(Owner.Quest);
			W.Key(TEXT("hero")).Name(Owner.Hero);
			W.Key(TEXT("name")).Str(Owner.Name);
			W.Key(TEXT("closed")).Bool(Owner.bClosed);
			W.EndObject();
		}
		W.EndArray();
		W.Key(TEXT("hookEpilogues")).Strs(Story.HookEpilogues);
		W.EndObject();
	}

	void ReadStory(FSaveReader& R, const FJsonObject& Obj, FSimStory& Out)
	{
		Out = FSimStory();
		if (const TArray<TSharedPtr<FJsonValue>>* Quests = FSaveReader::Array(Obj, TEXT("quests")))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Quests)
			{
				const FJsonObject* Quest = FSaveReader::AsObject(Value);
				if (!Quest)
				{
					continue;
				}
				FSimQuestState& State = Out.Quests.AddDefaulted_GetRef();
				State.Quest = FSaveReader::Name(*Quest, TEXT("quest"));
				if (!EnumFromWord(FSaveReader::Str(*Quest, TEXT("status")), State.Status))
				{
					R.Error(FString::Printf(TEXT("quest %s has an unknown status"), *State.Quest.ToString()));
				}
				State.Step = FSaveReader::Name(*Quest, TEXT("step"));
				State.Progress = FSaveReader::Ints(*Quest, TEXT("progress"));
				if (const FJsonObject* Bindings = FSaveReader::Object(*Quest, TEXT("bindings")))
				{
					for (const TPair<FString, TSharedPtr<FJsonValue>>& Field : Bindings->Values)
					{
						double Bound = 0.0;
						if (Field.Value.IsValid() && Field.Value->TryGetNumber(Bound))
						{
							State.Bindings.Add(FName(*Field.Key), static_cast<int32>(FMath::RoundToDouble(Bound)));
						}
					}
				}
				State.DayOffered = FSaveReader::Int(*Quest, TEXT("dayOffered"));
				State.DayStarted = FSaveReader::Int(*Quest, TEXT("dayStarted"));
				State.DeadlineDay = FSaveReader::Int(*Quest, TEXT("deadlineDay"));
				State.DayEnded = FSaveReader::Int(*Quest, TEXT("dayEnded"));
				State.Outcome = FSaveReader::Name(*Quest, TEXT("outcome"));
			}
		}
		Out.Clues = FSaveReader::Names(Obj, TEXT("clues"));
		if (const FJsonObject* Conclusions = FSaveReader::Object(Obj, TEXT("conclusionClues")))
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Field : Conclusions->Values)
			{
				double Count = 0.0;
				if (Field.Value.IsValid() && Field.Value->TryGetNumber(Count))
				{
					Out.ConclusionClues.Add(FName(*Field.Key), static_cast<int32>(FMath::RoundToDouble(Count)));
				}
			}
		}
		if (const TArray<TSharedPtr<FJsonValue>>* Events = FSaveReader::Array(Obj, TEXT("events")))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Events)
			{
				const FJsonObject* Event = FSaveReader::AsObject(Value);
				if (!Event)
				{
					continue;
				}
				FSimStoryEvent Read;
				if (!EnumFromWord(FSaveReader::Str(*Event, TEXT("type")), Read.Type))
				{
					// A kind this build doesn't know (a newer save, or one that was dropped): skip it, keep the rest.
					continue;
				}
				Read.Day = FSaveReader::Int(*Event, TEXT("day"), 1);
				Read.Hour = FSaveReader::Num(*Event, TEXT("hour"));
				Read.Zone = FSaveReader::Int(*Event, TEXT("zone"), INDEX_NONE);
				Read.Heroes = FSaveReader::Strs(*Event, TEXT("heroes"));
				Read.Npc = FSaveReader::Int(*Event, TEXT("npc"), INDEX_NONE);
				Read.Unit = FSaveReader::Name(*Event, TEXT("unit"));
				Read.Quest = FSaveReader::Name(*Event, TEXT("quest"));
				Read.Value = FSaveReader::Int(*Event, TEXT("value"));
				Read.Text = FSaveReader::Str(*Event, TEXT("text"));
				Out.Events.Add(Read);
			}
		}
		if (const TArray<TSharedPtr<FJsonValue>>* Rewards = FSaveReader::Array(Obj, TEXT("rewards")))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Rewards)
			{
				const FJsonObject* Grant = FSaveReader::AsObject(Value);
				if (!Grant)
				{
					continue;
				}
				FSimRewardGrant& Out2 = Out.Rewards.AddDefaulted_GetRef();
				if (const FJsonObject* Reward = FSaveReader::Object(*Grant, TEXT("reward")))
				{
					Out2.Reward = ReadReward(*Reward);
				}
				Out2.Quest = FSaveReader::Name(*Grant, TEXT("quest"));
				Out2.Why = FSaveReader::Str(*Grant, TEXT("why"));
				Out2.Day = FSaveReader::Int(*Grant, TEXT("day"), 1);
			}
		}
		const auto ReadIntMap = [](const FJsonObject& Parent, const TCHAR* Key, TMap<FName, int32>& OutMap)
		{
			if (const FJsonObject* Map = FSaveReader::Object(Parent, Key))
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& Field : Map->Values)
				{
					double Number = 0.0;
					if (Field.Value.IsValid() && Field.Value->TryGetNumber(Number))
					{
						OutMap.Add(FName(*Field.Key), static_cast<int32>(FMath::RoundToDouble(Number)));
					}
				}
			}
		};
		ReadIntMap(Obj, TEXT("reputation"), Out.Reputation);
		ReadIntMap(Obj, TEXT("hooks"), Out.Hooks);
		if (const TArray<TSharedPtr<FJsonValue>>* Clocks = FSaveReader::Array(Obj, TEXT("clocks")))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Clocks)
			{
				const FJsonObject* Clock = FSaveReader::AsObject(Value);
				if (!Clock)
				{
					continue;
				}
				FSimClockState& State = Out.Clocks.AddDefaulted_GetRef();
				State.Clock = FSaveReader::Name(*Clock, TEXT("clock"));
				State.Filled = FSaveReader::Int(*Clock, TEXT("filled"));
				State.bRevealed = FSaveReader::Bool(*Clock, TEXT("revealed"));
				State.PortentsFired = FSaveReader::Ints(*Clock, TEXT("portentsFired"));
				State.bDoom = FSaveReader::Bool(*Clock, TEXT("doom"));
				State.bStopped = FSaveReader::Bool(*Clock, TEXT("stopped"));
				State.RestsSinceTick = FSaveReader::Int(*Clock, TEXT("restsSinceTick"));
				ReadIntMap(*Clock, TEXT("bindings"), State.Bindings);
			}
		}
		if (const TArray<TSharedPtr<FJsonValue>>* Changes = FSaveReader::Array(Obj, TEXT("zoneChanges")))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Changes)
			{
				const FJsonObject* Change = FSaveReader::AsObject(Value);
				FSimZoneChange Read;
				if (!Change || !EnumFromWord(FSaveReader::Str(*Change, TEXT("kind")), Read.Kind))
				{
					R.Error(TEXT("a zone change of an unknown kind"));
					continue;
				}
				Read.Zone = FSaveReader::Int(*Change, TEXT("zone"), INDEX_NONE);
				Read.Name = FSaveReader::Name(*Change, TEXT("name"));
				Read.Amount = FSaveReader::Int(*Change, TEXT("amount"));
				Out.ZoneChanges.Add(Read);
			}
		}
		// Saves from before story step 2 have no turn dice: keep the ones the fresh start seeded.
		if (FSaveReader::Object(Obj, TEXT("turnRng")))
		{
			ReadRng(R, Obj, TEXT("turnRng"), Out.Rng);
		}
		// Saves from before the campaign's end existed have none: the story is still running.
		if (const FJsonObject* Ending = FSaveReader::Object(Obj, TEXT("ending")))
		{
			if (!EnumFromWord(FSaveReader::Str(*Ending, TEXT("kind")), Out.Ending))
			{
				R.Error(TEXT("an unknown campaign ending"));
			}
			Out.EndingDay = FSaveReader::Int(*Ending, TEXT("day"));
			Out.Epilogue = FSaveReader::Str(*Ending, TEXT("epilogue"));
			Out.bEpiloguePending = FSaveReader::Bool(*Ending, TEXT("pending"));
			Out.bContinued = FSaveReader::Bool(*Ending, TEXT("continued"));
		}
		if (const TArray<TSharedPtr<FJsonValue>>* Owners = FSaveReader::Array(Obj, TEXT("hookOwners")))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Owners)
			{
				if (const FJsonObject* Owner = FSaveReader::AsObject(Value))
				{
					Out.HookOwners.Add({ FSaveReader::Name(*Owner, TEXT("quest")), FSaveReader::Name(*Owner, TEXT("hero")), FSaveReader::Str(*Owner, TEXT("name")),
						FSaveReader::Bool(*Owner, TEXT("closed")) });
				}
			}
		}
		Out.HookEpilogues = FSaveReader::Strs(Obj, TEXT("hookEpilogues"));
	}

	FString ZoneNameOf(const FSimWorldCampaign& Campaign, int32 Zone)
	{
		return Campaign.World.Zones.IsValidIndex(Zone) ? Campaign.World.Zones[Zone].Name : FString();
	}
}

// ---------------------------------------------------------------- Profile

bool FSimProfile::Unlock(FName Id)
{
	if (Id.IsNone() || Unlocks.Contains(Id))
	{
		return false;
	}
	Unlocks.Add(Id);
	return true;
}

FSimCampaignRecord* FSimProfile::FindRecord(const FString& Id)
{
	return History.FindByPredicate([&Id](const FSimCampaignRecord& Record) { return Record.Id == Id; });
}

const FSimCampaignRecord* FSimProfile::FindRecord(const FString& Id) const
{
	return History.FindByPredicate([&Id](const FSimCampaignRecord& Record) { return Record.Id == Id; });
}

FSimSavedParty* FSimProfile::FindParty(const FString& Id)
{
	return Parties.FindByPredicate([&Id](const FSimSavedParty& Party) { return Party.Id == Id; });
}

const FSimSavedParty* FSimProfile::FindParty(const FString& Id) const
{
	return Parties.FindByPredicate([&Id](const FSimSavedParty& Party) { return Party.Id == Id; });
}

void FSimProfile::SetParty(const FSimSavedParty& Party)
{
	if (FSimSavedParty* Found = FindParty(Party.Id))
	{
		*Found = Party;
	}
	else
	{
		Parties.Add(Party);
	}
}

void FSimProfile::SetRecord(const FSimCampaignRecord& Record)
{
	if (FSimCampaignRecord* Found = FindRecord(Record.Id))
	{
		*Found = Record;
	}
	else
	{
		History.Add(Record);
	}
}

// ---------------------------------------------------------------- SimSave

namespace SimSave
{
	const TCHAR* ToString(ESimCampaignOutcome Outcome)
	{
		switch (Outcome)
		{
		case ESimCampaignOutcome::Ongoing: return TEXT("ongoing");
		case ESimCampaignOutcome::Won: return TEXT("won");
		case ESimCampaignOutcome::Wiped: return TEXT("wiped");
		case ESimCampaignOutcome::Doomed: return TEXT("doomed");
		case ESimCampaignOutcome::Abandoned: return TEXT("abandoned");
		default: return TEXT("ongoing");
		}
	}

	static ESimCampaignOutcome OutcomeFrom(const FString& Text)
	{
		for (int32 Index = 0; Index <= static_cast<int32>(ESimCampaignOutcome::Abandoned); ++Index)
		{
			const ESimCampaignOutcome Outcome = static_cast<ESimCampaignOutcome>(Index);
			if (Text == ToString(Outcome))
			{
				return Outcome;
			}
		}
		return ESimCampaignOutcome::Ongoing;
	}

	uint32 WorldFingerprint(const FSimWorldCampaign& Campaign)
	{
		uint32 Crc = 0;
		for (const FSimWorldZone& Zone : Campaign.World.Zones)
		{
			// The danger the world was made with: portents' changes are saved (and put back) apart from it.
			const int32 Danger = Zone.Danger - Campaign.Story.DangerShift(Zone.Index);
			Crc = FCrc::StrCrc32(*FString::Printf(TEXT("%s|%s|%d|%d"), *Zone.Name, *Zone.Kind.ToString(), Danger, Zone.bSecret ? 1 : 0), Crc);
		}
		for (const FSimWorldRoute& Route : Campaign.World.Routes)
		{
			Crc = FCrc::StrCrc32(*FString::Printf(TEXT("%d-%d"), Route.A, Route.B), Crc);
		}
		return Crc;
	}

	bool WriteCampaign(const FSimWorldCampaign& Campaign, const FSimPartyState* Party, int32 PartyLevel, FString& OutJson, FString& OutError)
	{
		if (!Campaign.CanSave(OutError))
		{
			return false;
		}
		FSaveWriter W;
		W.BeginObject();
		W.Key(TEXT("format")).Str(CampaignFormat);
		W.Key(TEXT("version")).Int(CampaignVersion);
		W.Key(TEXT("seed")).U64(Campaign.CampaignSeed);
		W.Key(TEXT("walkable")).Bool(Campaign.IsWalkable());
		W.Key(TEXT("world")).U64(WorldFingerprint(Campaign));
		W.Key(TEXT("zoneCount")).Int(Campaign.World.Zones.Num());
		if (Campaign.StoryRules.SagaSeed != 0)
		{
			// A generated campaign: the bible is generated again from its seed on load (like the world), and must come out the same.
			W.Key(TEXT("saga")).BeginObject();
			W.Key(TEXT("seed")).U64(Campaign.StoryRules.SagaSeed);
			W.Key(TEXT("spine")).Str(Campaign.StoryRules.SagaSpine.ToString());
			W.Key(TEXT("fingerprint")).U64(SimSaga::Fingerprint(Campaign.StoryRules, Campaign.NpcRules));
			W.Key(TEXT("ledger")).Str(Campaign.StoryRules.SagaLedger);
			W.Key(TEXT("heroes")).BeginArray();
			for (const FSimHookHero& Hero : Campaign.StoryRules.SagaHeroes)
			{
				W.BeginObject();
				W.Key(TEXT("hero")).Name(Hero.Hero);
				W.Key(TEXT("name")).Str(Hero.Name);
				W.Key(TEXT("background")).Name(Hero.Background);
				W.Key(TEXT("tags")).Names(Hero.Tags);
				W.EndObject();
			}
			W.EndArray();
			W.EndObject();
		}
		W.Key(TEXT("partyLevel")).Int(PartyLevel);
		// The level the world's danger follows (FSimWorldCampaign::DangerPartyLevel; the game keeps it with the party's).
		W.Key(TEXT("dangerLevel")).Int(Campaign.DangerPartyLevel);
		W.Key(TEXT("zoneName")).Str(ZoneNameOf(Campaign, Campaign.Zone));

		W.Key(TEXT("phase")).Int(static_cast<int32>(Campaign.Phase));
		W.Key(TEXT("zone")).Int(Campaign.Zone);
		W.Key(TEXT("location")).Int(Campaign.Location);
		W.Key(TEXT("cameFrom")).Int(Campaign.CameFrom);
		W.Key(TEXT("journeyPaused")).Bool(Campaign.bJourneyPaused);
		W.Key(TEXT("plan")).BeginObject();
		W.Key(TEXT("path")).Ints(Campaign.Plan.Path);
		W.Key(TEXT("leg")).Int(Campaign.Plan.Leg);
		W.Key(TEXT("legHoursDone")).Num(Campaign.Plan.LegHoursDone);
		W.EndObject();
		W.Key(TEXT("pending")).BeginObject();
		W.Key(TEXT("fight")).Name(Campaign.PendingFight);
		W.Key(TEXT("source")).Int(static_cast<int32>(Campaign.PendingSource));
		W.Key(TEXT("text")).Str(Campaign.PendingText);
		W.Key(TEXT("npc")).Int(Campaign.PendingNpc);
		W.EndObject();
		W.Key(TEXT("clock")).BeginObject();
		W.Key(TEXT("day")).Int(Campaign.Clock.Day);
		W.Key(TEXT("hour")).Num(Campaign.Clock.Hour);
		W.EndObject();
		W.Key(TEXT("knowledge")).BeginObject();
		W.Key(TEXT("zones")).BeginArray();
		for (const ESimZoneKnowledge Known : Campaign.Knowledge.Zones)
		{
			W.Int(static_cast<int32>(Known));
		}
		W.EndArray();
		W.Key(TEXT("routes")).BeginArray();
		for (const bool bKnown : Campaign.Knowledge.Routes)
		{
			W.Int(bKnown ? 1 : 0);
		}
		W.EndArray();
		W.EndObject();
		W.Key(TEXT("rng")).BeginObject();
		WriteRng(W, TEXT("travel"), Campaign.TravelRng);
		WriteRng(W, TEXT("area"), Campaign.AreaRng);
		WriteRng(W, TEXT("rest"), Campaign.RestRng);
		W.EndObject();
		W.Key(TEXT("coin")).Int(Campaign.Coin);
		W.Key(TEXT("flags")).Names(Campaign.StoryFlags);
		W.Key(TEXT("talk")).BeginObject();
		W.Key(TEXT("npc")).Int(Campaign.TalkNpc);
		W.Key(TEXT("node")).Name(Campaign.TalkNode);
		W.EndObject();
		W.Key(TEXT("searchMode")).Bool(Campaign.bSearchMode);
		W.Key(TEXT("senses")).BeginObject();
		TArray<FName> Skills;
		Campaign.Senses.Skills.GetKeys(Skills);
		Skills.Sort(NameOrder);
		for (const FName Skill : Skills)
		{
			const FSimSense& Sense = Campaign.Senses.Skills.FindChecked(Skill);
			W.Key(*Skill.ToString()).BeginObject();
			W.Key(TEXT("hero")).Int(Sense.Hero);
			W.Key(TEXT("name")).Str(Sense.Name);
			W.Key(TEXT("modifier")).Int(Sense.Modifier);
			W.EndObject();
		}
		W.EndObject();
		WriteIntVector(W, TEXT("partyCell"), Campaign.PartyCell);
		WritePos(W, TEXT("partyPos"), Campaign.PartyPos);

		// Areas built so far, in the order they were built: list mode builds them as the party gets there.
		TArray<int32> Built;
		Campaign.Areas.GetKeys(Built);
		Built.Sort();
		W.Key(TEXT("areas")).Ints(Built);
		// The level each built area is at (zones' danger moves with the campaign; an area is rescaled when the party comes in).
		TArray<int32> BuiltLevels;
		for (const int32 ZoneIndex : Built)
		{
			BuiltLevels.Add(Campaign.Areas[ZoneIndex].Level);
		}
		W.Key(TEXT("areaLevels")).Ints(BuiltLevels);

		TArray<int32> StateZones;
		Campaign.ZoneStates.GetKeys(StateZones);
		StateZones.Sort();
		W.Key(TEXT("zoneStates")).BeginArray();
		for (const int32 ZoneIndex : StateZones)
		{
			WriteZoneState(W, ZoneIndex, Campaign.ZoneStates.FindChecked(ZoneIndex));
		}
		W.EndArray();

		W.Key(TEXT("npcs")).BeginArray();
		for (const FSimNpc& Npc : Campaign.Npcs)
		{
			WriteNpc(W, Npc);
		}
		W.EndArray();

		W.Key(TEXT("log")).BeginArray();
		for (const FSimWorldLogEntry& Entry : Campaign.Log)
		{
			W.BeginObject();
			W.Key(TEXT("day")).Int(Entry.Day);
			W.Key(TEXT("hour")).Num(Entry.Hour);
			W.Key(TEXT("zone")).Int(Entry.Zone);
			W.Key(TEXT("text")).Str(Entry.Text);
			if (Entry.bHidden)
			{
				W.Key(TEXT("hidden")).Bool(true);
			}
			W.EndObject();
		}
		W.EndArray();

		WriteStory(W, Campaign.Story);

		if (Party)
		{
			WriteParty(W, *Party);
		}
		W.EndObject();
		W.Text += TEXT('\n');
		OutJson = MoveTemp(W.Text);
		return true;
	}

	bool PeekCampaign(const FString& Json, FSimCampaignSaveInfo& OutInfo, TArray<FString>& OutErrors)
	{
		TSharedPtr<FJsonObject> Root;
		OutInfo = FSimCampaignSaveInfo();
		if (!ParseRoot(Json, CampaignFormat, CampaignVersion, Root, OutInfo.Version, OutErrors))
		{
			return false;
		}
		FSaveReader R(OutErrors);
		const int32 Before = OutErrors.Num();
		R.U64(*Root, TEXT("seed"), OutInfo.Seed);
		OutInfo.bWalkable = FSaveReader::Bool(*Root, TEXT("walkable"));
		OutInfo.PartyLevel = FMath::Max(1, FSaveReader::Int(*Root, TEXT("partyLevel"), 1));
		OutInfo.ZoneName = FSaveReader::Str(*Root, TEXT("zoneName"));
		if (const FJsonObject* Saga = FSaveReader::Object(*Root, TEXT("saga")))
		{
			R.U64(*Saga, TEXT("seed"), OutInfo.SagaSeed);
			const FString Spine = FSaveReader::Str(*Saga, TEXT("spine"));
			OutInfo.SagaSpine = Spine.IsEmpty() ? NAME_None : FName(*Spine);
			OutInfo.SagaLedger = FSaveReader::Str(*Saga, TEXT("ledger"));
			if (const TArray<TSharedPtr<FJsonValue>>* Heroes = FSaveReader::Array(*Saga, TEXT("heroes")))
			{
				for (const TSharedPtr<FJsonValue>& Value : *Heroes)
				{
					if (const FJsonObject* Hero = FSaveReader::AsObject(Value))
					{
						OutInfo.SagaHeroes.Add({ FSaveReader::Name(*Hero, TEXT("hero")), FSaveReader::Str(*Hero, TEXT("name")), FSaveReader::Name(*Hero, TEXT("background")),
							FSaveReader::Names(*Hero, TEXT("tags")) });
					}
				}
			}
		}
		if (const FJsonObject* Clock = FSaveReader::Object(*Root, TEXT("clock")))
		{
			OutInfo.Day = FSaveReader::Int(*Clock, TEXT("day"), 1);
			OutInfo.Hour = FSaveReader::Num(*Clock, TEXT("hour"), 8.0);
		}
		if (const FJsonObject* Party = FSaveReader::Object(*Root, TEXT("party")))
		{
			OutInfo.bHasParty = true;
			if (const TArray<TSharedPtr<FJsonValue>>* Heroes = FSaveReader::Array(*Party, TEXT("heroes")))
			{
				for (const TSharedPtr<FJsonValue>& Value : *Heroes)
				{
					const FJsonObject* Hero = FSaveReader::AsObject(Value);
					OutInfo.LivingHeroes += Hero && !FSaveReader::Bool(*Hero, TEXT("dead")) ? 1 : 0;
				}
			}
		}
		return OutErrors.Num() == Before;
	}

	bool ReadCampaign(const FString& Json, const FSimWorldRules& Rules, const FSimAreaRules& AreaRules, const FSimNpcRules& NpcRules,
		const FSimBuildingRules& Buildings, FSimWorldCampaign& OutCampaign, FSimPartyState& OutParty, FSimCampaignSaveInfo& OutInfo,
		TArray<FString>& OutErrors)
	{
		const int32 Before = OutErrors.Num();
		if (!PeekCampaign(Json, OutInfo, OutErrors))
		{
			return false;
		}
		if (OutInfo.bWalkable && !Buildings.IsLoaded())
		{
			OutErrors.Add(TEXT("The save has walkable zones, but no building rules were given to load it with"));
			return false;
		}
		TSharedPtr<FJsonObject> Root;
		int32 Version = 0;
		if (!ParseRoot(Json, CampaignFormat, CampaignVersion, Root, Version, OutErrors))
		{
			return false;
		}
		const FJsonObject& Obj = *Root;
		FSaveReader R(OutErrors);

		// The world, its areas and layouts, and the named NPCs come back from the seed.
		TArray<FString> StartErrors;
		const FSimBuildingRules NoBuildings;
		OutCampaign.SetPartyLevel(FSaveReader::Int(Obj, TEXT("dangerLevel"), OutInfo.PartyLevel));
		if (!OutCampaign.Start(Rules, AreaRules, NpcRules, OutInfo.bWalkable ? Buildings : NoBuildings, OutInfo.Seed, StartErrors))
		{
			OutErrors.Append(StartErrors);
			OutErrors.Add(TEXT("The saved world could not be built again"));
			return false;
		}
		OutCampaign.SetPartyLevel(FSaveReader::Int(Obj, TEXT("dangerLevel"), OutInfo.PartyLevel));
		uint64 Fingerprint = 0;
		R.U64(Obj, TEXT("world"), Fingerprint);
		if (OutCampaign.World.Zones.Num() != FSaveReader::Int(Obj, TEXT("zoneCount")) || static_cast<uint32>(Fingerprint) != WorldFingerprint(OutCampaign))
		{
			OutErrors.Add(TEXT("The world came out different from the saved one (world or area data changed since the save)"));
			return false;
		}
		// A generated campaign's story: the same bible, generated again from the same seed and library.
		{
			uint64 SagaPrint = 0;
			const FJsonObject* Saga = FSaveReader::Object(Obj, TEXT("saga"));
			if (Saga)
			{
				R.U64(*Saga, TEXT("fingerprint"), SagaPrint);
			}
			if (Saga && OutCampaign.StoryRules.SagaSeed != OutInfo.SagaSeed)
			{
				OutErrors.Add(FString::Printf(TEXT("The save is a generated campaign (story seed %llu): generate its bible again and apply it before loading"),
					static_cast<unsigned long long>(OutInfo.SagaSeed)));
				return false;
			}
			if (!Saga && OutCampaign.StoryRules.SagaSeed != 0)
			{
				OutErrors.Add(TEXT("The save has hand-written story content, but a generated campaign's rules were given to load it with"));
				return false;
			}
			if (Saga && static_cast<uint32>(SagaPrint) != SimSaga::Fingerprint(OutCampaign.StoryRules, OutCampaign.NpcRules))
			{
				OutErrors.Add(TEXT("The generated story came out different from the saved one (tropes.json or the generator changed since the save)"));
				return false;
			}
		}
		// List mode builds areas as the party gets to them: build the same ones (their NPCs are replaced just below).
		for (const int32 ZoneIndex : FSaveReader::Ints(Obj, TEXT("areas")))
		{
			TArray<FString> AreaErrors;
			if (!OutCampaign.World.Zones.IsValidIndex(ZoneIndex) || !OutCampaign.AreaOf(ZoneIndex, AreaErrors))
			{
				R.Error(FString::Printf(TEXT("area of zone %d could not be built"), ZoneIndex));
			}
		}
		// Each at the level it was at (older saves: the level it builds at now).
		{
			const TArray<int32> Areas = FSaveReader::Ints(Obj, TEXT("areas"));
			const TArray<int32> Levels = FSaveReader::Ints(Obj, TEXT("areaLevels"));
			for (int32 Index = 0; Index < Areas.Num() && Index < Levels.Num(); ++Index)
			{
				OutCampaign.SetAreaLevel(Areas[Index], Levels[Index]);
			}
		}

		// Now the saved state over it.
		const int32 PhaseValue = FSaveReader::Int(Obj, TEXT("phase"));
		OutCampaign.Phase = PhaseValue >= 0 && PhaseValue <= static_cast<int32>(ESimCampaignPhase::Over) ? static_cast<ESimCampaignPhase>(PhaseValue)
			: ESimCampaignPhase::InArea;
		OutCampaign.Zone = FSaveReader::Int(Obj, TEXT("zone"), OutCampaign.World.Start);
		OutCampaign.Location = FSaveReader::Int(Obj, TEXT("location"));
		OutCampaign.CameFrom = FSaveReader::Int(Obj, TEXT("cameFrom"), INDEX_NONE);
		OutCampaign.bJourneyPaused = FSaveReader::Bool(Obj, TEXT("journeyPaused"));
		OutCampaign.Plan = FSimTravelPlan();
		if (const FJsonObject* Plan = FSaveReader::Object(Obj, TEXT("plan")))
		{
			OutCampaign.Plan.Path = FSaveReader::Ints(*Plan, TEXT("path"));
			OutCampaign.Plan.Leg = FSaveReader::Int(*Plan, TEXT("leg"));
			OutCampaign.Plan.LegHoursDone = FSaveReader::Num(*Plan, TEXT("legHoursDone"));
		}
		OutCampaign.Chunk = FSimTravelChunk();
		if (const FJsonObject* Pending = FSaveReader::Object(Obj, TEXT("pending")))
		{
			OutCampaign.PendingFight = FSaveReader::Name(*Pending, TEXT("fight"));
			OutCampaign.PendingSource = static_cast<ESimFightSource>(FMath::Clamp(FSaveReader::Int(*Pending, TEXT("source")), 0,
				static_cast<int32>(ESimFightSource::Npc)));
			OutCampaign.PendingText = FSaveReader::Str(*Pending, TEXT("text"));
			OutCampaign.PendingNpc = FSaveReader::Int(*Pending, TEXT("npc"), INDEX_NONE);
		}
		if (const FJsonObject* Clock = FSaveReader::Object(Obj, TEXT("clock")))
		{
			OutCampaign.Clock.Day = FSaveReader::Int(*Clock, TEXT("day"), 1);
			OutCampaign.Clock.Hour = FSaveReader::Num(*Clock, TEXT("hour"), Rules.DayStartHour);
		}
		if (const FJsonObject* Knowledge = FSaveReader::Object(Obj, TEXT("knowledge")))
		{
			const TArray<int32> Zones = FSaveReader::Ints(*Knowledge, TEXT("zones"));
			const TArray<int32> Routes = FSaveReader::Ints(*Knowledge, TEXT("routes"));
			if (Zones.Num() != OutCampaign.World.Zones.Num() || Routes.Num() != OutCampaign.World.Routes.Num())
			{
				R.Error(TEXT("the party's map doesn't fit the world"));
			}
			else
			{
				for (int32 Index = 0; Index < Zones.Num(); ++Index)
				{
					OutCampaign.Knowledge.Zones[Index] = static_cast<ESimZoneKnowledge>(FMath::Clamp(Zones[Index], 0, static_cast<int32>(ESimZoneKnowledge::Visited)));
				}
				for (int32 Index = 0; Index < Routes.Num(); ++Index)
				{
					OutCampaign.Knowledge.Routes[Index] = Routes[Index] != 0;
				}
			}
		}
		if (const FJsonObject* Rng = FSaveReader::Object(Obj, TEXT("rng")))
		{
			ReadRng(R, *Rng, TEXT("travel"), OutCampaign.TravelRng);
			ReadRng(R, *Rng, TEXT("area"), OutCampaign.AreaRng);
			ReadRng(R, *Rng, TEXT("rest"), OutCampaign.RestRng);
		}
		else
		{
			R.Error(TEXT("the random streams are missing"));
		}
		OutCampaign.Coin = FSaveReader::Int(Obj, TEXT("coin"));
		OutCampaign.StoryFlags = FSaveReader::Names(Obj, TEXT("flags"));
		if (const FJsonObject* Talk = FSaveReader::Object(Obj, TEXT("talk")))
		{
			OutCampaign.TalkNpc = FSaveReader::Int(*Talk, TEXT("npc"), INDEX_NONE);
			OutCampaign.TalkNode = FSaveReader::Name(*Talk, TEXT("node"));
		}
		OutCampaign.bSearchMode = FSaveReader::Bool(Obj, TEXT("searchMode"));
		OutCampaign.Senses = FSimPartySenses();
		if (const FJsonObject* Senses = FSaveReader::Object(Obj, TEXT("senses")))
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Field : Senses->Values)
			{
				if (const FJsonObject* Sense = FSaveReader::AsObject(Field.Value))
				{
					FSimSense& Out = OutCampaign.Senses.Skills.Add(FName(*Field.Key));
					Out.Hero = FSaveReader::Int(*Sense, TEXT("hero"), INDEX_NONE);
					Out.Name = FSaveReader::Str(*Sense, TEXT("name"));
					Out.Modifier = FSaveReader::Int(*Sense, TEXT("modifier"));
				}
			}
		}
		OutCampaign.PartyCell = ReadIntVector(Obj, TEXT("partyCell"));
		OutCampaign.PartyPos = ReadPos(Obj, TEXT("partyPos"));

		OutCampaign.ZoneStates.Reset();
		if (const TArray<TSharedPtr<FJsonValue>>* States = FSaveReader::Array(Obj, TEXT("zoneStates")))
		{
			for (const TSharedPtr<FJsonValue>& Value : *States)
			{
				const FJsonObject* State = FSaveReader::AsObject(Value);
				const int32 ZoneIndex = State ? FSaveReader::Int(*State, TEXT("zone"), INDEX_NONE) : INDEX_NONE;
				if (!OutCampaign.World.Zones.IsValidIndex(ZoneIndex))
				{
					R.Error(TEXT("a zone state names no zone of this world"));
					continue;
				}
				OutCampaign.ZoneStates.Add(ZoneIndex, ReadZoneState(*State));
			}
		}

		// Every NPC as the party left them. In walkable mode they were made in the same order at the start (every zone is
		// laid out then), so the layouts' placements still point at the right people.
		const int32 StartNpcs = OutCampaign.Npcs.Num();
		OutCampaign.Npcs.Reset();
		if (const TArray<TSharedPtr<FJsonValue>>* Npcs = FSaveReader::Array(Obj, TEXT("npcs")))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Npcs)
			{
				if (const FJsonObject* Npc = FSaveReader::AsObject(Value))
				{
					OutCampaign.Npcs.Add(ReadNpc(*Npc));
				}
			}
		}
		if (OutInfo.bWalkable && OutCampaign.Npcs.Num() != StartNpcs)
		{
			R.Error(FString::Printf(TEXT("the save has %d NPCs but the world places %d"), OutCampaign.Npcs.Num(), StartNpcs));
		}

		OutCampaign.Log.Reset();
		if (const TArray<TSharedPtr<FJsonValue>>* Log = FSaveReader::Array(Obj, TEXT("log")))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Log)
			{
				if (const FJsonObject* Entry = FSaveReader::AsObject(Value))
				{
					FSimWorldLogEntry& Out = OutCampaign.Log.AddDefaulted_GetRef();
					Out.Day = FSaveReader::Int(*Entry, TEXT("day"), 1);
					Out.Hour = FSaveReader::Num(*Entry, TEXT("hour"));
					Out.Zone = FSaveReader::Int(*Entry, TEXT("zone"), INDEX_NONE);
					Out.Text = FSaveReader::Str(*Entry, TEXT("text"));
					Out.bHidden = FSaveReader::Bool(*Entry, TEXT("hidden"));
				}
			}
		}

		if (const FJsonObject* Story = FSaveReader::Object(Obj, TEXT("story")))
		{
			const FSimStory Fresh = OutCampaign.Story;
			ReadStory(R, *Story, OutCampaign.Story);
			// Saves from before story step 2 (or before a faction or clock was added to the data): those start as a new campaign would.
			if (!FSaveReader::Object(*Story, TEXT("turnRng")))
			{
				OutCampaign.Story.Rng = Fresh.Rng;
			}
			for (const TPair<FName, int32>& Pair : Fresh.Reputation)
			{
				if (!OutCampaign.Story.Reputation.Contains(Pair.Key))
				{
					OutCampaign.Story.Reputation.Add(Pair.Key, Pair.Value);
				}
			}
			for (const FSimClockState& Clock : Fresh.Clocks)
			{
				if (!OutCampaign.Story.FindClock(Clock.Clock))
				{
					OutCampaign.Story.Clocks.Add(Clock);
				}
			}
			// What portents did to zones' danger goes back onto the rebuilt world.
			for (FSimWorldZone& Zone : OutCampaign.World.Zones)
			{
				Zone.Danger += OutCampaign.Story.DangerShift(Zone.Index);
			}
			// A quest the save has but quests.json no longer does can't be played on: say so rather than fail later.
			for (const FSimQuestState& Quest : OutCampaign.Story.Quests)
			{
				if (!OutCampaign.StoryRules.FindQuest(Quest.Quest) && Quest.IsOpen())
				{
					R.Error(FString::Printf(TEXT("the save has quest %s under way, but quests.json has no such quest"), *Quest.Quest.ToString()));
				}
			}
		}

		OutCampaign.RestoreFoundLinks();

		OutParty = FSimPartyState();
		if (const FJsonObject* Party = FSaveReader::Object(Obj, TEXT("party")))
		{
			ReadParty(R, *Party, OutParty);
		}
		return OutErrors.Num() == Before;
	}

	FSimCampaignRecord MakeRecord(const FSimWorldCampaign& Campaign, const FSimPartyState* Party, int32 PartyLevel)
	{
		FSimCampaignRecord Record;
		Record.Seed = Campaign.CampaignSeed;
		Record.Id = FString::Printf(TEXT("%016llx"), static_cast<unsigned long long>(Campaign.CampaignSeed));
		Record.Days = Campaign.Clock.Day;
		for (const ESimZoneKnowledge Known : Campaign.Knowledge.Zones)
		{
			Record.ZonesVisited += Known == ESimZoneKnowledge::Visited ? 1 : 0;
		}
		if (Party)
		{
			for (const FSimHeroState& Hero : Party->Heroes)
			{
				FSimHeroRecord& Out = Record.Heroes.AddDefaulted_GetRef();
				Out.TemplateId = Hero.TemplateId;
				Out.Name = Hero.Name;
				Out.Level = PartyLevel;
				Out.bDied = Hero.bDead;
			}
		}
		// A kept vow is a win even if the party plays on (or falls later); the primary doom is a loss; any other end is a wipe.
		Record.Outcome = Campaign.Story.Ending == ESimCampaignEnding::Victory ? ESimCampaignOutcome::Won
			: Campaign.Story.Ending == ESimCampaignEnding::Doom && Campaign.Phase == ESimCampaignPhase::Over ? ESimCampaignOutcome::Doomed
			: Campaign.Phase == ESimCampaignPhase::Over ? ESimCampaignOutcome::Wiped : ESimCampaignOutcome::Ongoing;
		// From the typed history: the fights won, and the deeds worth a legend (quests ended, bosses, dungeons, secrets).
		for (const FSimStoryEvent& Event : Campaign.Story.Events)
		{
			switch (Event.Type)
			{
			case ESimStoryEventType::FightWon:
				Record.FightsWon++;
				break;
			case ESimStoryEventType::QuestEnded:
			case ESimStoryEventType::BossDefeated:
			case ESimStoryEventType::DungeonCleared:
			case ESimStoryEventType::SecretFound:
			case ESimStoryEventType::Epilogue:
				if (!Event.Text.IsEmpty())
				{
					Record.Deeds.Add(FString::Printf(TEXT("Day %d: %s"), Event.Day, *Event.Text));
				}
				break;
			default:
				break;
			}
		}
		return Record;
	}

	FSimSavedParty MakeSavedParty(const FSimCampaignRecord& Record, const FSimPartyState& Party, int32 PartyLevel,
		const TMap<FName, TArray<FName>>& CombatDecks, const FSimSavedParty* Before)
	{
		FSimSavedParty Out;
		if (Before)
		{
			Out.Id = Before->Id;
			Out.Campaigns = Before->Campaigns;
		}
		if (Out.Id.IsEmpty())
		{
			Out.Id = Record.Id;
		}
		if (!Out.Campaigns.Contains(Record.Id))
		{
			Out.Campaigns.Add(Record.Id);
		}
		Out.LastOutcome = Record.Outcome;
		Out.Level = FMath::Max(1, PartyLevel);
		Out.Party = Party;
		for (const FSimHeroState& Hero : Party.Heroes)
		{
			if (const TArray<FName>* Deck = CombatDecks.Find(Hero.TemplateId))
			{
				Out.CombatDecks.Add(Hero.TemplateId, *Deck);
			}
		}
		for (int32 Index = 0; Index < Party.Heroes.Num(); ++Index)
		{
			Out.Name += (Index == 0 ? TEXT("") : (Index == Party.Heroes.Num() - 1 ? TEXT(" and ") : TEXT(", "))) + Party.Heroes[Index].Name;
		}
		return Out;
	}

	void WriteProfile(const FSimProfile& Profile, FString& OutJson)
	{
		FSaveWriter W;
		W.BeginObject();
		W.Key(TEXT("format")).Str(ProfileFormat);
		W.Key(TEXT("version")).Int(ProfileVersion);
		W.Key(TEXT("unlocks")).Names(Profile.Unlocks);
		W.Key(TEXT("sagaLedger")).Str(Profile.SagaLedger.ToJson());
		W.Key(TEXT("legacy")).BeginArray();
		for (const FSimLegacyItem& Item : Profile.Legacy)
		{
			W.BeginObject();
			W.Key(TEXT("item")).Name(Item.ItemId);
			W.Key(TEXT("name")).Str(Item.Name);
			W.Key(TEXT("bearer")).Str(Item.Bearer);
			W.Key(TEXT("campaign")).Str(Item.CampaignId);
			W.Key(TEXT("generation")).Int(Item.Generation);
			W.Key(TEXT("story")).Str(Item.Story);
			W.EndObject();
		}
		W.EndArray();
		W.Key(TEXT("history")).BeginArray();
		for (const FSimCampaignRecord& Record : Profile.History)
		{
			W.BeginObject();
			W.Key(TEXT("id")).Str(Record.Id);
			W.Key(TEXT("seed")).U64(Record.Seed);
			W.Key(TEXT("outcome")).Str(ToString(Record.Outcome));
			W.Key(TEXT("days")).Int(Record.Days);
			W.Key(TEXT("zonesVisited")).Int(Record.ZonesVisited);
			W.Key(TEXT("fightsWon")).Int(Record.FightsWon);
			W.Key(TEXT("heroes")).BeginArray();
			for (const FSimHeroRecord& Hero : Record.Heroes)
			{
				W.BeginObject();
				W.Key(TEXT("template")).Name(Hero.TemplateId);
				W.Key(TEXT("name")).Str(Hero.Name);
				W.Key(TEXT("level")).Int(Hero.Level);
				W.Key(TEXT("died")).Bool(Hero.bDied);
				W.Key(TEXT("diedOnDay")).Int(Hero.DiedOnDay);
				W.EndObject();
			}
			W.EndArray();
			W.Key(TEXT("deeds")).Strs(Record.Deeds);
			W.EndObject();
		}
		W.EndArray();
		W.Key(TEXT("parties")).BeginArray();
		for (const FSimSavedParty& Kept : Profile.Parties)
		{
			W.BeginObject();
			W.Key(TEXT("id")).Str(Kept.Id);
			W.Key(TEXT("name")).Str(Kept.Name);
			W.Key(TEXT("campaigns")).Strs(Kept.Campaigns);
			W.Key(TEXT("lastOutcome")).Str(ToString(Kept.LastOutcome));
			W.Key(TEXT("level")).Int(Kept.Level);
			W.Key(TEXT("combatDecks")).BeginObject();
			TArray<FName> Templates;
			Kept.CombatDecks.GetKeys(Templates);
			Templates.Sort(NameOrder);
			for (const FName Template : Templates)
			{
				W.Key(*Template.ToString()).Names(Kept.CombatDecks.FindRef(Template));
			}
			W.EndObject();
			WriteParty(W, Kept.Party);
			W.EndObject();
		}
		W.EndArray();
		W.EndObject();
		W.Text += TEXT('\n');
		OutJson = MoveTemp(W.Text);
	}

	bool ReadProfile(const FString& Json, FSimProfile& OutProfile, TArray<FString>& OutErrors)
	{
		OutProfile = FSimProfile();
		if (Json.TrimStartAndEnd().IsEmpty())
		{
			return true;
		}
		TSharedPtr<FJsonObject> Root;
		int32 Version = 0;
		if (!ParseRoot(Json, ProfileFormat, ProfileVersion, Root, Version, OutErrors))
		{
			return false;
		}
		const int32 Before = OutErrors.Num();
		FSaveReader R(OutErrors);
		OutProfile.Unlocks = FSaveReader::Names(*Root, TEXT("unlocks"));
		if (!FSimSagaLedger::FromJson(FSaveReader::Str(*Root, TEXT("sagaLedger")), OutProfile.SagaLedger))
		{
			OutErrors.Add(TEXT("Profile: the saga ledger couldn't be read"));
		}
		if (const TArray<TSharedPtr<FJsonValue>>* Legacy = FSaveReader::Array(*Root, TEXT("legacy")))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Legacy)
			{
				if (const FJsonObject* Obj = FSaveReader::AsObject(Value))
				{
					FSimLegacyItem& Item = OutProfile.Legacy.AddDefaulted_GetRef();
					Item.ItemId = FSaveReader::Name(*Obj, TEXT("item"));
					Item.Name = FSaveReader::Str(*Obj, TEXT("name"));
					Item.Bearer = FSaveReader::Str(*Obj, TEXT("bearer"));
					Item.CampaignId = FSaveReader::Str(*Obj, TEXT("campaign"));
					Item.Generation = FMath::Max(1, FSaveReader::Int(*Obj, TEXT("generation"), 1));
					Item.Story = FSaveReader::Str(*Obj, TEXT("story"));
				}
			}
		}
		if (const TArray<TSharedPtr<FJsonValue>>* History = FSaveReader::Array(*Root, TEXT("history")))
		{
			for (const TSharedPtr<FJsonValue>& Value : *History)
			{
				const FJsonObject* Obj = FSaveReader::AsObject(Value);
				if (!Obj)
				{
					continue;
				}
				FSimCampaignRecord& Record = OutProfile.History.AddDefaulted_GetRef();
				Record.Id = FSaveReader::Str(*Obj, TEXT("id"));
				R.Where = FString::Printf(TEXT("campaign %s"), *Record.Id);
				R.U64(*Obj, TEXT("seed"), Record.Seed);
				Record.Outcome = OutcomeFrom(FSaveReader::Str(*Obj, TEXT("outcome")));
				Record.Days = FSaveReader::Int(*Obj, TEXT("days"));
				Record.ZonesVisited = FSaveReader::Int(*Obj, TEXT("zonesVisited"));
				Record.FightsWon = FSaveReader::Int(*Obj, TEXT("fightsWon"));
				if (const TArray<TSharedPtr<FJsonValue>>* Heroes = FSaveReader::Array(*Obj, TEXT("heroes")))
				{
					for (const TSharedPtr<FJsonValue>& HeroValue : *Heroes)
					{
						if (const FJsonObject* HeroObj = FSaveReader::AsObject(HeroValue))
						{
							FSimHeroRecord& Hero = Record.Heroes.AddDefaulted_GetRef();
							Hero.TemplateId = FSaveReader::Name(*HeroObj, TEXT("template"));
							Hero.Name = FSaveReader::Str(*HeroObj, TEXT("name"));
							Hero.Level = FSaveReader::Int(*HeroObj, TEXT("level"), 1);
							Hero.bDied = FSaveReader::Bool(*HeroObj, TEXT("died"));
							Hero.DiedOnDay = FSaveReader::Int(*HeroObj, TEXT("diedOnDay"));
						}
					}
				}
				Record.Deeds = FSaveReader::Strs(*Obj, TEXT("deeds"));
			}
		}
		if (const TArray<TSharedPtr<FJsonValue>>* Parties = FSaveReader::Array(*Root, TEXT("parties")))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Parties)
			{
				const FJsonObject* Obj = FSaveReader::AsObject(Value);
				if (!Obj)
				{
					continue;
				}
				FSimSavedParty& Kept = OutProfile.Parties.AddDefaulted_GetRef();
				Kept.Id = FSaveReader::Str(*Obj, TEXT("id"));
				R.Where = FString::Printf(TEXT("party %s"), *Kept.Id);
				Kept.Name = FSaveReader::Str(*Obj, TEXT("name"));
				Kept.Campaigns = FSaveReader::Strs(*Obj, TEXT("campaigns"));
				Kept.LastOutcome = OutcomeFrom(FSaveReader::Str(*Obj, TEXT("lastOutcome")));
				Kept.Level = FMath::Max(1, FSaveReader::Int(*Obj, TEXT("level"), 1));
				if (const FJsonObject* Decks = FSaveReader::Object(*Obj, TEXT("combatDecks")))
				{
					for (const TPair<FString, TSharedPtr<FJsonValue>>& Field : Decks->Values)
					{
						Kept.CombatDecks.Add(FName(*Field.Key), FSaveReader::Names(*Decks, *Field.Key));
					}
				}
				if (const FJsonObject* PartyObj = FSaveReader::Object(*Obj, TEXT("party")))
				{
					ReadParty(R, *PartyObj, Kept.Party);
				}
				else
				{
					OutErrors.Add(FString::Printf(TEXT("profile: party %s has no heroes"), *Kept.Id));
				}
			}
		}
		return OutErrors.Num() == Before;
	}
}
