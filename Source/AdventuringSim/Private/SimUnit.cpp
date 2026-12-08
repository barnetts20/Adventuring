// Adventuring - headless rules core.

#include "SimUnit.h"

#include "SimCombatMath.h"
#include "SimContent.h"
#include "SimFormulas.h"
#include "SimRng.h"

namespace
{
	FName StonebloodTrait()
	{
		static const FName Name(TEXT("stoneblood"));
		return Name;
	}

	/** "Resist.<Kind>" / "Vulnerable.<Kind>" tags to ESimDamageKind bits. */
	void ReadDamageKindTags(FSimUnit& Unit)
	{
		static const TCHAR* const KindNames[] = { TEXT("Weapon"), TEXT("Arcane"), TEXT("Holy"), TEXT("Fire"), TEXT("Frost"), TEXT("Lightning"), TEXT("Psychic"), TEXT("Force") };
		static_assert(UE_ARRAY_COUNT(KindNames) == static_cast<int32>(ESimDamageKind::Count), "one name per damage kind");
		for (const FName& Tag : Unit.Tags)
		{
			const FString Text = Tag.ToString();
			for (int32 Kind = 0; Kind < static_cast<int32>(ESimDamageKind::Count); ++Kind)
			{
				if (Text.Equals(FString(TEXT("Resist.")) + KindNames[Kind], ESearchCase::IgnoreCase))
				{
					Unit.ResistKinds |= static_cast<uint8>(1 << Kind);
				}
				else if (Text.Equals(FString(TEXT("Vulnerable.")) + KindNames[Kind], ESearchCase::IgnoreCase))
				{
					Unit.VulnerableKinds |= static_cast<uint8>(1 << Kind);
				}
			}
		}
	}
}

bool SimUnitIsGodtouched(const FSimUnitTemplate& Template)
{
	return Template.Tags.Contains(FName(TEXT("Archetype.Godtouched")));
}

int32 FSimUnit::GetArmor() const
{
	const FSimStatusInstance* Braced = FindStatus(ESimStatus::Braced);
	const FSimStatusInstance* Sundered = FindStatus(ESimStatus::Sundered);
	const int32 Worn = Stats.Armor + BonusArmor + (Braced ? FMath::Max(0, Braced->Magnitude) : 0);
	return FMath::Max(0, Worn - (Sundered ? FMath::Max(0, Sundered->Magnitude) : 0));
}

