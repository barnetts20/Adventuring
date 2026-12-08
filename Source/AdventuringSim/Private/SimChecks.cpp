// Adventuring - headless rules core.

#include "SimChecks.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "SimCampaign.h"
#include "SimContent.h"
#include "SimUnit.h"

namespace
{
	const TCHAR* const ChecksKindNames[] = { TEXT("Lock"), TEXT("Disarm"), TEXT("Obstacle"), TEXT("Spot"), TEXT("Search"),
		TEXT("Stealth"), TEXT("Social"), TEXT("Lore"), TEXT("Survival") };
	static_assert(UE_ARRAY_COUNT(ChecksKindNames) == static_cast<int32>(ESimCheckKind::Count), "check kind names");

	using FChecksJsonArray = TArray<TSharedPtr<FJsonValue>>;

	TArray<FName> ChecksNameArray(const FJsonObject& Obj, const TCHAR* Field)
	{
		TArray<FName> Out;
		const FChecksJsonArray* Values = nullptr;
		if (Obj.TryGetArrayField(Field, Values))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				FString Text;
				if (Value.IsValid() && Value->TryGetString(Text))
				{
					Out.Add(FName(*Text));
				}
			}
		}
		return Out;
	}

	/** Chance that a check needing Need more rating points (DC - bonus) passes (SimFormulas::CheckPercent). */
	double ChecksSingleChance(int32 Need)
	{
		return SimFormulas::CheckPercent(0, Need) / 100.0;
	}

	/** Probability that at least Need of the independent chances pass. */
	double ChecksAtLeast(const TArray<double>& Chances, int32 Need)
	{
		TArray<double> Dist;
		Dist.Init(0.0, Chances.Num() + 1);
		Dist[0] = 1.0;
		for (int32 Index = 0; Index < Chances.Num(); ++Index)
		{
			for (int32 Count = Index + 1; Count >= 1; --Count)
			{
				Dist[Count] = Dist[Count] * (1.0 - Chances[Index]) + Dist[Count - 1] * Chances[Index];
			}
			Dist[0] *= 1.0 - Chances[Index];
		}
		double Sum = 0.0;
		for (int32 Count = FMath::Max(0, Need); Count < Dist.Num(); ++Count)
		{
			Sum += Dist[Count];
		}
		return Sum;
	}

	/** The percentile roll; with advantage, the better of two. */
	int32 ChecksRollPercent(FSimRng& Rng, bool bAdvantage)
	{
		const int32 First = Rng.RollPercent();
		return bAdvantage ? FMath::Max(First, Rng.RollPercent()) : First;
	}

	/** A hero's chance on a single check with an optional card. */
	struct FChecksOption
	{
		int32 Hero = INDEX_NONE;
		int32 HandIndex = INDEX_NONE;
		const FSimUtilityCardDef* Card = nullptr;
		int32 Modifier = 0;
		double Chance = 0.0;
	};

	int32 ChecksModifierWithCard(const FSimUtilityContent& Utility, const FSimHeroSheet& Sheet, const FSimCheck& Check, const FSimUtilityCardDef* Card)
	{
		int32 Modifier = SimChecks::BestModifier(Utility, Sheet, Check);
		if (Card && !Card->Skill.IsNone())
		{
			Modifier = FMath::Max(Modifier, Sheet.SkillModifier(Utility, Card->Skill));
		}
		return Modifier;
	}

	double ChecksChance(const FSimCheck& Check, int32 Modifier, const FSimUtilityCardDef* Card)
	{
		if (Card && Card->AutoPassMaxDC > 0 && Check.DC <= Card->AutoPassMaxDC)
		{
			return 1.0;
		}
		return SimChecks::PassChance(Modifier, Check.DC, Card && Card->bAdvantage, Card ? Card->ExpectedBonus() : 0.0);
	}

	bool ChecksPlayable(const FSimUtilityCardDef* Card, const FSimCheck& Check)
	{
		return Card && !Card->bRerollOnFail && Card->AppliesTo(Check.Kind);
	}

	void ChecksDiscard(FSimHeroState& Hero, int32 HandIndex, TArray<TPair<int32, FName>>& Played, int32 HeroIndex)
	{
		const FName CardId = Hero.UtilityHand[HandIndex];
		Hero.UtilityHand.RemoveAt(HandIndex);
		Hero.UtilityDiscard.Add(CardId);
		Played.Add(TPair<int32, FName>(HeroIndex, CardId));
	}

	double ChecksThreshold(const FSimCheckPolicy& Policy, int32 Stakes)
	{
		return Stakes <= 0 ? Policy.MinGain * 1.5 : (Stakes == 1 ? Policy.MinGain : Policy.MinGain * 0.5);
	}

	/** Rolls one hero's attempt: modifier + bonus + the card's range against the DC, on a percentile roll. Returns the margin in rating points. */
	int32 ChecksRoll(const FSimCheck& Check, int32 Modifier, int32 Bonus, const FSimUtilityCardDef* Card, FSimRng& Rng, bool& bOutPassed)
	{
		if (Card && Card->AutoPassMaxDC > 0 && Check.DC <= Card->AutoPassMaxDC)
		{
			bOutPassed = true;
			return 0;
		}
		const int32 Roll = ChecksRollPercent(Rng, Card && Card->bAdvantage);
		int32 Total = Modifier + Bonus;
		if (Card)
		{
			Total += Card->Bonus + Card->BonusRange.RollWhole(Rng);
		}
		bOutPassed = SimFormulas::CheckPasses(Roll, Total, Check.DC);
		return SimFormulas::CheckMargin(Roll, Total, Check.DC);
	}

	/** The hero holding the best reroll card for this check, and its hand index. */
	bool ChecksFindReroll(const FSimUtilityContent& Utility, const FSimPartyState& Party, const FSimCheck& Check, int32& OutHero, int32& OutHand)
	{
		for (int32 HeroIndex = 0; HeroIndex < Party.Heroes.Num(); ++HeroIndex)
		{
			const FSimHeroState& Hero = Party.Heroes[HeroIndex];
			if (!Hero.IsAlive())
			{
				continue;
			}
			for (int32 HandIndex = 0; HandIndex < Hero.UtilityHand.Num(); ++HandIndex)
			{
				const FSimUtilityCardDef* Card = Utility.FindCard(Hero.UtilityHand[HandIndex]);
				if (Card && Card->bRerollOnFail && Card->AppliesTo(Check.Kind))
				{
					OutHero = HeroIndex;
					OutHand = HandIndex;
					return true;
				}
			}
		}
		return false;
	}
}

