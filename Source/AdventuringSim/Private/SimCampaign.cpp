// Adventuring - headless rules core.

#include "SimCampaign.h"
#include "SimCardDefs.h"
#include "SimContent.h"
#include "SimController.h"
#include "SimFightRunner.h"
#include "SimRng.h"
#include "SimState.h"
#include "SimUnit.h"

namespace
{
	FName TinkererTrait()
	{
		static const FName Name(TEXT("tinkerer"));
		return Name;
	}

	int32 PercentOfRoundedUp(int32 Value, int32 Percent)
	{
		return (FMath::Max(0, Value) * FMath::Max(0, Percent) + 99) / 100;
	}

	void ShuffleNames(TArray<FName>& Names, FSimRng& Rng)
	{
		for (int32 Index = Names.Num() - 1; Index > 0; --Index)
		{
			const int32 Other = Rng.RangeInclusive(0, Index);
			if (Other != Index)
			{
				Names.Swap(Index, Other);
			}
		}
	}

	bool Carries(const FSimCampaignRules& Rules, const FSimHeroState& Hero)
	{
		return !Hero.Resource.IsNone() && Rules.CarriedResources.Contains(Hero.Resource);
	}

	/** Hero units in a fight, in unit order. Illusions (Decoy Double) aren't party members. */
	void CollectHeroUnits(const FSimState& State, TArray<int32>& OutIndices)
	{
		for (int32 Index = 0; Index < State.Units.Num(); ++Index)
		{
			const FSimUnit& Unit = State.Units[Index];
			if (Unit.bHero && Unit.Team == ESimTeam::Party && !Unit.bIllusion)
			{
				OutIndices.Add(Index);
			}
		}
	}
}

int32 FSimHeroState::MaxHP(const FSimCampaignRules& Rules) const
{
	const int32 Lost = BaseMaxHP * FMath::Max(0, Injuries) * FMath::Max(0, Rules.InjuryMaxHPPercent) / 100;
	return FMath::Max(1, BaseMaxHP - Lost);
}

FSimHeroState* FSimPartyState::FindHero(FName TemplateId)
{
	return Heroes.FindByPredicate([TemplateId](const FSimHeroState& Hero) { return Hero.TemplateId == TemplateId; });
}

const FSimHeroState* FSimPartyState::FindHero(FName TemplateId) const
{
	return Heroes.FindByPredicate([TemplateId](const FSimHeroState& Hero) { return Hero.TemplateId == TemplateId; });
}

int32 FSimPartyState::CountLiving() const
{
	int32 Count = 0;
	for (const FSimHeroState& Hero : Heroes)
	{
		Count += Hero.IsAlive() ? 1 : 0;
	}
	return Count;
}

TArray<FName> FSimPartyState::LivingTemplateIds() const
{
	TArray<FName> Ids;
	for (const FSimHeroState& Hero : Heroes)
	{
		if (Hero.IsAlive())
		{
			Ids.Add(Hero.TemplateId);
		}
	}
	return Ids;
}

namespace SimCampaign
{
	bool CreateParty(const FSimContent& Content, const TArray<FName>& HeroTemplates, int32 Level, uint64 Seed,
		int32 Supplies, const FSimCampaignRules& Rules, FSimPartyState& OutParty, TArray<FString>& OutErrors)
	{
		OutParty = FSimPartyState();
		OutParty.Seed = Seed;
		OutParty.Supplies = Supplies;
		OutParty.UtilityRng.Seed(Seed, FSimPartyState::UtilityStream);
		OutParty.RecoveryRng.Seed(Seed, FSimPartyState::RecoveryStream);

		bool bOk = true;
		for (const FName TemplateId : HeroTemplates)
		{
			const FSimUnitTemplate* Template = Content.FindUnit(TemplateId);
			if (!Template || !Template->IsHero())
			{
				OutErrors.Add(FString::Printf(TEXT("Campaign: '%s' is not a hero template"), *TemplateId.ToString()));
				bOk = false;
				continue;
			}
			if (OutParty.FindHero(TemplateId))
			{
				OutErrors.Add(FString::Printf(TEXT("Campaign: '%s' is in the party twice"), *TemplateId.ToString()));
				bOk = false;
				continue;
			}
			FSimUnit Unit;
			if (!FSimUnitFactory::Build(Content, *Template, Level, Unit, OutErrors))
			{
				bOk = false;
				continue;
			}
			FSimHeroState Hero;
			Hero.TemplateId = TemplateId;
			Hero.Name = Unit.Name;
			Hero.Resource = Unit.Resource;
			if (const FSimRaceDef* Race = Content.FindRace(Unit.Race))
			{
				Hero.Trait = Race->Trait;
			}
			Hero.BaseMaxHP = Unit.Stats.MaxHP;
			Hero.HP = Unit.Stats.MaxHP;
			Hero.ResourceMax = Unit.ResourceMax;
			OutParty.Heroes.Add(Hero);
		}
		StartDay(OutParty, Rules);
		return bOk;
	}

	int32 ScaledRegularEnemyCount(int32 FourHeroCount, int32 PartySize)
	{
		if (PartySize <= 0 || FourHeroCount <= 0)
		{
			return FMath::Max(0, FourHeroCount);
		}
		return (FourHeroCount * PartySize + 2) / 4; // round(count x size / 4), halves up
	}