bool FSimUnitFactory::Build(const FSimContent& Content, const FSimUnitTemplate& Template, int32 LevelOverride,
	FSimUnit& OutUnit, TArray<FString>& OutErrors)
{
	const int32 StartErrors = OutErrors.Num();
	const FString Where = FString::Printf(TEXT("unit '%s'"), *Template.Id.ToString());

	FSimUnit Unit;
	Unit.TemplateId = Template.Id;
	Unit.Name = Template.Name.IsEmpty() ? Template.Id.ToString() : Template.Name;
	Unit.Level = FMath::Clamp(LevelOverride > 0 ? LevelOverride : Template.Level, SimFormulas::MinLevel, SimFormulas::MaxLevel);
	Unit.Attributes = Template.Attributes;
	Unit.MainHand = Template.MainHand;
	Unit.OffHand = Template.OffHand;
	Unit.Ranged = Template.Ranged;
	Unit.bPreferRanged = Template.bPreferRanged;
	Unit.Armor = Template.Armor;
	Unit.Tags = Template.Tags;
	ReadDamageKindTags(Unit);

	// ---- Class and race (heroes) ----
	const FSimClassDef* ClassDef = nullptr;
	const FSimRaceDef* RaceDef = nullptr;
	double BaseSpeed = 0.0;

	if (Template.IsHero())
	{
		Unit.bHero = true;
		Unit.Class = Template.Class;
		Unit.Race = Template.Race;

		ClassDef = Content.FindClass(Template.Class);
		if (!ClassDef)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: unknown class '%s'"), *Where, *Template.Class.ToString()));
		}

		RaceDef = Content.FindRace(Template.Race);
		if (!RaceDef)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: unknown race '%s'"), *Where, *Template.Race.ToString()));
		}

		if (RaceDef)
		{
			ESimAttribute PlusTwo = RaceDef->PlusTwo;
			ESimAttribute PlusOne = RaceDef->PlusOne;
			if (RaceDef->bFlexibleBonus)
			{
				if (!Template.RacePlusTwo.IsSet() || !Template.RacePlusOne.IsSet())
				{
					OutErrors.Add(FString::Printf(TEXT("%s: race '%s' needs racePlusTwo and racePlusOne"), *Where, *RaceDef->Id.ToString()));
				}
				else if (Template.RacePlusTwo.GetValue() == Template.RacePlusOne.GetValue())
				{
					OutErrors.Add(FString::Printf(TEXT("%s: racePlusTwo and racePlusOne must differ"), *Where));
				}
				else
				{
					PlusTwo = Template.RacePlusTwo.GetValue();
					PlusOne = Template.RacePlusOne.GetValue();
				}
			}
			Unit.Attributes.Add(PlusTwo, 2);
			Unit.Attributes.Add(PlusOne, 1);
			Unit.Size = RaceDef->Size;
			BaseSpeed = RaceDef->Speed;
		}

		if (ClassDef)
		{
			Unit.GoverningAttribute = ClassDef->GoverningAttribute;
		}
	}
	else
	{
		Unit.Tier = Template.Tier;
		Unit.Size = Template.Size;
		Unit.GoverningAttribute = Template.GoverningAttribute;
		BaseSpeed = SimFormulas::DefaultSpeedForSize(Template.Size);
	}

	// ---- Gear ----
	const FSimWeaponDef* MainHand = nullptr;
	const FSimWeaponDef* OffHand = nullptr;
	const FSimArmorDef* ArmorDef = nullptr;

	if (Template.MainHand.IsNone())
	{
		OutErrors.Add(FString::Printf(TEXT("%s: no mainHand weapon"), *Where));
	}
	else
	{
		MainHand = Content.FindWeapon(Template.MainHand);
		if (!MainHand)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: unknown weapon '%s'"), *Where, *Template.MainHand.ToString()));
		}
	}

	if (!Template.OffHand.IsNone())
	{
		OffHand = Content.FindWeapon(Template.OffHand);
		if (!OffHand)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: unknown off-hand '%s'"), *Where, *Template.OffHand.ToString()));
		}
		else if (MainHand && MainHand->HasTag(ESimWeaponTags::TwoHanded))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: '%s' is two-handed but an off-hand is equipped"), *Where, *MainHand->Id.ToString()));
		}
	}

	if (!Template.Armor.IsNone())
	{
		ArmorDef = Content.FindArmor(Template.Armor);
		if (!ArmorDef)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: unknown armor '%s'"), *Where, *Template.Armor.ToString()));
		}
	}

	if (OutErrors.Num() > StartErrors)
	{
		return false;
	}

	// ---- Derived stats ----
	const int32 MightMod = Unit.Attributes.Modifier(ESimAttribute::Might);
	const int32 AgilityMod = Unit.Attributes.Modifier(ESimAttribute::Agility);
	const int32 LuckMod = Unit.Attributes.Modifier(ESimAttribute::Luck);
	const int32 GoverningMod = Unit.Attributes.Modifier(Unit.GoverningAttribute);

	int32 ArmorValue = ArmorDef ? ArmorDef->Armor : 0;
	int32 EvasionAdjust = ArmorDef ? ArmorDef->EvasionAdjust : 0;
	int32 InitiativePenalty = ArmorDef ? ArmorDef->InitiativePenalty : 0;
	double MovePenalty = ArmorDef ? ArmorDef->MovePenalty : 0.0;

	// Dwarf (Stoneblood): heavy armor doesn't cost movement. The initiative cost stays.
	if (RaceDef && RaceDef->Trait == StonebloodTrait() && ArmorDef && ArmorDef->Category == ESimArmorCategory::Heavy)
	{
		MovePenalty = 0.0;
	}

	if (OffHand)
	{
		ArmorValue += OffHand->ArmorBonus;
	}

	FSimDerivedStats& Stats = Unit.Stats;
	Stats.Proficiency = SimFormulas::ProficiencyBonus(Unit.Level);
	Stats.MaxHP = ClassDef
		? SimFormulas::HeroMaxHP(ClassDef->BaseHP, ClassDef->HPGrowth, MightMod, Unit.Level)
		: SimFormulas::TierMaxHP(Unit.Tier, Unit.Level);
	Stats.Armor = ArmorValue;
	Stats.Evasion = SimFormulas::Evasion(AgilityMod, EvasionAdjust);
	Stats.Accuracy = SimFormulas::Accuracy(Unit.Level, GoverningMod);
	Stats.DamageBonus = GoverningMod + (ClassDef ? 0 : SimFormulas::TierDamageBonus(Unit.Tier, Unit.Level));
	Stats.Speed = SimFormulas::Speed(BaseSpeed, AgilityMod, MovePenalty);
	Stats.InitiativeBonus = SimFormulas::InitiativeBonus(AgilityMod, InitiativePenalty);
	Stats.CritChance = SimFormulas::CritChance(LuckMod);

	if (ClassDef && Template.Path == ESimPath::ProtectiveInstinct)
	{
		Stats.MaxHP += SimFormulas::GuardianBonusHP(Unit.Level); // Stalwart (playtest 1: the Guardian felt squishy)
		Stats.Armor += SimFormulas::GuardianBonusArmor;
	}
	if (Template.MaxHPOverride.IsSet())    { Stats.MaxHP = FMath::Max(1, Template.MaxHPOverride.GetValue()); }
	if (Template.ArmorOverride.IsSet())    { Stats.Armor = Template.ArmorOverride.GetValue(); }
	if (Template.EvasionOverride.IsSet())  { Stats.Evasion = Template.EvasionOverride.GetValue(); }
	if (Template.AccuracyOverride.IsSet()) { Stats.Accuracy = Template.AccuracyOverride.GetValue(); }
	if (Template.SpeedOverride.IsSet())    { Stats.Speed = FMath::Max(SimGeo::TileSize, Template.SpeedOverride.GetValue()); }

	Unit.Radius = SimGeo::RadiusForSize(Unit.Size);
	Unit.HP = Stats.MaxHP;
	Unit.Guard = 0;

	// ---- Deck and resource ----
	// A hero with no deck of its own takes its class's 25-slot base deck, subclass alternates swapped in.
	TArray<FName> DeckIds = Template.Deck;
	if (DeckIds.Num() == 0 && ClassDef && ClassDef->BaseDeck.Num() > 0)
	{
		DeckIds = ClassDef->BaseDeck;
		for (const FName Entry : Template.DeckSwaps)
		{
			// "card" goes to its own number's slot; "card@N" is a slot mutation into slot N.
			FName SwapId;
			int32 MutatedSlot = 0;
			const bool bParsed = SimDeck::ParseSwap(Entry, SwapId, MutatedSlot);
			const FSimCardDef* Swap = Content.FindCard(SwapId);
			const int32 Slot = MutatedSlot > 0 ? MutatedSlot : (Swap ? Swap->Number : 0);
			if (!bParsed || !Swap || Slot < 1 || Slot > DeckIds.Num())
			{
				OutErrors.Add(FString::Printf(TEXT("%s: deckSwaps '%s' has no slot in the %s base deck"), *Where, *Entry.ToString(), *ClassDef->Id.ToString()));
				return false;
			}
			if (MutatedSlot > 0 && SimFormulas::SlotBand(MutatedSlot) != SimFormulas::SlotBand(Swap->Number))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: deckSwaps '%s' mutates across role bands"), *Where, *Entry.ToString()));
				return false;
			}
			DeckIds[Slot - 1] = SwapId;
		}
	}
	// One card per slot. A slot mutation can put a second copy of a card in the deck; any other repeat is dropped.
	TSet<FName> Repeatable;
	for (const FName Entry : Template.DeckSwaps)
	{
		FName SwapId;
		int32 MutatedSlot = 0;
		if (SimDeck::ParseSwap(Entry, SwapId, MutatedSlot) && MutatedSlot > 0)
		{
			Repeatable.Add(SwapId);
		}
	}
	for (const FName CardId : DeckIds)
	{
		if (!Content.FindCard(CardId))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: deck has unknown card '%s'"), *Where, *CardId.ToString()));
			return false;
		}
		if (Repeatable.Contains(CardId))
		{
			Unit.Deck.Add(CardId);
		}
		else
		{
			Unit.Deck.AddUnique(CardId);
		}
	}
	for (const TPair<FName, int32>& Fixed : Template.DeckTiers)
	{
		SetCardTier(Content, Unit, Fixed.Key, Fixed.Value);
	}
	// Tiers listed straight in a deck obey the level gate too (Earthshaking Roar at level 1 plays as Challenging Roar;
	// a Legendary instance at level 6 plays as the Rare with the same quality and first rider).
	for (int32 Index = 0; Index < Unit.Deck.Num(); ++Index)
	{
		const FSimCardDef* Card = Content.FindCard(Unit.Deck[Index]);
		if (Card && !Card->VariantOf.IsNone() && SimFormulas::RarityTier(Card->Rarity) > SimFormulas::MaxCardTier(Unit.Level))
		{
			FName BaseId;
			int32 Tier = 0;
			int32 Quality = SimCardGen::QualityStep;
			int32 Seed = 0;
			SimCardGen::ParseInstanceId(Card->Id, BaseId, Tier, Quality, Seed);
			SetSlotTier(Content, Unit, Index, SimFormulas::RarityTier(Card->Rarity), Quality, Seed);
		}
	}
	if (Template.Path == ESimPath::WildMagic)
	{
		// Wild Magic: the whole Magus pool, in copies by rarity and Luck (sorted by id, for determinism). The Godtouched
		// (build step 6) draws the whole Cleric pool instead, the Mender's cards included (deck pass, Sam 2026-12-02:
		// any subclass card works in any deck of its class).
		const bool bGodtouched = SimUnitIsGodtouched(Template);
		const FName Pool(bGodtouched ? TEXT("cleric") : TEXT("magus"));

		Unit.CardAttribute = bGodtouched ? ESimAttribute::Spirit : ESimAttribute::Wits;
		Unit.bHolySurge = bGodtouched;
		const int32 WildLuck = Unit.Attributes.Modifier(ESimAttribute::Luck);
		TArray<FName> PoolIds;
		for (const TPair<FName, FSimCardDef>& Pair : Content.Cards)
		{
			// The Godtouched casts from the back (batch 4): Cleric weapon attacks stay out of its pile, whatever it carries
			// (deck pass default: it stays a caster).
			const bool bWeaponAttack = Pair.Value.IsAttack() && !Pair.Value.Tags.Contains(FName(TEXT("Spell")));
			if (Pair.Value.Pool == Pool && !(bGodtouched && bWeaponAttack))
			{
				PoolIds.Add(Pair.Key);
			}
		}
		PoolIds.Sort([](const FName& A, const FName& B) { return A.LexicalLess(B); });
		Unit.Deck.Reset();
		for (const FName CardId : PoolIds)
		{
			const FSimCardDef* PoolCard = Content.FindCard(CardId);
			// Godtouched (tuning batch 3): heals for allies come up more often, so it can carry a party as its only healer.
			const bool bAllyHeal = bGodtouched && PoolCard->Effects.ContainsByPredicate([PoolCard](const FSimCardEffect& Effect)
			{
				return Effect.Type == ESimEffectType::Heal && (Effect.Who == ESimEffectWho::AlliesNearSelf
					|| (Effect.Who == ESimEffectWho::Target && (PoolCard->Target == ESimCardTarget::Ally || PoolCard->Target == ESimCardTarget::AllyOrSelf)));
			});
			const int32 Copies = SimFormulas::WildMagicCopies(PoolCard->Rarity, WildLuck) + (bAllyHeal ? SimFormulas::GodtouchedHealCopies : 0);
			for (int32 Copy = 0; Copy < Copies; ++Copy)
			{
				Unit.Deck.Add(CardId);
			}
		}
		// Arcane Birthright: a fight outside the campaign (no daily draft) plays the open pool at the level's rarities, in
		// proportion. The campaign's draft rerolls them on the drafted 25 (SimCampaign::ApplyToFight).
		ApplyArcaneBirthright(Unit, GetTypeHash(Template.Id) ^ (uint64(Unit.Level) << 32));
	}

	if (ClassDef)
	{
		Unit.Resource = ClassDef->Resource;
		Unit.ResourceMax = FMath::Max(0, ClassDef->ResourceMax + (ClassDef->bResourceMaxAddsModifier ? GoverningMod * ClassDef->ResourceMaxModifierScale : 0));
		Unit.ResourceStart = ClassDef->ResourceStart;
		Unit.ResourcePerTurn = ClassDef->ResourcePerTurn;
		Unit.ResourceOnMeleeHit = ClassDef->ResourceOnMeleeHit;
		Unit.ResourceOnDamaged = ClassDef->ResourceOnDamaged;
		Unit.ResourceOnAllyDamaged = ClassDef->ResourceOnAllyDamaged;
		Unit.ResourceOnSupport = ClassDef->ResourceOnSupport;
	}
	else
	{
		Unit.Resource = Template.Resource;
		Unit.ResourceMax = FMath::Max(0, Template.ResourceMax);
		Unit.ResourceStart = Template.ResourceStart;
		Unit.ResourcePerTurn = Template.ResourcePerTurn;
		Unit.ResourceOnMeleeHit = Template.ResourceOnMeleeHit;
		Unit.ResourceOnDamaged = Template.ResourceOnDamaged;
	}
	if (ClassDef)
	{
		for (const ESimReaction Reaction : ClassDef->Reactions)
		{
			Unit.Reactions.AddUnique(Reaction);
		}
		Unit.BasicActions = ClassDef->BasicActions;
	}
	for (const ESimReaction Reaction : Template.Reactions)
	{
		Unit.Reactions.AddUnique(Reaction);
	}

	Unit.Path = Template.Path;
	if (Unit.Path == ESimPath::Redemption)
	{
		// Mending Word is the Mender's basic heal (design doc, Cleric).
		Unit.BasicActions.AddUnique(FName(SimFormulas::MendingWordCardId));
		// Class roles rework: Answered Prayer and the Cleric's damage ward (Shield of Faith) leave the Mender. It acts
		// late, after the damage: a responsive healer.
		Unit.Reactions.Remove(ESimReaction::ShieldOfFaith);
		Unit.Stats.InitiativeBonus += SimFormulas::MenderInitiativeShift;
	}
	if (Unit.Path == ESimPath::ProtectiveInstinct)
	{
		Unit.Reactions.AddUnique(ESimReaction::ProtectiveInstinct);
	}
	if (Unit.Path == ESimPath::SteadyAim)
	{
		// Steady: the Marksman gives up its movement to steady its aim (Sam, 2026-12-01).
		Unit.BasicActions.AddUnique(FName(SimFormulas::SteadyCardId));
	}
	if (Unit.Path == ESimPath::Sleight)
	{
		// Filch: the Trickster's basic theft (Sleight).
		Unit.BasicActions.AddUnique(FName(SimFormulas::FilchCardId));
	}
	if (Unit.Path == ESimPath::Forewarn)
	{
		// The Oracle swaps omens into attack rolls as its reaction, and Augury banks another. Class roles rework: it is
		// a preventive healer, so Warding Prayer (the heal reaction) and Foretell replace the damage ward, and it acts early.
		Unit.Reactions.AddUnique(ESimReaction::Forewarn);
		Unit.Reactions.Remove(ESimReaction::ShieldOfFaith);
		Unit.Reactions.AddUnique(ESimReaction::WardingPrayer);
		Unit.BasicActions.AddUnique(FName(SimFormulas::AuguryCardId));
		Unit.BasicActions.AddUnique(FName(SimFormulas::ForetellCardId));
		Unit.Stats.InitiativeBonus += SimFormulas::OracleInitiativeShift;
	}
	if (Unit.Path == ESimPath::KineticMomentum)
	{
		// Hurl is the Esper's cantrip (build step 5).
		Unit.BasicActions.AddUnique(FName(SimFormulas::HurlCardId));
	}
	if (Unit.Path == ESimPath::WildMagic && SimUnitIsGodtouched(Template))
	{
		// Sudden Grace replaces Chaotic Bolt (build step 6).
		const int32 Bolt = Unit.BasicActions.IndexOfByKey(FName(SimFormulas::ChaoticBoltCardId));
		if (Bolt != INDEX_NONE)
		{
			Unit.BasicActions[Bolt] = FName(SimFormulas::SuddenGraceCardId);
		}
		else
		{
			Unit.BasicActions.AddUnique(FName(SimFormulas::SuddenGraceCardId));
		}
	}
	if (Unit.Path == ESimPath::BindingWeave)
	{
		// Haste is the Enchanter's basic support spell (Enchanter pass): Mana it otherwise sat on, no card needed.
		Unit.BasicActions.AddUnique(FName(SimFormulas::HasteCardId));
		// Mind Spike is its cantrip: damage that works on anything, fed by cards that don't.
		Unit.BasicActions.AddUnique(FName(SimFormulas::MindSpikeCardId));
	}

	Unit.ResourceCurrent = Unit.ResourceStart < 0 ? Unit.ResourceMax : FMath::Clamp(Unit.ResourceStart, 0, Unit.ResourceMax);

	OutUnit = MoveTemp(Unit);
	return true;
}