namespace SimChecks
{
	const TCHAR* ToString(ESimCheckKind Kind)
	{
		const int32 Index = static_cast<int32>(Kind);
		return Index >= 0 && Index < static_cast<int32>(ESimCheckKind::Count) ? ChecksKindNames[Index] : TEXT("?");
	}

	bool Parse(const FString& Text, ESimCheckKind& OutKind)
	{
		for (int32 Index = 0; Index < static_cast<int32>(ESimCheckKind::Count); ++Index)
		{
			if (Text.Equals(ChecksKindNames[Index], ESearchCase::IgnoreCase))
			{
				OutKind = static_cast<ESimCheckKind>(Index);
				return true;
			}
		}
		return false;
	}

	double PassChance(int32 Modifier, int32 DC, bool bAdvantage, double ExtraBonus)
	{
		// A bonus range is folded in as its mean, rounded to a whole rating point.
		const int32 Need = DC - Modifier - FMath::RoundToInt(ExtraBonus);
		const double Single = ChecksSingleChance(Need);
		return bAdvantage ? 1.0 - (1.0 - Single) * (1.0 - Single) : Single;
	}

	int32 BestModifier(const FSimUtilityContent& Utility, const FSimHeroSheet& Sheet, const FSimCheck& Check)
	{
		int32 Best = MIN_int32;
		for (const FName Skill : Check.Skills)
		{
			Best = FMath::Max(Best, Sheet.SkillModifier(Utility, Skill));
		}
		return Best == MIN_int32 ? 0 : Best;
	}