	bool IsRegularEnemy(const FSimUnit& Unit)
	{
		return Unit.Team == ESimTeam::Enemy && !Unit.bHero && (Unit.Tier == ESimTier::Standard || Unit.Tier == ESimTier::Minion);
	}

	bool ScaleEnemiesToParty(FSimState& State, int32 PartySize, FString& OutError)
	{
		TArray<int32> Regular;
		for (int32 Index = 0; Index < State.Units.Num(); ++Index)
		{
			if (IsRegularEnemy(State.Units[Index]))
			{
				Regular.Add(Index);
			}
		}
		const int32 Target = ScaledRegularEnemyCount(Regular.Num(), PartySize);
		if (Target == Regular.Num())
		{
			return true;
		}

		if (Target < Regular.Num())
		{
			int32 ToRemove = Regular.Num() - Target;
			for (const ESimTier Tier : { ESimTier::Standard, ESimTier::Minion })
			{
				for (int32 Index = State.Units.Num() - 1; ToRemove > 0 && Index >= 0; --Index)
				{
					if (IsRegularEnemy(State.Units[Index]) && State.Units[Index].Tier == Tier)
					{
						State.Units.RemoveAt(Index);
						--ToRemove;
					}
				}
			}
			return true;
		}

		// Copy the regular enemies in placement order onto free ground beside them (rings outward, by distance: gridless).
		const TArray<FSimUnit> Originals = [&State, &Regular]()
		{
			TArray<FSimUnit> Copies;
			for (const int32 Index : Regular)
			{
				Copies.Add(State.Units[Index]);
			}
			return Copies;
		}();
		for (int32 Added = 0; Added < Target - Originals.Num(); ++Added)
		{
			FSimUnit Copy = Originals[Added % Originals.Num()];
			const FSimPos Origin = Copy.Position;
			// A body's width and a little apart per ring, out to about two tiles; more tries round the wider rings.
			const double Apart = 2.0 * Copy.Radius + 0.2;
			const int32 Rings = FMath::Max(2, FMath::CeilToInt(SimGeo::Tiles(2) / Apart));
			bool bPlaced = false;
			for (int32 Ring = 1; Ring <= Rings && !bPlaced; ++Ring)
			{
				const int32 Tries = 6 * Ring;
				for (int32 Try = 0; Try < Tries && !bPlaced; ++Try)
				{
					// (From straight up the map, away from the heroes at the bottom, round both ways.)
					const double Angle = -0.5 * UE_DOUBLE_PI + (Try % 2 == 0 ? 1.0 : -1.0) * 2.0 * UE_DOUBLE_PI * ((Try + 1) / 2) / Tries;
					Copy.Position = Origin + FSimPos(FMath::Cos(Angle), FMath::Sin(Angle)) * (Apart * Ring);
					FString PlaceError;
					bPlaced = State.AddUnit(Copy, PlaceError) != INDEX_NONE;
				}
			}
			if (!bPlaced)
			{
				OutError = FString::Printf(TEXT("Campaign: no free ground near %s for an extra %s"), *Origin.ToString(), *Copy.Name);
				return false;
			}
		}
		return true;
	}

	/**
	 * The day's draft from a Wild Magic open pool (copies weight the odds): Size distinct cards, picked without replacement,
	 * in pool order. Deterministic in (party seed, day, hero slot), so every fight of a day sees the same deck.
	 */
	static TArray<FName> DraftSorcererDeck(const TArray<FName>& Pool, int32 Size, uint64 PartySeed, int32 Day, int32 HeroSlot)
	{
		TArray<FName> Ids;
		TArray<int32> Weights;
		for (const FName Id : Pool)
		{
			const int32 Found = Ids.IndexOfByKey(Id);
			if (Found == INDEX_NONE)
			{
				Ids.Add(Id);
				Weights.Add(1);
			}
			else
			{
				Weights[Found]++;
			}
		}
		if (Ids.Num() <= Size)
		{
			return Ids;
		}
		FSimRng Rng(PartySeed * 7919 + static_cast<uint64>(FMath::Max(0, Day)) * 131 + static_cast<uint64>(HeroSlot), 103);
		TArray<bool> Picked;
		Picked.Init(false, Ids.Num());
		int32 Total = 0;
		for (const int32 Weight : Weights)
		{
			Total += Weight;
		}
		for (int32 Pick = 0; Pick < Size && Total > 0; ++Pick)
		{
			int32 Roll = Rng.RangeInclusive(1, Total);
			for (int32 Index = 0; Index < Ids.Num(); ++Index)
			{
				if (Picked[Index])
				{
					continue;
				}
				Roll -= Weights[Index];
				if (Roll <= 0)
				{
					Picked[Index] = true;
					Total -= Weights[Index];
					break;
				}
			}
		}
		TArray<FName> Out;
		for (int32 Index = 0; Index < Ids.Num(); ++Index)
		{
			if (Picked[Index])
			{
				Out.Add(Ids[Index]);
			}
		}
		return Out;
	}