void FSimUnitFactory::ApplyArcaneBirthright(FSimUnit& Unit, uint64 Seed)
{
	TArray<FName> Bases;
	for (FName& Id : Unit.Deck)
	{
		FName Base;
		int32 Tier = 0;
		int32 Quality = 0;
		int32 RiderSeed = 0;
		if (SimCardGen::ParseInstanceId(Id, Base, Tier, Quality, RiderSeed))
		{
			Id = Base;
		}
		Bases.AddUnique(Id);
	}
	int32 Uncommon = 0;
	int32 Rare = 0;
	int32 Legendary = 0;
	SimFormulas::ArcaneBirthrightBudget(Unit.Level, Uncommon, Rare, Legendary);
	const int32 Count = Bases.Num();
	if (Count == 0 || Uncommon + Rare + Legendary == 0)
	{
		return;
	}
	if (Count != SimFormulas::ArcaneBirthrightDraft)
	{
		// In proportion: the higher tiers round first, and the total never passes the pool.
		auto Scale = [Count](int32 Of) { return (Of * Count + SimFormulas::ArcaneBirthrightDraft / 2) / SimFormulas::ArcaneBirthrightDraft; };
		Legendary = FMath::Min(Scale(Legendary), Count);
		Rare = FMath::Min(Scale(Rare), Count - Legendary);
		Uncommon = FMath::Min(Scale(Uncommon), Count - Legendary - Rare);
	}
	FSimRng Rng(Seed, 107);
	TArray<int32> Order;
	for (int32 Index = 0; Index < Count; ++Index)
	{
		Order.Add(Index);
	}
	for (int32 Index = Count - 1; Index > 0; --Index)
	{
		Order.Swap(Index, Rng.RangeInclusive(0, Index));
	}
	TMap<FName, FName> Tiered;
	for (int32 Rank = 0; Rank < Count; ++Rank)
	{
		const int32 Tier = Rank < Legendary ? 3 : (Rank < Legendary + Rare ? 2 : (Rank < Legendary + Rare + Uncommon ? 1 : 0));
		const int32 RiderSeed = Rng.RangeInclusive(0, SimCardGen::MaxSeed); // picks one of the card's Rares at random
		if (Tier > 0)
		{
			const FName Base = Bases[Order[Rank]];
			Tiered.Add(Base, SimCardGen::InstanceId(Base, Tier, SimCardGen::QualityStep, RiderSeed));
		}
	}
	for (FName& Id : Unit.Deck)
	{
		if (const FName* Instance = Tiered.Find(Id))
		{
			Id = *Instance;
		}
	}
}