	bool BuildSheets(const FSimContent& Content, const FSimUtilityContent& Utility, const FSimPartyState& Party, int32 Level,
		TArray<FSimHeroSheet>& OutSheets, TArray<FString>& OutErrors)
	{
		OutSheets.Reset();
		bool bOk = true;
		for (const FSimHeroState& Hero : Party.Heroes)
		{
			FSimHeroSheet Sheet;
			Sheet.TemplateId = Hero.TemplateId;
			Sheet.Trait = Hero.Trait;
			const FSimUnitTemplate* Template = Content.FindUnit(Hero.TemplateId);
			FSimUnit Unit;
			if (!Template || !FSimUnitFactory::Build(Content, *Template, Level, Unit, OutErrors))
			{
				OutErrors.Add(FString::Printf(TEXT("Checks: can't build '%s'"), *Hero.TemplateId.ToString()));
				bOk = false;
				OutSheets.Add(Sheet);
				continue;
			}
			Sheet.Class = Unit.Class;
			Sheet.Level = Unit.Level;
			Sheet.Proficiency = Unit.Stats.Proficiency;
			Sheet.Attributes = Unit.Attributes;
			if (const TArray<FName>* ClassSkills = Utility.ClassSkills.Find(Unit.Class))
			{
				Sheet.Trained = *ClassSkills;
			}
			if (const FSimRaceSkillDef* Race = Utility.TraitSkills.Find(Hero.Trait))
			{
				for (const FName Skill : Race->Trained)
				{
					if (Sheet.Trained.Contains(Skill))
					{
						Sheet.SkillBonus.FindOrAdd(Skill) += 2; // trained twice over: +2 instead
					}
					else
					{
						Sheet.Trained.Add(Skill);
					}
				}
				for (const TPair<FName, int32>& Bonus : Race->Bonus)
				{
					Sheet.SkillBonus.FindOrAdd(Bonus.Key) += Bonus.Value;
				}
			}
			OutSheets.Add(Sheet);
		}
		return bOk;
	}

	void GiveUtilityDecks(const FSimContent& Content, const FSimUtilityContent& Utility, FSimPartyState& Party, const FSimCampaignRules& Rules)
	{
		for (FSimHeroState& Hero : Party.Heroes)
		{
			const FSimUnitTemplate* Template = Content.FindUnit(Hero.TemplateId);
			const TArray<FName>* Deck = Template ? Utility.ClassDecks.Find(Template->Class) : nullptr;
			Hero.UtilityDeck = Deck ? *Deck : TArray<FName>();
		}
		SimCampaign::StartDay(Party, Rules);
	}