	bool ApplyToFight(const FSimPartyState& Party, const FSimCampaignRules& Rules, FSimState& State, FString& OutError)
	{
		TArray<int32> UnitIndices;
		CollectHeroUnits(State, UnitIndices);

		int32 Next = 0;
		for (const FSimHeroState& Hero : Party.Heroes)
		{
			if (!Hero.IsAlive())
			{
				continue;
			}
			if (!UnitIndices.IsValidIndex(Next))
			{
				OutError = FString::Printf(TEXT("Campaign: the fight has no hero unit for %s"), *Hero.TemplateId.ToString());
				return false;
			}
			FSimUnit& Unit = State.Units[UnitIndices[Next++]];
			if (Unit.TemplateId != Hero.TemplateId)
			{
				OutError = FString::Printf(TEXT("Campaign: hero unit %d is %s, expected %s"), Next,
					*Unit.TemplateId.ToString(), *Hero.TemplateId.ToString());
				return false;
			}
			if (Rules.SorcererDraftSize > 0 && Unit.Path == ESimPath::WildMagic && Unit.Deck.Num() > 0)
			{
				Unit.Deck = DraftSorcererDeck(Unit.Deck, Rules.SorcererDraftSize, Party.Seed, Party.Day, static_cast<int32>(&Hero - Party.Heroes.GetData()));
				// Arcane Birthright (Sam, 2026-12-03): the day's draft at the level's fixed rarities.
				FSimUnitFactory::ApplyArcaneBirthright(Unit, Party.Seed * 6271 + static_cast<uint64>(FMath::Max(0, Party.Day)) * 197
					+ static_cast<uint64>(&Hero - Party.Heroes.GetData()));
			}
			if (Rules.bExhaustCards)
			{
				// Out of the deck before StartCombat shuffles it into the draw pile.
				for (const FName CardId : Hero.Exhausted)
				{
					Unit.Deck.RemoveSingle(CardId);
				}
			}
			Unit.Stats.MaxHP = Hero.MaxHP(Rules);
			Unit.HP = FMath::Clamp(Hero.HP, 1, Unit.Stats.MaxHP);
			if (Carries(Rules, Hero) && Hero.ResourceCurrent >= 0)
			{
				// StartCombat sets ResourceCurrent from ResourceStart (-1 = full), so the carried value goes there.
				Unit.ResourceStart = FMath::Clamp(Hero.ResourceCurrent, 0, Unit.ResourceMax);
				Unit.ResourceCurrent = Unit.ResourceStart;
			}
		}
		for (int32 Removed = 0, Index = State.Units.Num() - 1; Removed < Rules.EnemiesRemoved && Index >= 0; --Index)
		{
			const FSimUnit& Unit = State.Units[Index];
			if (Unit.Team == ESimTeam::Enemy && Unit.Tier != ESimTier::Minion && Unit.Tier != ESimTier::Boss)
			{
				State.Units.RemoveAt(Index);
				++Removed;
			}
		}
		int64 RegularHPBefore = 0;
		for (const FSimUnit& Unit : State.Units)
		{
			RegularHPBefore += IsRegularEnemy(Unit) ? Unit.Stats.MaxHP : 0;
		}
		if (!ScaleEnemiesToParty(State, Rules.PartySize, OutError))
		{
			return false;
		}
		// Per-tier max HP, in hundredths of a percent so the factors multiply without early rounding.
		const int32 SizeForTable = Rules.PartySize > 0 ? Rules.PartySize : 4;
		const int32 LeaderBySize = Rules.LeaderHPPercentBySize.IsValidIndex(SizeForTable) && Rules.LeaderHPPercentBySize[SizeForTable] > 0
			? Rules.LeaderHPPercentBySize[SizeForTable] : 100;
		const int32 RegularBySize = Rules.RegularHPPercentBySize.IsValidIndex(SizeForTable) && Rules.RegularHPPercentBySize[SizeForTable] > 0
			? Rules.RegularHPPercentBySize[SizeForTable] : 100;
		int64 RegularScale = 100LL * RegularBySize;
		if (Rules.bExactEnemyBudget && Rules.PartySize > 0 && RegularHPBefore > 0)
		{
			int64 RegularHPBuilt = 0;
			for (const FSimUnit& Unit : State.Units)
			{
				RegularHPBuilt += IsRegularEnemy(Unit) ? Unit.Stats.MaxHP : 0;
			}
			if (RegularHPBuilt > 0)
			{
				// Budget / built, by total HP: the copies or cuts land on particular units, so a count alone can miss by a strong unit.
				RegularScale = RegularScale * (100LL * RegularHPBefore * Rules.PartySize + 2LL * RegularHPBuilt) / (400LL * RegularHPBuilt);
			}
		}
		for (FSimUnit& Unit : State.Units)
		{
			if (Unit.Team != ESimTeam::Enemy)
			{
				continue;
			}
			const bool bLeader = Unit.Tier == ESimTier::Elite || Unit.Tier == ESimTier::Boss;
			const auto BySize = [SizeForTable](const TArray<int32>& Table) { return Table.IsValidIndex(SizeForTable) ? Table[SizeForTable] : 0; };
			Unit.Stats.Accuracy += Rules.EnemyAccuracyBonus + BySize(bLeader ? Rules.LeaderAccuracyBySize : Rules.RegularAccuracyBySize);
			Unit.Stats.DamageBonus += Rules.EnemyDamageBonus + BySize(bLeader ? Rules.LeaderDamageBySize : Rules.RegularDamageBySize);
			int64 Scale = 100LL * FMath::Max(1, Rules.EnemyHPPercent);
			if (Unit.Tier == ESimTier::Elite)
			{
				Scale = Scale * FMath::Max(1, Rules.EliteHPPercent) / 100 * LeaderBySize / 100;
			}
			else if (Unit.Tier == ESimTier::Boss)
			{
				Scale = Scale * FMath::Max(1, Rules.BossHPPercent) / 100 * LeaderBySize / 100;
			}
			else if (IsRegularEnemy(Unit))
			{
				Scale = Scale * RegularScale / 10000;
			}
			if (Scale != 10000)
			{
				const bool bWasFull = Unit.HP >= Unit.Stats.MaxHP;
				Unit.Stats.MaxHP = FMath::Max(1, static_cast<int32>((Unit.Stats.MaxHP * Scale + 5000) / 10000));
				Unit.HP = bWasFull ? Unit.Stats.MaxHP : FMath::Min(Unit.HP, Unit.Stats.MaxHP);
			}
		}
		if (Next != UnitIndices.Num())
		{
			OutError = FString::Printf(TEXT("Campaign: the fight has %d hero units for %d living heroes"), UnitIndices.Num(), Next);
			return false;
		}
		return true;
	}