FName FSimUnitFactory::SetCardTier(const FSimContent& Content, FSimUnit& Unit, FName SlotCardId, int32 Tier, int32 Quality, int32 Seed)
{
	return SetSlotTier(Content, Unit, Unit.Deck.IndexOfByKey(SlotCardId), Tier, Quality, Seed);
}

FName FSimUnitFactory::SetSlotTier(const FSimContent& Content, FSimUnit& Unit, int32 Index, int32 Tier, int32 Quality, int32 Seed)
{
	if (!Unit.Deck.IsValidIndex(Index))
	{
		return NAME_None;
	}
	const FSimCardDef* Current = Content.FindCard(Unit.Deck[Index]);
	if (!Current)
	{
		return NAME_None;
	}
	const FName BaseId = Current->VariantOf.IsNone() ? Current->Id : Current->VariantOf;
	// Level gate: a tier the hero hasn't unlocked yet plays as the best one it has.
	Tier = FMath::Clamp(Tier, 0, SimFormulas::MaxCardTier(Unit.Level));
	const FName NewId = SimCardGen::CardForTier(Content, BaseId, Tier, Quality, Seed);
	if (!NewId.IsNone())
	{
		Unit.Deck[Index] = NewId;
	}
	return Unit.Deck[Index];
}

namespace
{
	/** A slot mutation: a random Common from another slot of Index's band that the hero can use and doesn't hold. */
	FName RollMutation(const FSimContent& Content, const FSimUnit& Unit, int32 Index, FName Pool, FSimRng& Rng)
	{
		const ESimWeaponTags Gear = SimCombatMath::GearTags(Content, Unit);
		const int32 Band = SimFormulas::SlotBand(Index + 1);
		TArray<FName> Held; // base ids: an instance in the deck counts as its Common
		for (const FName CardId : Unit.Deck)
		{
			const FSimCardDef* Card = Content.FindCard(CardId);
			Held.Add(Card && !Card->VariantOf.IsNone() ? Card->VariantOf : CardId);
		}
		TArray<FName> Options;
		for (const TPair<FName, FSimCardDef>& Pair : Content.Cards)
		{
			const FSimCardDef& Other = Pair.Value;
			if (Other.Pool == Pool && Other.VariantOf.IsNone() && Other.Number != Index + 1 && SimFormulas::SlotBand(Other.Number) == Band
				&& (Other.RequiresWeapon == ESimWeaponTags::None || EnumHasAnyFlags(Gear, Other.RequiresWeapon))
				&& !Held.Contains(Other.Id))
			{
				Options.Add(Other.Id);
			}
		}
		if (Options.Num() == 0)
		{
			return NAME_None;
		}
		Options.Sort([](const FName& A, const FName& B) { return A.LexicalLess(B); });
		return Options[Rng.RangeInclusive(0, Options.Num() - 1)];
	}
}