	FSimCheckResult Resolve(const FSimUtilityContent& Utility, const TArray<FSimHeroSheet>& Sheets, FSimPartyState& Party,
		const FSimCheck& Check, const FSimCheckPolicy& Policy, FSimRng& Rng)
	{
		FSimCheckResult Result;
		const int32 Count = FMath::Min(Sheets.Num(), Party.Heroes.Num());
		const double Threshold = ChecksThreshold(Policy, Check.Stakes);

		if (Check.bPassive)
		{
			int32 Best = MIN_int32;
			for (int32 Index = 0; Index < Count; ++Index)
			{
				if (Party.Heroes[Index].IsAlive())
				{
					const int32 Score = 10 + BestModifier(Utility, Sheets[Index], Check);
					if (Score > Best)
					{
						Best = Score;
						Result.HeroIndex = Index;
					}
				}
			}
			Result.bPassed = Result.HeroIndex != INDEX_NONE && Best >= Check.DC;
			Result.Margin = Result.HeroIndex != INDEX_NONE ? Best - Check.DC : -Check.DC;
			return Result;
		}

		if (!Check.bGroup)
		{
			// The best hero without a card, then the best hero-and-card pair.
			FChecksOption Plain;
			FChecksOption Carded;
			for (int32 Index = 0; Index < Count; ++Index)
			{
				const FSimHeroState& Hero = Party.Heroes[Index];
				if (!Hero.IsAlive())
				{
					continue;
				}
				const int32 Modifier = BestModifier(Utility, Sheets[Index], Check);
				const double Chance = ChecksChance(Check, Modifier, nullptr);
				if (Plain.Hero == INDEX_NONE || Chance > Plain.Chance)
				{
					Plain = { Index, INDEX_NONE, nullptr, Modifier, Chance };
				}
				for (int32 HandIndex = 0; HandIndex < Hero.UtilityHand.Num(); ++HandIndex)
				{
					const FSimUtilityCardDef* Card = Utility.FindCard(Hero.UtilityHand[HandIndex]);
					if (!ChecksPlayable(Card, Check))
					{
						continue;
					}
					const int32 CardModifier = ChecksModifierWithCard(Utility, Sheets[Index], Check, Card);
					const double CardChance = ChecksChance(Check, CardModifier, Card);
					if (Carded.Hero == INDEX_NONE || CardChance > Carded.Chance + 1e-9)
					{
						Carded = { Index, HandIndex, Card, CardModifier, CardChance };
					}
				}
			}
			if (Plain.Hero == INDEX_NONE)
			{
				return Result;
			}
			FChecksOption Pick = Plain;
			if (Plain.Chance < Policy.ConfidentAt && Carded.Hero != INDEX_NONE && Carded.Chance - Plain.Chance >= Threshold)
			{
				Pick = Carded;
			}

			// A helper trained in the skill assists for +2 (design doc, Non-combat systems).
			int32 Assist = 0;
			const FName RolledSkill = Pick.Card && !Pick.Card->Skill.IsNone() ? Pick.Card->Skill : NAME_None;
			for (int32 Index = 0; Index < Count; ++Index)
			{
				if (Index == Pick.Hero || !Party.Heroes[Index].IsAlive())
				{
					continue;
				}
				bool bTrained = !RolledSkill.IsNone() && Sheets[Index].IsTrained(RolledSkill);
				for (const FName Skill : Check.Skills)
				{
					bTrained = bTrained || Sheets[Index].IsTrained(Skill);
				}
				if (bTrained)
				{
					Assist = 2;
					Result.AssistIndex = Index;
					break;
				}
			}

			Result.HeroIndex = Pick.Hero;
			if (Pick.Card)
			{
				Result.bNoisy = Pick.Card->bNoisy;
				ChecksDiscard(Party.Heroes[Pick.Hero], Pick.HandIndex, Result.CardsPlayed, Pick.Hero);
			}
			bool bPassed = false;
			Result.Margin = ChecksRoll(Check, Pick.Modifier, Assist, Pick.Card, Rng, bPassed);
			int32 RerollHero = INDEX_NONE;
			int32 RerollHand = INDEX_NONE;
			if (!bPassed && Check.Stakes >= Policy.RerollStakes && ChecksFindReroll(Utility, Party, Check, RerollHero, RerollHand))
			{
				ChecksDiscard(Party.Heroes[RerollHero], RerollHand, Result.CardsPlayed, RerollHero);
				Result.Margin = ChecksRoll(Check, Pick.Modifier, Assist, nullptr, Rng, bPassed);
			}
			Result.bPassed = bPassed;
			return Result;
		}

		// Group check: every living hero rolls; at least half (rounded up) must pass.
		TArray<int32> Rollers;
		TArray<int32> Modifiers;
		for (int32 Index = 0; Index < Count; ++Index)
		{
			if (Party.Heroes[Index].IsAlive())
			{
				Rollers.Add(Index);
				Modifiers.Add(BestModifier(Utility, Sheets[Index], Check));
			}
		}
		if (Rollers.Num() == 0)
		{
			return Result;
		}
		const int32 Need = (Rollers.Num() + 1) / 2;
		Result.HeroIndex = Rollers[0];

		auto GroupChance = [&](const FSimUtilityCardDef* PartyCard, const TArray<const FSimUtilityCardDef*>& Own) -> double
		{
			TArray<double> Chances;
			for (int32 Slot = 0; Slot < Rollers.Num(); ++Slot)
			{
				const FSimUtilityCardDef* Card = Own[Slot] ? Own[Slot] : PartyCard;
				double Extra = Own[Slot] && PartyCard ? PartyCard->ExpectedBonus() : 0.0;
				Chances.Add(Card && Card->AutoPassMaxDC > 0 && Check.DC <= Card->AutoPassMaxDC ? 1.0
					: PassChance(Modifiers[Slot], Check.DC, Card && Card->bAdvantage, (Card ? Card->ExpectedBonus() : 0.0) + Extra));
			}
			return ChecksAtLeast(Chances, Need);
		};

		TArray<const FSimUtilityCardDef*> Own;
		Own.Init(nullptr, Rollers.Num());
		TArray<int32> OwnHand;
		OwnHand.Init(INDEX_NONE, Rollers.Num());
		double Current = GroupChance(nullptr, Own);

		// One whole-party card, the best one anyone holds.
		const FSimUtilityCardDef* PartyCard = nullptr;
		int32 PartyCardSlot = INDEX_NONE;
		int32 PartyCardHand = INDEX_NONE;
		if (Current < Policy.ConfidentAt)
		{
			double Best = Current;
			for (int32 Slot = 0; Slot < Rollers.Num(); ++Slot)
			{
				const FSimHeroState& Hero = Party.Heroes[Rollers[Slot]];
				for (int32 HandIndex = 0; HandIndex < Hero.UtilityHand.Num(); ++HandIndex)
				{
					const FSimUtilityCardDef* Card = Utility.FindCard(Hero.UtilityHand[HandIndex]);
					if (!ChecksPlayable(Card, Check) || !Card->bWholeParty)
					{
						continue;
					}
					const double Chance = GroupChance(Card, Own);
					if (Chance > Best + 1e-9)
					{
						Best = Chance;
						PartyCard = Card;
						PartyCardSlot = Slot;
						PartyCardHand = HandIndex;
					}
				}
			}
			if (PartyCard && Best - Current >= Threshold)
			{
				Current = Best;
			}
			else
			{
				PartyCard = nullptr;
			}
		}

		// Then personal cards, weakest roller first, while the group is still short of confident.
		TArray<int32> Order;
		for (int32 Slot = 0; Slot < Rollers.Num(); ++Slot)
		{
			Order.Add(Slot);
		}
		Order.Sort([&Modifiers](int32 A, int32 B) { return Modifiers[A] < Modifiers[B] || (Modifiers[A] == Modifiers[B] && A < B); });
		for (const int32 Slot : Order)
		{
			if (Current >= Policy.ConfidentAt)
			{
				break;
			}
			const FSimHeroState& Hero = Party.Heroes[Rollers[Slot]];
			double Best = Current;
			for (int32 HandIndex = 0; HandIndex < Hero.UtilityHand.Num(); ++HandIndex)
			{
				if (Slot == PartyCardSlot && HandIndex == PartyCardHand)
				{
					continue;
				}
				const FSimUtilityCardDef* Card = Utility.FindCard(Hero.UtilityHand[HandIndex]);
				if (!ChecksPlayable(Card, Check) || Card->bWholeParty)
				{
					continue;
				}
				Own[Slot] = Card;
				const double Chance = GroupChance(PartyCard, Own);
				Own[Slot] = nullptr;
				if (Chance > Best + 1e-9)
				{
					Best = Chance;
					OwnHand[Slot] = HandIndex;
				}
			}
			if (OwnHand[Slot] != INDEX_NONE && Best - Current >= Threshold * 0.5)
			{
				Own[Slot] = Utility.FindCard(Hero.UtilityHand[OwnHand[Slot]]);
				Current = Best;
			}
			else
			{
				OwnHand[Slot] = INDEX_NONE;
			}
		}

		// Discard what was chosen (highest hand index first within a hero so indices stay valid).
		struct FChecksPlay { int32 Hero; int32 Hand; };
		TArray<FChecksPlay> Plays;
		if (PartyCard)
		{
			Plays.Add({ Rollers[PartyCardSlot], PartyCardHand });
			Result.bNoisy = Result.bNoisy || PartyCard->bNoisy;
		}
		for (int32 Slot = 0; Slot < Rollers.Num(); ++Slot)
		{
			if (OwnHand[Slot] != INDEX_NONE)
			{
				Plays.Add({ Rollers[Slot], OwnHand[Slot] });
				Result.bNoisy = Result.bNoisy || Own[Slot]->bNoisy;
			}
		}
		Plays.Sort([](const FChecksPlay& A, const FChecksPlay& B) { return A.Hero < B.Hero || (A.Hero == B.Hero && A.Hand > B.Hand); });
		for (const FChecksPlay& Play : Plays)
		{
			ChecksDiscard(Party.Heroes[Play.Hero], Play.Hand, Result.CardsPlayed, Play.Hero);
		}

		int32 Passes = 0;
		for (int32 Slot = 0; Slot < Rollers.Num(); ++Slot)
		{
			const FSimUtilityCardDef* Card = Own[Slot] ? Own[Slot] : PartyCard;
			const int32 Extra = Own[Slot] && PartyCard ? PartyCard->Bonus
				+ PartyCard->BonusRange.RollWhole(Rng) : 0;
			bool bPassed = false;
			ChecksRoll(Check, Modifiers[Slot], Extra, Card, Rng, bPassed);
			Passes += bPassed ? 1 : 0;
		}
		Result.Margin = Passes - Need;
		Result.bPassed = Passes >= Need;
		return Result;
	}
}