	FSimAfterFight ReadFromFight(FSimPartyState& Party, const FSimCampaignRules& Rules, const FSimState& State, ESimTeam Winner)
	{
		FSimAfterFight After;
		After.Winner = Winner;

		TArray<int32> UnitIndices;
		CollectHeroUnits(State, UnitIndices);

		int32 Next = 0;
		for (int32 HeroIndex = 0; HeroIndex < Party.Heroes.Num(); ++HeroIndex)
		{
			FSimHeroState& Hero = Party.Heroes[HeroIndex];
			if (!Hero.IsAlive() || !UnitIndices.IsValidIndex(Next))
			{
				continue;
			}
			const FSimUnit& Unit = State.Units[UnitIndices[Next++]];
			if (Unit.TemplateId != Hero.TemplateId)
			{
				continue;
			}
			if (Carries(Rules, Hero))
			{
				Hero.ResourceCurrent = FMath::Clamp(Unit.ResourceCurrent, 0, Hero.ResourceMax);
			}

			if (Winner == ESimTeam::Enemy)
			{
				Hero.HP = 0;
				Hero.bDead = true;
				After.Died.Add(HeroIndex);
				continue;
			}
			if (Unit.IsAlive())
			{
				Hero.HP = FMath::Min(Unit.HP, Hero.MaxHP(Rules));
				continue;
			}

			After.Downed.Add(HeroIndex);
			++Hero.TimesDowned;
			if (Hero.Injuries >= Rules.InjuryLimit)
			{
				Hero.HP = 0;
				Hero.bDead = true;
				After.Died.Add(HeroIndex);
			}
			else
			{
				++Hero.Injuries;
				Hero.HP = 1;
				After.Injured.Add(HeroIndex);
			}
		}
		return After;
	}

	bool IsHealingCard(const FSimCardDef& Card)
	{
		for (const FSimCardEffect& Effect : Card.Effects)
		{
			if (Effect.Type != ESimEffectType::Heal)
			{
				continue;
			}
			const bool bAlly = Effect.Who == ESimEffectWho::Target
				&& (Card.Target == ESimCardTarget::Ally || Card.Target == ESimCardTarget::AllyOrSelf);
			if (bAlly || Effect.Who == ESimEffectWho::AlliesNearSelf)
			{
				return true;
			}
		}
		return false;
	}

	/** One healing card cast after a fight by Healer, free: its Heal effects on the party state. Returns HP restored. */
	int32 CastAfterBattleHeal(FSimPartyState& Party, const FSimCampaignRules& Rules, const FSimUnit& Healer, const FSimCardDef& Card,
		int32* BoostsLeft = nullptr)
	{
		const int32 GoverningMod = Healer.Attributes.Modifier(Healer.GoverningAttribute);
		int32 Restored = 0;
		// Divine Boost (Mender): leftover uses double the dice of the first prayers cast.
		const bool bBoost = BoostsLeft && *BoostsLeft > 0 && Healer.Path == ESimPath::Redemption;
		if (bBoost)
		{
			--*BoostsLeft;
		}
		for (const FSimCardEffect& Effect : Card.Effects)
		{
			const bool bParty = Effect.Who == ESimEffectWho::AlliesNearSelf;
			if (Effect.Type != ESimEffectType::Heal || (!bParty && Effect.Who != ESimEffectWho::Target))
			{
				continue;
			}
			auto RollHeal = [&]()
			{
				double Amount = Effect.Value.Roll(Party.RecoveryRng) + (Effect.bAddModifier ? GoverningMod : 0);
				if (Healer.Path == ESimPath::Redemption && Effect.Value.IsRolled())
				{
					const FSimRange Mender = Effect.StepRange() * SimFormulas::MenderHealDice(Healer.Level);
					Amount += Mender.Roll(Party.RecoveryRng);
					if (bBoost)
					{
						Amount += (Effect.Value + Mender).Roll(Party.RecoveryRng);
					}
				}
				return FMath::Max(0, SimRange::Whole(Amount));
			};
			auto HealHero = [&](FSimHeroState& Hero, int32 Amount)
			{
				const int32 Before = Hero.HP;
				Hero.HP = FMath::Min(Hero.MaxHP(Rules), Hero.HP + Amount);
				Restored += Hero.HP - Before;
			};
			if (bParty)
			{
				for (FSimHeroState& Hero : Party.Heroes)
				{
					if (Hero.IsAlive())
					{
						HealHero(Hero, RollHeal());
					}
				}
				continue;
			}
			FSimHeroState* Neediest = nullptr;
			for (FSimHeroState& Hero : Party.Heroes)
			{
				if (Hero.IsAlive() && (!Neediest || Hero.MaxHP(Rules) - Hero.HP > Neediest->MaxHP(Rules) - Neediest->HP))
				{
					Neediest = &Hero;
				}
			}
			if (Neediest)
			{
				HealHero(*Neediest, RollHeal());
			}
		}
		return Restored;
	}