void FSimUnitFactory::RollDeckTiers(const FSimContent& Content, FSimUnit& Unit, FSimRng& Rng)
{
	const int32 LuckMod = Unit.Attributes.Modifier(ESimAttribute::Luck);
	for (int32 Index = 0; Index < Unit.Deck.Num(); ++Index)
	{
		const FSimCardDef* Card = Content.FindCard(Unit.Deck[Index]);
		if (!Card || (Card->Number <= 0 && Card->VariantOf.IsNone()))
		{
			continue;
		}
		const SimCardGen::FSimCardDrop Drop = SimCardGen::RollDrop(Rng, LuckMod);
		// A rare mutation (numbered slots only, not the Sorcerer's open pool): a card from another slot of the band.
		if (Unit.Path != ESimPath::WildMagic && Card->Number == Index + 1 && Rng.RangeInclusive(1, 100) <= SimFormulas::DropMutationPercent)
		{
			const FName Mutant = RollMutation(Content, Unit, Index, Card->Pool, Rng);
			if (!Mutant.IsNone())
			{
				Unit.Deck[Index] = Mutant;
				Card = Content.FindCard(Mutant);
			}
		}
		if (Drop.Tier > Unit.CardTier(*Card))
		{
			SetSlotTier(Content, Unit, Index, Drop.Tier, Drop.Quality, Drop.Seed);
		}
	}
}