int32 FSimHeroSheet::SkillModifier(const FSimUtilityContent& Utility, FName Skill) const
{
	const FSimSkillDef* Def = Utility.FindSkill(Skill);
	if (!Def)
	{
		return 0;
	}
	const int32* Bonus = SkillBonus.Find(Skill);
	return Attributes.Modifier(Def->Attribute) + (IsTrained(Skill) ? Proficiency : 0) + (Bonus ? *Bonus : 0);
}

bool FSimUtilityContent::LoadFromString(const FString& JsonText, FSimUtilityContent& Out, TArray<FString>& OutErrors)
{
	const int32 StartErrors = OutErrors.Num();
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonText);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		OutErrors.Add(TEXT("utility.json: not valid JSON"));
		return false;
	}

	const FChecksJsonArray* Skills = nullptr;
	if (Root->TryGetArrayField(TEXT("skills"), Skills))
	{
		for (const TSharedPtr<FJsonValue>& Value : *Skills)
		{
			const TSharedPtr<FJsonObject> Obj = Value.IsValid() ? Value->AsObject() : nullptr;
			FString Id, Attribute;
			if (!Obj.IsValid() || !Obj->TryGetStringField(TEXT("id"), Id) || !Obj->TryGetStringField(TEXT("attribute"), Attribute))
			{
				OutErrors.Add(TEXT("utility.json: a skill needs 'id' and 'attribute'"));
				continue;
			}
			FSimSkillDef Skill;
			Skill.Id = FName(*Id);
			Obj->TryGetStringField(TEXT("name"), Skill.Name);
			if (!SimEnums::Parse(Attribute, Skill.Attribute))
			{
				OutErrors.Add(FString::Printf(TEXT("utility.json [%s]: unknown attribute '%s'"), *Id, *Attribute));
				continue;
			}
			Out.Skills.Add(Skill.Id, Skill);
		}
	}

	const TSharedPtr<FJsonObject>* ClassSkills = nullptr;
	if (Root->TryGetObjectField(TEXT("classSkills"), ClassSkills))
	{
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*ClassSkills)->Values)
		{
			TArray<FName>& Trained = Out.ClassSkills.FindOrAdd(FName(*Pair.Key));
			for (const TSharedPtr<FJsonValue>& Skill : Pair.Value.IsValid() ? Pair.Value->AsArray() : FChecksJsonArray())
			{
				Trained.Add(FName(*Skill->AsString()));
			}
		}
	}

	const TSharedPtr<FJsonObject>* TraitSkills = nullptr;
	if (Root->TryGetObjectField(TEXT("traitSkills"), TraitSkills))
	{
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*TraitSkills)->Values)
		{
			const TSharedPtr<FJsonObject> Obj = Pair.Value.IsValid() ? Pair.Value->AsObject() : nullptr;
			if (!Obj.IsValid())
			{
				continue;
			}
			FSimRaceSkillDef& Race = Out.TraitSkills.FindOrAdd(FName(*Pair.Key));
			Race.Trained = ChecksNameArray(*Obj, TEXT("trained"));
			const TSharedPtr<FJsonObject>* Bonus = nullptr;
			if (Obj->TryGetObjectField(TEXT("bonus"), Bonus))
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& Entry : (*Bonus)->Values)
				{
					Race.Bonus.Add(FName(*Entry.Key), FMath::RoundToInt(Entry.Value->AsNumber()));
				}
			}
		}
	}

	const FChecksJsonArray* Cards = nullptr;
	if (Root->TryGetArrayField(TEXT("cards"), Cards))
	{
		for (const TSharedPtr<FJsonValue>& Value : *Cards)
		{
			const TSharedPtr<FJsonObject> Obj = Value.IsValid() ? Value->AsObject() : nullptr;
			FString Id;
			if (!Obj.IsValid() || !Obj->TryGetStringField(TEXT("id"), Id))
			{
				OutErrors.Add(TEXT("utility.json: a card needs an 'id'"));
				continue;
			}
			FSimUtilityCardDef Card;
			Card.Id = FName(*Id);
			Obj->TryGetStringField(TEXT("name"), Card.Name);
			Obj->TryGetStringField(TEXT("text"), Card.Text);
			for (const FName Kind : ChecksNameArray(*Obj, TEXT("kinds")))
			{
				ESimCheckKind Parsed;
				if (SimChecks::Parse(Kind.ToString(), Parsed))
				{
					Card.Kinds.Add(Parsed);
				}
				else
				{
					OutErrors.Add(FString::Printf(TEXT("utility.json [%s]: unknown check kind '%s'"), *Id, *Kind.ToString()));
				}
			}
			FString Skill;
			if (Obj->TryGetStringField(TEXT("skill"), Skill))
			{
				Card.Skill = FName(*Skill);
			}
			Obj->TryGetNumberField(TEXT("bonus"), Card.Bonus);
			// "bonusRange": "1-4"; "dice" is the old name (dice text still reads, as its range).
			FString RangeText;
			if (Obj->TryGetStringField(TEXT("bonusRange"), RangeText) || Obj->TryGetStringField(TEXT("dice"), RangeText))
			{
				if (!FSimRange::Parse(RangeText, Card.BonusRange) || Card.BonusRange.Min < 0.0)
				{
					OutErrors.Add(FString::Printf(TEXT("utility.json [%s]: bad bonus range '%s'"), *Id, *RangeText));
					Card.BonusRange = FSimRange();
				}
			}
			Obj->TryGetBoolField(TEXT("advantage"), Card.bAdvantage);
			Obj->TryGetNumberField(TEXT("autoPassMaxDC"), Card.AutoPassMaxDC);
			Obj->TryGetBoolField(TEXT("rerollOnFail"), Card.bRerollOnFail);
			Obj->TryGetBoolField(TEXT("wholeParty"), Card.bWholeParty);
			Obj->TryGetBoolField(TEXT("noisy"), Card.bNoisy);
			Out.Cards.Add(Card.Id, Card);
		}
	}

	const TSharedPtr<FJsonObject>* Decks = nullptr;
	if (Root->TryGetObjectField(TEXT("decks"), Decks))
	{
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*Decks)->Values)
		{
			TArray<FName>& Deck = Out.ClassDecks.FindOrAdd(FName(*Pair.Key));
			for (const TSharedPtr<FJsonValue>& Entry : Pair.Value.IsValid() ? Pair.Value->AsArray() : FChecksJsonArray())
			{
				const TSharedPtr<FJsonObject> Obj = Entry.IsValid() ? Entry->AsObject() : nullptr;
				FString CardId;
				int32 Copies = 1;
				if (!Obj.IsValid() || !Obj->TryGetStringField(TEXT("card"), CardId))
				{
					OutErrors.Add(FString::Printf(TEXT("utility.json deck [%s]: entries need a 'card'"), *Pair.Key));
					continue;
				}
				Obj->TryGetNumberField(TEXT("copies"), Copies);
				for (int32 Copy = 0; Copy < FMath::Max(1, Copies); ++Copy)
				{
					Deck.Add(FName(*CardId));
				}
			}
		}
	}
	return OutErrors.Num() == StartErrors;
}