	/** Rough worth of a healing card after a fight, for picking which revealed cards to cast: average heal x heroes it reaches. */
	double AfterBattleHealValue(const FSimCardDef& Card, const FSimUnit& Healer, int32 LivingHeroes)
	{
		const int32 GoverningMod = Healer.Attributes.Modifier(Healer.GoverningAttribute);
		double Value = 0.0;
		for (const FSimCardEffect& Effect : Card.Effects)
		{
			if (Effect.Type == ESimEffectType::Heal && (Effect.Who == ESimEffectWho::Target || Effect.Who == ESimEffectWho::AlliesNearSelf))
			{
				const double One = Effect.Value.Average() + (Effect.bAddModifier ? GoverningMod : 0);
				Value += Effect.Who == ESimEffectWho::AlliesNearSelf ? One * LivingHeroes : One;
			}
		}
		return Value;
	}

	void AfterBattleHealing(FSimPartyState& Party, const FSimCampaignRules& Rules, const FSimContent& Content,
		const FSimState& State, FSimAfterFight& InOutAfter)
	{
		if (InOutAfter.Winner != ESimTeam::Party)
		{
			return;
		}
		// Foretell (Oracle): heals banked and never fired land on the most wounded hero after the fight.
		for (const FSimUnit& Oracle : State.Units)
		{
			if (!Oracle.bHero || Oracle.Team != ESimTeam::Party || !Oracle.IsAlive())
			{
				continue;
			}
			for (const FSimForetoldHeal& Banked : Oracle.Foretold)
			{
				FSimHeroState* Neediest = nullptr;
				for (FSimHeroState& Hero : Party.Heroes)
				{
					if (Hero.IsAlive() && (!Neediest || Hero.MaxHP(Rules) - Hero.HP > Neediest->MaxHP(Rules) - Neediest->HP))
					{
						Neediest = &Hero;
					}
				}
				if (!Neediest)
				{
					break;
				}
				const int32 Amount = FMath::Max(1, Banked.Value.RollWhole(Party.RecoveryRng)
					+ (Banked.bAddModifier ? Oracle.Attributes.Modifier(Oracle.GoverningAttribute) : 0)
					+ Oracle.Attributes.Modifier(ESimAttribute::Luck));
				const int32 Before = Neediest->HP;
				Neediest->HP = FMath::Min(Neediest->MaxHP(Rules), Neediest->HP + Amount);
				++InOutAfter.RecoveryCards;
				InOutAfter.RecoveryHP += Neediest->HP - Before;
			}
		}
		if (!Rules.bAfterBattleHealing)
		{
			return;
		}
		TArray<const FSimUnit*> Healers;
		for (const FSimUnit& Healer : State.Units)
		{
			// The Godtouched (a Sorcerer on the Cleric pool, batch 4) prays like a Cleric.
			if (Healer.bHero && Healer.Team == ESimTeam::Party && !Healer.bIllusion && Healer.IsAlive()
				&& (Rules.AfterBattleHealingClasses.Contains(Healer.Class) || Healer.bHolySurge))
			{
				Healers.Add(&Healer);
			}
		}
		if (Healers.Num() == 0)
		{
			return;
		}

		if (Rules.AfterBattleCardSource < 3)
		{
			for (const FSimUnit* Healer : Healers)
			{
				TArray<FName> Plays = Healer->Hand;
				if (Rules.AfterBattleCardSource >= 1)
				{
					Plays.Append(Healer->DiscardPile);
				}
				if (Rules.AfterBattleCardSource >= 2)
				{
					Plays.Append(Healer->DrawPile);
				}
				for (const FName Basic : Healer->BasicActions)
				{
					Plays.AddUnique(Basic);
				}
				int32 Boosts = Healer->DivineBoostsLeft;
				for (const FName CardId : Plays)
				{
					const FSimCardDef* Card = Content.FindCard(CardId);
					if (Card && IsHealingCard(*Card))
					{
						++InOutAfter.RecoveryCards;
						InOutAfter.RecoveryHP += CastAfterBattleHeal(Party, Rules, *Healer, *Card, &Boosts);
					}
				}
			}
			return;
		}

		// Reveal mode. Stacked Clerics: the highest level leads (first in unit order on ties), the others assist.
		TArray<const FSimUnit*> Casters = Healers;
		int32 Assist = 0;
		if (Rules.AfterBattleStacking == 1)
		{
			const FSimUnit* Leader = Healers[0];
			for (const FSimUnit* Healer : Healers)
			{
				Leader = Healer->Level > Leader->Level ? Healer : Leader;
			}
			Assist = (Healers.Num() - 1) * FMath::Max(0, Rules.AfterBattleAssistCards);
			Casters = { Leader };
		}
		const int32 Living = Party.CountLiving();
		for (const FSimUnit* Healer : Casters)
		{
			TArray<FName> Pile = Healer->Deck;
			ShuffleNames(Pile, Party.RecoveryRng);
			// The Mender reveals SimFormulas::MenderRecoveryExtraCards more (class roles rework).
			const int32 Reveal = FMath::Clamp(Healer->Level + FMath::Max(0, State.Round)
				+ Healer->Attributes.Modifier(Healer->GoverningAttribute) + Assist
				+ (Healer->Path == ESimPath::Redemption ? SimFormulas::MenderRecoveryExtraCards : 0), 0, Pile.Num());
			InOutAfter.RecoveryRevealed += Reveal;

			// (worth, card): a value array, so the sort reads the same in UE (which dereferences pointer arrays) and the shim.
			TArray<TPair<double, const FSimCardDef*>> Heals;
			for (int32 Index = 0; Index < Reveal; ++Index)
			{
				const FSimCardDef* Card = Content.FindCard(Pile[Index]);
				if (Card && IsHealingCard(*Card))
				{
					Heals.Add(TPair<double, const FSimCardDef*>(AfterBattleHealValue(*Card, *Healer, Living), Card));
				}
			}
			Heals.StableSort([](const TPair<double, const FSimCardDef*>& A, const TPair<double, const FSimCardDef*>& B)
			{
				return A.Key > B.Key;
			});
			const int32 Casts = FMath::Min(Heals.Num(), FMath::Max(1, Healer->Level));
			int32 Boosts = Healer->DivineBoostsLeft;
			for (int32 Index = 0; Index < Casts; ++Index)
			{
				++InOutAfter.RecoveryCards;
				InOutAfter.RecoveryHP += CastAfterBattleHeal(Party, Rules, *Healer, *Heals[Index].Value, &Boosts);
			}
		}
	}