bool FSimUnitFactory::ApplyDeckProfile(const FSimContent& Content, FSimUnit& Unit, FName Profile, FSimRng& Rng)
{
	// Percent weights for Common, Uncommon, Rare, Legendary.
	int32 Weights[4] = { 100, 0, 0, 0 };
	if (Profile == TEXT("uncommon"))       { Weights[0] = 25; Weights[1] = 75; }
	else if (Profile == TEXT("rare"))      { Weights[0] = 0; Weights[1] = 50; Weights[2] = 50; }
	else if (Profile == TEXT("legendary")) { Weights[0] = 0; Weights[1] = 25; Weights[2] = 50; Weights[3] = 25; }
	else if (Profile != TEXT("common"))
	{
		return false;
	}
	if (Unit.Path == ESimPath::WildMagic)
	{
		return true;
	}
	for (int32 Index = 0; Index < Unit.Deck.Num(); ++Index)
	{
		const FSimCardDef* Card = Content.FindCard(Unit.Deck[Index]);
		if (!Card || (Card->Number <= 0 && Card->VariantOf.IsNone()))
		{
			continue;
		}
		int32 Roll = Rng.RangeInclusive(1, 100);
		int32 Tier = 0;
		while (Tier < 3 && Roll > Weights[Tier])
		{
			Roll -= Weights[Tier];
			++Tier;
		}
		const int32 Quality = SimCardGen::RollQuality(Rng, Unit.Attributes.Modifier(ESimAttribute::Luck));
		const int32 Seed = Rng.RangeInclusive(0, SimCardGen::MaxSeed);
		SetSlotTier(Content, Unit, Index, Tier, Quality, Seed);
	}
	return true;
}