bool FSimUtilityContent::LoadFromDirectory(const FString& Directory, FSimUtilityContent& Out, TArray<FString>& OutErrors)
{
	FString Text;
	const FString Path = FPaths::Combine(Directory, TEXT("utility.json"));
	if (!FFileHelper::LoadFileToString(Text, *Path))
	{
		OutErrors.Add(FString::Printf(TEXT("utility.json: could not read %s"), *Path));
		return false;
	}
	return LoadFromString(Text, Out, OutErrors);
}

bool FSimUtilityContent::Validate(const FSimContent& Content, TArray<FString>& OutErrors) const
{
	const int32 StartErrors = OutErrors.Num();
	for (const TPair<FName, FSimUtilityCardDef>& Pair : Cards)
	{
		if (!Pair.Value.Skill.IsNone() && !Skills.Contains(Pair.Value.Skill))
		{
			OutErrors.Add(FString::Printf(TEXT("utility.json [%s]: unknown skill '%s'"), *Pair.Key.ToString(), *Pair.Value.Skill.ToString()));
		}
	}
	for (const TPair<FName, TArray<FName>>& Pair : ClassSkills)
	{
		for (const FName Skill : Pair.Value)
		{
			if (!Skills.Contains(Skill))
			{
				OutErrors.Add(FString::Printf(TEXT("utility.json classSkills [%s]: unknown skill '%s'"), *Pair.Key.ToString(), *Skill.ToString()));
			}
		}
	}
	for (const TPair<FName, FSimRaceSkillDef>& Pair : TraitSkills)
	{
		for (const FName Skill : Pair.Value.Trained)
		{
			if (!Skills.Contains(Skill))
			{
				OutErrors.Add(FString::Printf(TEXT("utility.json traitSkills [%s]: unknown skill '%s'"), *Pair.Key.ToString(), *Skill.ToString()));
			}
		}
	}
	for (const TPair<FName, TArray<FName>>& Pair : ClassDecks)
	{
		for (const FName CardId : Pair.Value)
		{
			if (!Cards.Contains(CardId))
			{
				OutErrors.Add(FString::Printf(TEXT("utility.json deck [%s]: unknown card '%s'"), *Pair.Key.ToString(), *CardId.ToString()));
			}
		}
	}
	for (const TPair<FName, FSimClassDef>& Pair : Content.Classes)
	{
		if (!ClassDecks.Contains(Pair.Key))
		{
			OutErrors.Add(FString::Printf(TEXT("utility.json: class '%s' has no utility deck"), *Pair.Key.ToString()));
		}
		if (!ClassSkills.Contains(Pair.Key))
		{
			OutErrors.Add(FString::Printf(TEXT("utility.json: class '%s' has no class skills"), *Pair.Key.ToString()));
		}
	}
	return OutErrors.Num() == StartErrors;
}