	int32 ExhaustPlayedCards(FSimPartyState& Party, const FSimCampaignRules& Rules, const FSimState& State,
		const TArray<FSimEvent>& Events)
	{
		if (!Rules.bExhaustCards)
		{
			return 0;
		}
		TArray<int32> UnitIndices;
		CollectHeroUnits(State, UnitIndices);
		TMap<int32, int32> HeroByUnitId;
		int32 Next = 0;
		for (int32 HeroIndex = 0; HeroIndex < Party.Heroes.Num(); ++HeroIndex)
		{
			const FSimHeroState& Hero = Party.Heroes[HeroIndex];
			// Dead heroes still count here: they fought (ReadFromFight may have just marked them dead).
			if (UnitIndices.IsValidIndex(Next) && State.Units[UnitIndices[Next]].TemplateId == Hero.TemplateId)
			{
				HeroByUnitId.Add(State.Units[UnitIndices[Next]].Id, HeroIndex);
				++Next;
			}
		}

		int32 Count = 0;
		TMap<int32, TArray<FName>> SpentByUnit;
		for (const FSimEvent& Event : Events)
		{
			if ((Event.Type != ESimEventType::CardPlayed && Event.Type != ESimEventType::CardDiscarded) || Event.Name.IsNone())
			{
				continue;
			}
			const int32* HeroIndex = HeroByUnitId.Find(Event.SourceId);
			const FSimUnit* Unit = State.FindUnit(Event.SourceId);
			if (!HeroIndex || !Unit)
			{
				continue;
			}
			// Only deck cards, once per copy: a card reshuffled and played again this fight is still one card.
			TArray<FName>& Spent = SpentByUnit.FindOrAdd(Event.SourceId);
			int32 InDeck = 0;
			int32 AlreadySpent = 0;
			for (const FName Id : Unit->Deck) { InDeck += Id == Event.Name ? 1 : 0; }
			for (const FName Id : Spent) { AlreadySpent += Id == Event.Name ? 1 : 0; }
			if (AlreadySpent < InDeck)
			{
				Spent.Add(Event.Name);
				Party.Heroes[*HeroIndex].Exhausted.Add(Event.Name);
				++Count;
			}
		}
		return Count;
	}

	bool ShortRest(FSimPartyState& Party, const FSimCampaignRules& Rules, FString& OutError)
	{
		if (Party.IsWiped())
		{
			OutError = TEXT("Campaign: nobody is left to rest");
			return false;
		}
		if (Party.ShortRestsToday >= Rules.ShortRestsPerDay)
		{
			OutError = FString::Printf(TEXT("Campaign: %d short rests already taken today"), Party.ShortRestsToday);
			return false;
		}
		++Party.ShortRestsToday;
		for (FSimHeroState& Hero : Party.Heroes)
		{
			if (!Hero.IsAlive())
			{
				continue;
			}
			const int32 Max = Hero.MaxHP(Rules);
			Hero.HP = FMath::Min(Max, Hero.HP + PercentOfRoundedUp(Max, Rules.ShortRestHealPercent));
			if (Carries(Rules, Hero) && Hero.ResourceCurrent >= 0)
			{
				Hero.ResourceCurrent = FMath::Min(Hero.ResourceMax,
					Hero.ResourceCurrent + PercentOfRoundedUp(Hero.ResourceMax, Rules.ShortRestResourcePercent));
			}
			DrawUtility(Hero, Rules.ShortRestUtilityDraw, Rules, Party.UtilityRng);
			if (Rules.bExhaustCards && Hero.Exhausted.Num() > 0 && Rules.ShortRestRestoreSides > 0)
			{
				const int32 Restore = FMath::Min(Hero.Exhausted.Num(), Party.RecoveryRng.RangeInclusive(1, Rules.ShortRestRestoreSides));
				for (int32 Index = 0; Index < Restore; ++Index)
				{
					Hero.Exhausted.RemoveAt(Party.RecoveryRng.RangeInclusive(0, Hero.Exhausted.Num() - 1));
				}
			}
		}
		return true;
	}