void FSimUnitFactory::RollStartingDeck(const FSimContent& Content, FSimUnit& Unit, FSimRng& Rng)
{
	ESimWeaponTags Gear = ESimWeaponTags::None;
	Gear |= SimCombatMath::GearTags(Content, Unit);

	for (int32 Index = 0; Index < Unit.Deck.Num() && Unit.Path != ESimPath::WildMagic; ++Index)
	{
		const FSimCardDef* Card = Content.FindCard(Unit.Deck[Index]);
		if (!Card)
		{
			continue;
		}
		const FSimCardDef* Base = Card->VariantOf.IsNone() ? Card : Content.FindCard(Card->VariantOf);
		if (!Base || Base->Number != Index + 1)
		{
			continue; // not a numbered slot card, or a slot mutation: it keeps its card
		}
		// Other cards for this slot: same class pool and number, usable with the hero's gear, not already in the deck.
		TArray<FName> Others;
		for (const TPair<FName, FSimCardDef>& Pair : Content.Cards)
		{
			const FSimCardDef& Other = Pair.Value;
			if (Other.Pool == Base->Pool && Other.Number == Base->Number && Other.VariantOf.IsNone() && Other.Id != Base->Id
				&& (Other.RequiresWeapon == ESimWeaponTags::None || EnumHasAnyFlags(Gear, Other.RequiresWeapon))
				&& !Unit.Deck.Contains(Other.Id))
			{
				Others.Add(Other.Id);
			}
		}
		if (Others.Num() == 0)
		{
			continue;
		}
		Others.Sort([](const FName& A, const FName& B) { return A.LexicalLess(B); });
		const int32 Pick = Rng.RangeInclusive(1, SimFormulas::DeckRollKeepWeight + Others.Num());
		if (Pick > SimFormulas::DeckRollKeepWeight)
		{
			Unit.Deck[Index] = Others[Pick - SimFormulas::DeckRollKeepWeight - 1];
		}
	}
	RollDeckTiers(Content, Unit, Rng);
}