	void Camp(FSimPartyState& Party, const FSimCampaignRules& Rules)
	{
		const int32 Cost = FMath::Max(0, Rules.CampSupplyCost) * Party.CountLiving();
		const bool bFed = Party.Supplies >= Cost;
		Party.Supplies = bFed ? Party.Supplies - Cost : 0;

		for (FSimHeroState& Hero : Party.Heroes)
		{
			if (!Hero.IsAlive())
			{
				continue;
			}
			if (bFed)
			{
				Hero.Injuries = FMath::Max(0, Hero.Injuries - FMath::Max(0, Rules.CampInjuriesHealed));
			}
			const int32 Max = Hero.MaxHP(Rules);
			Hero.HP = bFed ? Max : FMath::Min(Max, Hero.HP + PercentOfRoundedUp(Max, 50));
			if (Carries(Rules, Hero))
			{
				Hero.ResourceCurrent = -1;
			}
			Hero.Exhausted.Reset();
		}
		++Party.Day;
		Party.ShortRestsToday = 0;
		StartDay(Party, Rules);
	}

	void StartDay(FSimPartyState& Party, const FSimCampaignRules& Rules)
	{
		for (FSimHeroState& Hero : Party.Heroes)
		{
			Hero.UtilityHand.Reset();
			Hero.UtilityDiscard.Reset();
			Hero.UtilityDraw = Hero.UtilityDeck;
			if (!Hero.IsAlive())
			{
				continue;
			}
			ShuffleNames(Hero.UtilityDraw, Party.UtilityRng);
			DrawUtility(Hero, UtilityHandSize(Hero, Rules), Rules, Party.UtilityRng);
		}
	}

	int32 UtilityHandSize(const FSimHeroState& Hero, const FSimCampaignRules& Rules)
	{
		return FMath::Max(0, Rules.UtilityHandSize + (Hero.Trait == TinkererTrait() ? 1 : 0));
	}

	void DrawUtility(FSimHeroState& Hero, int32 Count, const FSimCampaignRules& Rules, FSimRng& Rng)
	{
		const int32 Limit = FMath::Max(Rules.MaxUtilityHand, UtilityHandSize(Hero, Rules));
		for (int32 Drawn = 0; Drawn < Count; ++Drawn)
		{
			if (Hero.UtilityDraw.Num() == 0)
			{
				if (Hero.UtilityDiscard.Num() == 0)
				{
					return;
				}
				Hero.UtilityDraw = MoveTemp(Hero.UtilityDiscard);
				Hero.UtilityDiscard.Reset();
				ShuffleNames(Hero.UtilityDraw, Rng);
			}
			const FName Card = Hero.UtilityDraw.Pop();
			if (Hero.UtilityHand.Num() < Limit)
			{
				Hero.UtilityHand.Add(Card);
			}
			else
			{
				Hero.UtilityDiscard.Add(Card);
			}
		}
	}

	bool NeedsRest(const FSimPartyState& Party, const FSimGauntletOptions& Options)
	{
		int32 HP = 0;
		int32 Max = 0;
		bool bHeroLow = false;
		for (const FSimHeroState& Hero : Party.Heroes)
		{
			if (!Hero.IsAlive())
			{
				continue;
			}
			const int32 HeroMax = Hero.MaxHP(Options.Rules);
			HP += Hero.HP;
			Max += HeroMax;
			bHeroLow |= Hero.HP * 100 < HeroMax * Options.HeroRestBelowPercent;
			bHeroLow |= Options.Rules.bExhaustCards && Options.ExhaustedRestAt > 0 && Hero.Exhausted.Num() >= Options.ExhaustedRestAt;
		}
		return bHeroLow || HP * 100 < Max * Options.RestBelowPercent;
	}

	FSimGauntletResult RunGauntlet(const FSimContent& Content, const FSimGauntletOptions& Options,
		ISimController& PartyController, ISimController& EnemyController)
	{
		FSimGauntletResult Result;
		if (Options.Scenarios.Num() == 0)
		{
			Result.Errors.Add(TEXT("Gauntlet: no scenarios"));
			return Result;
		}

		// The party's level is the first scenario's first party placement (scenarios of one level band are expected).
		int32 Level = 1;
		if (const FSimScenarioDef* First = Content.FindScenario(Options.Scenarios[0]))
		{
			for (const FSimPlacementDef& Placement : First->Placements)
			{
				if (Placement.Team == ESimTeam::Party && Placement.Level.IsSet())
				{
					Level = Placement.Level.GetValue();
					break;
				}
			}
		}

		FSimPartyState Party;
		if (!CreateParty(Content, Options.Party, Level, Options.Seed, Options.Supplies, Options.Rules, Party, Result.Errors))
		{
			return Result;
		}

		FSimFightRunner::FOptions RunOptions;
		RunOptions.MaxRounds = Options.MaxRounds;
		RunOptions.bKeepEvents = Options.Rules.bExhaustCards;
		// The encounter budget follows the campaign's party size, which defaults to the party it started with.
		FSimCampaignRules FightRules = Options.Rules;
		if (FightRules.PartySize <= 0)
		{
			FightRules.PartySize = Options.Party.Num();
		}

		const int32 FightCount = Options.MaxFights > 0 ? Options.MaxFights : Options.Scenarios.Num();
		for (int32 FightIndex = 0; FightIndex < FightCount; ++FightIndex)
		{
			const FName ScenarioId = Options.Scenarios[FightIndex % Options.Scenarios.Num()];
			const uint64 FightSeed = Options.Seed * 1000 + static_cast<uint64>(FightIndex);

			FSimState State;
			TArray<FString> BuildErrors;
			if (!FSimScenarioBuilder::Build(Content, ScenarioId, FightSeed, Party.LivingTemplateIds(), State, BuildErrors))
			{
				Result.Errors.Append(BuildErrors);
				break;
			}
			// Test decks at a rarity level: the same rolls every fight of a run (seeded by the run and the hero), so the
			// exhausted cards the party tracks keep their ids.
			if (!Options.DeckProfile.IsNone())
			{
				for (FSimUnit& Unit : State.Units)
				{
					if (Unit.bHero)
					{
						FSimRng DeckRng(Options.Seed, 9000 + static_cast<uint64>(GetTypeHash(Unit.TemplateId)));
						if (!FSimUnitFactory::ApplyDeckProfile(Content, Unit, Options.DeckProfile, DeckRng))
						{
							Result.Errors.Add(FString::Printf(TEXT("unknown deck profile '%s'"), *Options.DeckProfile.ToString()));
						}
					}
				}
				if (Result.Errors.Num() > 0)
				{
					break;
				}
			}
			FString Error;
			if (!ApplyToFight(Party, FightRules, State, Error))
			{
				Result.Errors.Add(Error);
				break;
			}

			FSimGauntletFight Fight;
			Fight.Scenario = ScenarioId;
			Fight.HeroesIn = Party.CountLiving();
			for (const FSimHeroState& Hero : Party.Heroes)
			{
				Fight.ExhaustedIn += Hero.IsAlive() ? Hero.Exhausted.Num() : 0;
			}
			Fight.ExhaustedIn /= FMath::Max(1, Fight.HeroesIn);
			for (const FSimHeroState& Hero : Party.Heroes)
			{
				if (Hero.IsAlive())
				{
					Fight.PartyHPStart += Hero.HP;
					Fight.PartyMaxHP += Hero.MaxHP(Options.Rules);
				}
			}

			const FSimFightResult FightResult = FSimFightRunner::Run(State, Content, PartyController, EnemyController, RunOptions);
			FSimAfterFight After = ReadFromFight(Party, Options.Rules, State, FightResult.Winner);
			Fight.CardsExhausted = ExhaustPlayedCards(Party, Options.Rules, State, FightResult.Events);
			AfterBattleHealing(Party, Options.Rules, Content, State, After);
			Fight.RecoveryHP = After.RecoveryHP;

			Fight.Winner = FightResult.Winner;
			Fight.Rounds = FightResult.Rounds;
			for (const FSimUnitFightStats& Stats : FightResult.UnitStats)
			{
				if (Stats.Team == ESimTeam::Party)
				{
					Fight.HealedHP += Stats.HealingDone;
					Fight.GuardGiven += Stats.GuardGiven;
					Fight.ForetellsFired += Stats.ForetellsFired;
					Fight.DownsPrevented += Stats.DownsPrevented;
					Fight.WardingPrayers += Stats.WardingPrayers;
					Fight.Redemptions += Stats.Redemptions;
					Fight.DivineBoosts += Stats.DivineBoosts;
				}
			}
			Fight.Downed = After.Downed.Num();
			Fight.Died = After.Died.Num();
			for (const FSimHeroState& Hero : Party.Heroes)
			{
				Fight.PartyHPEnd += Hero.IsAlive() ? Hero.HP : 0;
			}
			Result.FightsWon += FightResult.Winner == ESimTeam::Party ? 1 : 0;
			if (Result.FirstDeathFight == 0 && Fight.Died > 0)
			{
				Result.FirstDeathFight = FightIndex + 1;
			}

			if (Party.IsWiped())
			{
				Result.bWiped = true;
				Result.Fights.Add(Fight);
				break;
			}
			if (FightIndex + 1 < FightCount)
			{
				if (Options.CampEvery > 0 && (FightIndex + 1) % Options.CampEvery == 0)
				{
					Camp(Party, Options.Rules);
					Fight.RestAfter = 2;
				}
				else if (Options.bShortRestBetween && (Options.RestPolicy == 0 || NeedsRest(Party, Options))
					&& ShortRest(Party, Options.Rules, Error))
				{
					Fight.RestAfter = 1;
				}
			}
			Result.Fights.Add(Fight);
		}
		Result.FinalParty = Party;
		return Result;
	}
}
