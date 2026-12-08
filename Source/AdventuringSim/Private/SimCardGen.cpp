// Adventuring - headless rules core.

#include "SimCardGen.h"

#include "SimGeo.h"

#include "SimContent.h"
#include "SimFormulas.h"
#include "SimRng.h"
#include "Misc/Crc.h"
#include "Templates/Function.h"

namespace
{
	// ---- Pools ------------------------------------------------------------------------------------------------

	/** The Rare pool: structural modifiers that change how the card behaves. */
	enum class ERare : uint8
	{
		Keen,
		Hobbling,
		Exposing,
		Dazzling,
		Thunderous,
		Venomous,
		Piercing,
		Invigorating,
		Warding,
		Purifying,
		FarReaching,
		Efficient,
		Lingering,
		Swift,
		Elusive,
		Insightful,
		Broad,
		Arcing,
		Count,
	};

	/** The Legendary pool: smaller, and each one changes what the card is. */
	enum class ELegend : uint8
	{
		Sweeping,
		Relentless,
		Executing,
		Effortless,
		Contagious,
		Communal,
		Leeching,
		Cataclysmic,
		Rallying,
		Count,
	};

	struct FRareInfo
	{
		const TCHAR* Name;      // the modifier, and the adjective in the card's title: "Keen Sunder"
	};

	struct FLegendInfo
	{
		const TCHAR* Name;      // the modifier
		const TCHAR* Title;     // the card's title suffix: "Sunder of the Sweep"
		const TCHAR* Flavor;    // flavor text the Legendary brings
	};

	const FRareInfo& RareInfo(ERare Rare)
	{
		static const FRareInfo Infos[] = {
			{ TEXT("Keen") },
			{ TEXT("Hobbling") },
			{ TEXT("Exposing") },
			{ TEXT("Dazzling") },
			{ TEXT("Thunderous") },
			{ TEXT("Venomous") },
			{ TEXT("Piercing") },
			{ TEXT("Invigorating") },
			{ TEXT("Warding") },
			{ TEXT("Purifying") },
			{ TEXT("Far-Reaching") },
			{ TEXT("Efficient") },
			{ TEXT("Lingering") },
			{ TEXT("Swift") },
			{ TEXT("Elusive") },
			{ TEXT("Insightful") },
			{ TEXT("Broad") },
			{ TEXT("Arcing") },
		};
		static_assert(UE_ARRAY_COUNT(Infos) == static_cast<int32>(ERare::Count), "Rare pool names");
		return Infos[static_cast<int32>(Rare)];
	}

	const FLegendInfo& LegendInfo(ELegend Legend)
	{
		static const FLegendInfo Infos[] = {
			{ TEXT("Sweeping"), TEXT("the Sweep"), TEXT("One swing, and the whole line breaks.") },
			{ TEXT("Relentless"), TEXT("the Onslaught"), TEXT("It never stops at one.") },
			{ TEXT("Executing"), TEXT("the Headsman"), TEXT("Mercy is for the unwounded.") },
			{ TEXT("Effortless"), TEXT("Grace"), TEXT("Power that asks no price.") },
			{ TEXT("Contagious"), TEXT("the Contagion"), TEXT("What touches one, touches all.") },
			{ TEXT("Communal"), TEXT("Communion"), TEXT("No one is left outside the light.") },
			{ TEXT("Leeching"), TEXT("the Leech"), TEXT("The wound feeds the hand that made it.") },
			{ TEXT("Cataclysmic"), TEXT("Cataclysm"), TEXT("The sky remembers where it fell.") },
			{ TEXT("Rallying"), TEXT("the Rampart"), TEXT("Stand together, and the blow falls on stone.") },
		};
		static_assert(UE_ARRAY_COUNT(Infos) == static_cast<int32>(ELegend::Count), "Legendary pool names");
		return Infos[static_cast<int32>(Legend)];
	}

	// ---- Card shape -------------------------------------------------------------------------------------------

	int32 FirstEffect(const FSimCardDef& Card, TFunctionRef<bool(const FSimCardEffect&)> Pred)
	{
		for (int32 Index = 0; Index < Card.Effects.Num(); ++Index)
		{
			if (Pred(Card.Effects[Index]))
			{
				return Index;
			}
		}
		return INDEX_NONE;
	}

	bool HasEffect(const FSimCardDef& Card, TFunctionRef<bool(const FSimCardEffect&)> Pred)
	{
		return FirstEffect(Card, Pred) != INDEX_NONE;
	}

	bool IsAttackType(ESimEffectType Type)
	{
		return Type == ESimEffectType::Attack || Type == ESimEffectType::Chain;
	}

	bool IsDamageType(ESimEffectType Type)
	{
		return IsAttackType(Type) || Type == ESimEffectType::Damage || Type == ESimEffectType::Missiles;
	}

	bool IsAreaWho(ESimEffectWho Who)
	{
		return Who == ESimEffectWho::EnemiesNearTarget || Who == ESimEffectWho::EnemiesNearSelf || Who == ESimEffectWho::AlliesNearSelf;
	}

	bool IsSpell(const FSimCardDef& Card)
	{
		return Card.Tags.Contains(FName(TEXT("Spell")));
	}

	/** Does the Uncommon line add to this card's ranges (true), or turns, tiles and resource (false)? */
	bool IsDiceCard(const FSimCardDef& Card)
	{
		for (const FSimCardEffect& Effect : Card.Effects)
		{
			switch (Effect.Type)
			{
			case ESimEffectType::Attack:
				if (Effect.Weapon > 0.0 || Effect.Value.IsRolled())
				{
					return true; // a pure attack roll (Hush) is a status card
				}
				break;
			case ESimEffectType::Chain:
			case ESimEffectType::Missiles:
				return true;
			case ESimEffectType::Damage:
			case ESimEffectType::Heal:
			case ESimEffectType::Guard:
				if (Effect.Value.IsRolled() && Effect.Who != ESimEffectWho::Self)
				{
					return true;
				}
				break;
			default:
				break;
			}
		}
		return false;
	}

	bool IsHardControl(ESimStatus Status)
	{
		return Status == ESimStatus::Stunned || Status == ESimStatus::Asleep || Status == ESimStatus::Polymorphed
			|| Status == ESimStatus::Charmed;
	}

	FString Plural(int32 Count, const TCHAR* One, const TCHAR* Many)
	{
		return FString::Printf(TEXT("%d %s"), Count, Count == 1 ? One : Many);
	}

	FName ResourceOf(const FSimContent& Content, const FSimCardDef& Card)
	{
		if (!Card.Resource.IsNone())
		{
			return Card.Resource;
		}
		const FSimClassDef* Class = Content.FindClass(Card.Pool);
		return Class ? Class->Resource : NAME_None;
	}

	/** "Spend 2 Fury: ..." rules text after the cost changed. */
	void RewriteCost(FSimCardDef& Card, int32 OldCost)
	{
		const FString Old = FString::Printf(TEXT("Spend %d "), OldCost);
		if (!Card.Text.StartsWith(Old, ESearchCase::CaseSensitive))
		{
			return;
		}
		if (Card.Cost > 0)
		{
			Card.Text = FString::Printf(TEXT("Spend %d "), Card.Cost) + Card.Text.Mid(Old.Len());
			return;
		}
		// Free: drop "Spend N Fury: " and keep the effect.
		int32 Colon = INDEX_NONE;
		if (Card.Text.FindChar(TEXT(':'), Colon))
		{
			FString Rest = Card.Text.Mid(Colon + 1).TrimStart();
			if (Rest.Len() > 0)
			{
				Rest[0] = FChar::ToUpper(Rest[0]);
			}
			Card.Text = Rest;
		}
	}

	// ---- Uncommon: numbers ------------------------------------------------------------------------------------

	/** "+1.9-7.4 damage" for each kind the Uncommon line raised, once per distinct text. */
	void AddRangeWords(TArray<FString>& Words, const FSimRange& Added, const TCHAR* Kind)
	{
		Words.AddUnique(FString::Printf(TEXT("+%s %s"), *Added.ToString(), Kind));
	}

	/** What the Uncommon line adds to an effect: its step, scaled by quality, plus a flat part; in tenths. */
	FSimRange UncommonAdd(const FSimRange& Step, int32 Quality)
	{
		return (Step * SimCardGen::TierStepScale(1, Quality) + SimCardGen::TierFlat(1, Quality)).Tenths();
	}

	const TCHAR* KindOf(ESimEffectType Type)
	{
		switch (Type)
		{
		case ESimEffectType::Heal: return TEXT("healing");
		case ESimEffectType::Guard: return TEXT("Guard");
		default: return TEXT("damage");
		}
	}

	/** The Uncommon line: dice and flat, or turns, tiles and resource. Returns its text (empty if nothing fit). */
	FString ApplyNumbers(const FSimContent& Content, FSimCardDef& Card, int32 Quality)
	{
		if (IsDiceCard(Card))
		{
			// Every rolled effect gains one step scaled by quality (0.8 to 1.3 of a step) plus a flat part
			// (0 to 1.5): continuous, so two Uncommons of one card differ (Sam, 2026-11-30).
			TArray<FString> Words;
			int32 Missiles = 0;
			for (FSimCardEffect& Effect : Card.Effects)
			{
				switch (Effect.Type)
				{
				case ESimEffectType::Attack:
				case ESimEffectType::Chain:
					if (Effect.Value.IsRolled())
					{
						const FSimRange Added = UncommonAdd(Effect.StepRange(), Quality);
						Effect.Step = Effect.StepRange();
						Effect.Value += Added;
						AddRangeWords(Words, Added, TEXT("damage"));
					}
					else if (Effect.Weapon > 0.0 || Effect.Type == ESimEffectType::Chain)
					{
						const FSimRange Added = UncommonAdd(SimCardGen::DefaultStep, Quality);
						Effect.Value += Added;
						Effect.Step = SimCardGen::DefaultStep;
						AddRangeWords(Words, Added, TEXT("damage"));
					}
					break;
				case ESimEffectType::Missiles:
					Effect.Amount += 1;
					Missiles = 1;
					break;
				case ESimEffectType::Damage:
				case ESimEffectType::Heal:
				case ESimEffectType::Guard:
					if (Effect.Value.IsRolled())
					{
						const FSimRange Added = UncommonAdd(Effect.StepRange(), Quality);
						Effect.Step = Effect.StepRange();
						Effect.Value += Added;
						AddRangeWords(Words, Added, KindOf(Effect.Type));
					}
					break;
				default:
					break;
				}
			}
			if (Missiles > 0)
			{
				// Each missile also gains half the flat part.
				const double Each = FMath::RoundToDouble(SimCardGen::TierFlat(1, Quality) * 5.0) / 10.0;
				const int32 Idx = FirstEffect(Card, [](const FSimCardEffect& E) { return E.Type == ESimEffectType::Missiles; });
				if (Each > 0.0 && Idx != INDEX_NONE)
				{
					Card.Effects[Idx].Value += Each;
				}
				Words.Add(Each > 0.0 ? FString::Printf(TEXT("+1 missile, each +%s damage"), *SimRange::Number(Each)) : FString(TEXT("+1 missile")));
			}
			return Words.Num() > 0 ? FString::Join(Words, TEXT(", ")) + TEXT(".") : FString();
		}

		const int32 Steps = SimCardGen::TierNonDiceSteps(1, Quality);
		const double Further = SimCardGen::TierMetres(1, Quality);
		bool bChanged = false;
		int32 Turns = 0;
		double Metres = 0.0;
		int32 Gain = 0;
		int32 Draws = 0;
		for (FSimCardEffect& Effect : Card.Effects)
		{
			switch (Effect.Type)
			{
			case ESimEffectType::ApplyStatus:
				if (Effect.Duration > 0)
				{
					const int32 Add = IsHardControl(Effect.Status) ? 1 : Steps;
					Effect.Duration += Add;
					Turns = FMath::Max(Turns, Add);
					bChanged = true;
				}
				break;
			case ESimEffectType::Push:
			case ESimEffectType::Pull:
				Effect.Distance += Further;
				Metres = Further;
				bChanged = true;
				break;
			case ESimEffectType::GainResource:
				Effect.Amount += 1; // resource is worth too much to double
				Gain = 1;
				bChanged = true;
				break;
			case ESimEffectType::Draw:
				if (Effect.Amount > 0 && Steps >= 2)
				{
					Effect.Amount += 1;
					Draws = 1;
					bChanged = true;
				}
				break;
			default:
				break;
			}
		}
		bool bMoveTiles = false;
		if (!bChanged)
		{
			// A pure move: further (and more reach, for a teleport).
			for (FSimCardEffect& Effect : Card.Effects)
			{
				if (Effect.Type == ESimEffectType::Move)
				{
					Effect.Distance += Further;
					Metres = Further;
					bMoveTiles = true;
				}
			}
			if (Metres > 0.0 && Card.Target == ESimCardTarget::Tile && Card.RangeKind == ESimCardRange::Fixed)
			{
				Card.Range += Further;
			}
		}
		TArray<FString> Words;
		if (!bChanged && !bMoveTiles)
		{
			// Only ranges on yourself (a self Guard or heal): those grow instead.
			for (FSimCardEffect& Effect : Card.Effects)
			{
				if ((Effect.Type == ESimEffectType::Heal || Effect.Type == ESimEffectType::Guard) && Effect.Value.IsRolled())
				{
					const FSimRange Added = UncommonAdd(Effect.StepRange(), Quality);
					Effect.Step = Effect.StepRange();
					Effect.Value += Added;
					AddRangeWords(Words, Added, KindOf(Effect.Type));
					break;
				}
			}
		}
		if (Turns > 0) { Words.Add(FString::Printf(TEXT("its statuses last %s longer"), *Plural(Turns, TEXT("turn"), TEXT("turns")))); }
		if (Metres > 0.0) { Words.Add(FString::Printf(TEXT("%s %s further"), bMoveTiles ? TEXT("moves") : TEXT("pushes or pulls"), *SimGeo::Metres(Metres))); }
		if (Gain > 0) { Words.Add(FString::Printf(TEXT("gains 1 more %s"), *ResourceOf(Content, Card).ToString())); }
		if (Draws > 0) { Words.Add(TEXT("draws 1 more card")); }
		if (Words.Num() == 0)
		{
			return FString();
		}
		FString Out = FString::Join(Words, TEXT(", ")) + TEXT(".");
		Out[0] = FChar::ToUpper(Out[0]);
		return Out;
	}

	/** An Uncommon line for a card nothing above scaled (a pure draw, a self buff): a little Guard. */
	FString ApplyNumbersFallback(FSimCardDef& Card, int32 Quality)
	{
		FSimCardEffect Effect;
		Effect.Type = ESimEffectType::Guard;
		Effect.Who = ESimEffectWho::Self;
		Effect.Value = (FSimRange(1.0, 4.0) + SimCardGen::TierFlat(1, Quality)).Tenths();
		Effect.bAddModifier = false;
		Card.Effects.Add(Effect);
		return FString::Printf(TEXT("You gain %s Guard."), *Effect.Value.ToString());
	}

	// ---- Rare: structure --------------------------------------------------------------------------------------

	/** The single attack a card makes on its chosen enemy, if that's what it is (Arcing's shape). */
	int32 SoloAttack(const FSimCardDef& Card)
	{
		if (Card.Target != ESimCardTarget::Enemy || HasEffect(Card, [](const FSimCardEffect& E) { return E.Type == ESimEffectType::Chain || E.Type == ESimEffectType::Missiles; }))
		{
			return INDEX_NONE;
		}
		int32 Found = INDEX_NONE;
		for (int32 Index = 0; Index < Card.Effects.Num(); ++Index)
		{
			if (Card.Effects[Index].Type == ESimEffectType::Attack)
			{
				if (Found != INDEX_NONE || Card.Effects[Index].Who != ESimEffectWho::Target)
				{
					return INDEX_NONE;
				}
				Found = Index;
			}
		}
		return Found;
	}

	/** Rare modifiers that fit a card, in a fixed order the seed then shuffles. */
	TArray<ERare> FittingRares(const FSimContent& Content, const FSimCardDef& Card)
	{
		const bool bAttack = HasEffect(Card, [](const FSimCardEffect& E) { return IsAttackType(E.Type); });
		const bool bDamage = HasEffect(Card, [](const FSimCardEffect& E) { return IsDamageType(E.Type); });
		const bool bSupport = HasEffect(Card, [](const FSimCardEffect& E) { return (E.Type == ESimEffectType::Heal || E.Type == ESimEffectType::Guard) && E.Who != ESimEffectWho::Self; });
		const bool bStatus = HasEffect(Card, [](const FSimCardEffect& E) { return E.Type == ESimEffectType::ApplyStatus && E.Duration > 0; });
		const bool bMove = HasEffect(Card, [](const FSimCardEffect& E) { return E.Type == ESimEffectType::Move; });
		const bool bWalk = HasEffect(Card, [](const FSimCardEffect& E) { return E.Type == ESimEffectType::Move && !E.bJump && !E.bNoProvoke; });
		const bool bArea = HasEffect(Card, [](const FSimCardEffect& E) { return IsAreaWho(E.Who) && E.Radius > 0.0; }) || Card.Delivery.Burst > 0.0
			|| Card.Delivery.Area > 0.0 || Card.Delivery.Kind == ESimDeliveryKind::Sweep;
		const bool bResource = !ResourceOf(Content, Card).IsNone();

		TArray<ERare> Out;
		if (bAttack)
		{
			Out.Append({ ERare::Keen, ERare::Hobbling, ERare::Exposing, ERare::Dazzling, ERare::Thunderous, ERare::Venomous });
		}
		if (bDamage)
		{
			Out.Add(ERare::Piercing);
		}
		if (bResource)
		{
			Out.Add(ERare::Invigorating);
		}
		Out.Add(ERare::Warding);
		if (bSupport)
		{
			Out.Add(ERare::Purifying);
		}
		if (Card.RangeKind == ESimCardRange::Fixed && Card.Range >= SimGeo::Tiles(2) && Card.Target != ESimCardTarget::Self)
		{
			Out.Add(ERare::FarReaching);
		}
		if (Card.Cost >= 2)
		{
			Out.Add(ERare::Efficient);
		}
		if (bStatus)
		{
			Out.Add(ERare::Lingering);
		}
		if (bMove)
		{
			Out.Add(ERare::Swift);
		}
		if (bWalk)
		{
			Out.Add(ERare::Elusive);
		}
		if (!IsDiceCard(Card))
		{
			Out.Add(ERare::Insightful);
		}
		if (bArea)
		{
			Out.Add(ERare::Broad);
		}
		if (IsSpell(Card) && SoloAttack(Card) != INDEX_NONE && !Card.IsAimed())
		{
			Out.Add(ERare::Arcing);
		}
		return Out;
	}

	/** A Rare or Legendary range anywhere from its weak to its strong value, by the seed's strength (0 to 1), in tenths. */
	FSimRange StrengthRange(const FSimRange& Weak, const FSimRange& Strong, double Strength)
	{
		return FSimRange(FMath::Lerp(Weak.Min, Strong.Min, Strength), FMath::Lerp(Weak.Max, Strong.Max, Strength)).Tenths();
	}

	/** Applies a Rare modifier; returns its rules line. Whole-number values take the weak or strong value (bStrong); ranges run between them (Strength). */
	FString ApplyRare(const FSimContent& Content, FSimCardDef& Card, ERare Rare, bool bStrong, double Strength)
	{
		const int32 AttackIdx = FirstEffect(Card, [](const FSimCardEffect& E) { return IsAttackType(E.Type); });
		const FName Resource = ResourceOf(Content, Card);

		auto AddOnHit = [&Card, AttackIdx](ESimStatus Status, int32 Duration, int32 Magnitude, ESimConditionType Condition, int32 Natural)
		{
			FSimCardEffect Effect;
			Effect.Type = ESimEffectType::ApplyStatus;
			Effect.Who = Card.Effects[AttackIdx].Who;
			Effect.Radius = Card.Effects[AttackIdx].Radius;
			Effect.Status = Status;
			Effect.Duration = Duration;
			Effect.Magnitude = Magnitude;
			Effect.Condition.Type = Condition;
			Effect.Condition.Value = Natural;
			Card.Effects.Add(Effect);
		};

		switch (Rare)
		{
		case ERare::Keen:
		{
			const int32 Bonus = bStrong ? 3 : 2;
			Card.Effects[AttackIdx].Accuracy += Bonus;
			return FString::Printf(TEXT("+%d%% to hit."), Bonus * SimFormulas::PercentPerPoint);
		}
		case ERare::Hobbling:
		{
			const int32 Turns = bStrong ? 2 : 1;
			AddOnHit(ESimStatus::Slowed, Turns, 0, ESimConditionType::OnHit, 0);
			return FString::Printf(TEXT("On a hit, Slowed for %s."), *Plural(Turns, TEXT("turn"), TEXT("turns")));
		}
		case ERare::Exposing:
		{
			const int32 Turns = bStrong ? 2 : 1;
			AddOnHit(ESimStatus::Exposed, Turns, 0, ESimConditionType::OnHit, 0);
			return FString::Printf(TEXT("On a hit, Exposed for %s."), *Plural(Turns, TEXT("turn"), TEXT("turns")));
		}
		case ERare::Dazzling:
		{
			const int32 Turns = bStrong ? 2 : 1;
			AddOnHit(ESimStatus::Dazzled, Turns, 0, ESimConditionType::OnHit, 0);
			return FString::Printf(TEXT("On a hit, Dazzled for %s."), *Plural(Turns, TEXT("turn"), TEXT("turns")));
		}
		case ERare::Thunderous:
		{
			// The top 20% (strong) or 15% of rolls; the chance runs between them with the seed's strength.
			const int32 TopPercent = SimRange::Whole(FMath::Lerp(15.0, 20.0, Strength));
			AddOnHit(ESimStatus::Stunned, 1, 0, ESimConditionType::RollAtLeast, 101 - TopPercent);
			return FString::Printf(TEXT("On a high roll (top %d%%), Stunned for 1 turn."), TopPercent);
		}
		case ERare::Venomous:
		{
			const int32 Damage = bStrong ? 3 : 2;
			AddOnHit(ESimStatus::Poisoned, 2, Damage, ESimConditionType::OnHit, 0);
			return FString::Printf(TEXT("On a hit, Poisoned: %d damage a turn for 2 turns."), Damage);
		}
		case ERare::Piercing:
		{
			const int32 Armor = bStrong ? 3 : 2;
			for (FSimCardEffect& Effect : Card.Effects)
			{
				if (IsDamageType(Effect.Type))
				{
					Effect.Piercing += Armor;
				}
			}
			return FString::Printf(TEXT("Ignores %d more Armor."), Armor);
		}
		case ERare::Invigorating:
		{
			FSimCardEffect Effect;
			Effect.Type = ESimEffectType::GainResource;
			Effect.Who = ESimEffectWho::Self;
			Effect.Amount = 1;
			Effect.Condition.Type = AttackIdx != INDEX_NONE ? ESimConditionType::OnHit : ESimConditionType::Always;
			Card.Effects.Add(Effect);
			return FString::Printf(TEXT("%sain 1 %s."), AttackIdx != INDEX_NONE ? TEXT("On a hit, g") : TEXT("G"), *Resource.ToString());
		}
		case ERare::Warding:
		{
			FSimCardEffect Effect;
			Effect.Type = ESimEffectType::Guard;
			Effect.Who = ESimEffectWho::Self;
			Effect.Value = StrengthRange(FSimRange(1.0, 4.0), FSimRange(1.0, 6.0), Strength);
			Effect.bAddModifier = false;
			Card.Effects.Add(Effect);
			return FString::Printf(TEXT("You gain %s Guard."), *Effect.Value.ToString());
		}
		case ERare::Purifying:
		{
			const int32 SupportIdx = FirstEffect(Card, [](const FSimCardEffect& E) { return (E.Type == ESimEffectType::Heal || E.Type == ESimEffectType::Guard) && E.Who != ESimEffectWho::Self; });
			const ESimEffectWho Who = Card.Effects[SupportIdx].Who;
			const double Radius = Card.Effects[SupportIdx].Radius;
			for (const ESimStatus Status : { ESimStatus::Poisoned, ESimStatus::Slowed })
			{
				FSimCardEffect Effect;
				Effect.Type = ESimEffectType::RemoveStatus;
				Effect.Who = Who;
				Effect.Radius = Radius;
				Effect.Status = Status;
				Card.Effects.Add(Effect);
			}
			return TEXT("Also ends Poisoned and Slowed.");
		}
		case ERare::FarReaching:
		{
			const double Added = SimCardGen::StrengthMetres(3.0, 4.5, Strength);
			Card.Range += Added;
			return FString::Printf(TEXT("+%s range."), *SimGeo::Metres(Added));
		}
		case ERare::Efficient:
		{
			const int32 Old = Card.Cost;
			Card.Cost -= 1;
			RewriteCost(Card, Old);
			return TEXT("Costs 1 less.");
		}
		case ERare::Lingering:
			for (FSimCardEffect& Effect : Card.Effects)
			{
				if (Effect.Type == ESimEffectType::ApplyStatus && Effect.Duration > 0)
				{
					Effect.Duration += 1;
				}
			}
			return TEXT("Its statuses last 1 more turn.");
		case ERare::Swift:
		{
			const double Added = SimCardGen::StrengthMetres(1.5, 3.0, Strength);
			for (FSimCardEffect& Effect : Card.Effects)
			{
				if (Effect.Type == ESimEffectType::Move)
				{
					Effect.Distance += Added;
				}
			}
			if (Card.Target == ESimCardTarget::Tile && Card.RangeKind == ESimCardRange::Fixed)
			{
				Card.Range += Added;
			}
			return FString::Printf(TEXT("Moves %s further."), *SimGeo::Metres(Added));
		}
		case ERare::Elusive:
			for (FSimCardEffect& Effect : Card.Effects)
			{
				if (Effect.Type == ESimEffectType::Move)
				{
					Effect.bNoProvoke = true;
				}
			}
			return TEXT("Moves without provoking.");
		case ERare::Insightful:
		{
			FSimCardEffect Effect;
			Effect.Type = ESimEffectType::Draw;
			Effect.Who = ESimEffectWho::Self;
			Effect.Amount = 1;
			Card.Effects.Add(Effect);
			return TEXT("Draw a card.");
		}
		case ERare::Broad:
		{
			const double Added = SimCardGen::StrengthMetres(1.0, 2.0, Strength);
			for (FSimCardEffect& Effect : Card.Effects)
			{
				if (IsAreaWho(Effect.Who) && Effect.Radius > 0.0)
				{
					Effect.Radius += Added;
				}
				if (Effect.Type == ESimEffectType::CreateTerrain)
				{
					Effect.Radius += Added;
				}
			}
			if (Card.Delivery.Kind == ESimDeliveryKind::Sweep)
			{
				// A sweep widens: 30 to 60 degrees (from a weapon's own swing, 120, if the card names none).
				const double Degrees = FMath::RoundToDouble(FMath::Lerp(30.0, 60.0, Strength) / 5.0) * 5.0;
				Card.Delivery.Arc = FMath::Min(360.0, (Card.Delivery.Arc > 0.0 ? Card.Delivery.Arc : 120.0) + Degrees);
				return FString::Printf(TEXT("Its sweep widens to %d degrees."), FMath::RoundToInt(Card.Delivery.Arc));
			}
			if (Card.Delivery.Area > 0.0)
			{
				Card.Delivery.Area += Added; // a storm spreads wider
				return FString::Printf(TEXT("Its storm spreads %s wider."), *SimGeo::Metres(Added));
			}
			if (Card.Delivery.Burst > 0.0)
			{
				Card.Delivery.Burst += Added; // a delivered card's blast
			}
			return FString::Printf(TEXT("Its area grows by %s."), *SimGeo::Metres(Added));
		}
		case ERare::Arcing:
		{
			// Lightning Bolt into Chain Lightning: the attack jumps to the nearest enemy it hasn't hit, losing
			// SimFormulas::ChainFalloffPercent a jump. Jumps come from level (SpellLevelSteps: 1 from 5, 2 from 11).
			const int32 Idx = SoloAttack(Card);
			FSimCardEffect& Effect = Card.Effects[Idx];
			Effect.Type = ESimEffectType::Chain;
			Effect.Amount = 0;
			Effect.Radius = SimCardGen::StrengthMetres(3.0, 4.5, Strength);
			if (Effect.Weapon <= 0.0 && !Effect.Value.IsRolled())
			{
				Effect.Value = SimCardGen::DefaultStep;
			}
			return FString::Printf(TEXT("Arcs to the nearest other enemy within %s: 1 jump, 2 from level 11, each 25%% weaker."), *SimGeo::Metres(Effect.Radius));
		}
		default:
			return FString();
		}
	}

	// ---- Legendary: transformation ----------------------------------------------------------------------------

	TArray<ELegend> FittingLegends(const FSimCardDef& Card)
	{
		const bool bEnemyTarget = Card.Target == ESimCardTarget::Enemy;
		const bool bDamage = HasEffect(Card, [](const FSimCardEffect& E) { return IsDamageType(E.Type); });
		const bool bAttackOnTarget = HasEffect(Card, [](const FSimCardEffect& E) { return E.Type == ESimEffectType::Attack && E.Who == ESimEffectWho::Target; });
		const bool bWeaponOnTarget = HasEffect(Card, [](const FSimCardEffect& E) { return E.Type == ESimEffectType::Attack && E.Who == ESimEffectWho::Target && E.Weapon > 0.0; });
		const bool bChainOrMissiles = HasEffect(Card, [](const FSimCardEffect& E) { return E.Type == ESimEffectType::Chain || E.Type == ESimEffectType::Missiles; });
		const bool bAnyAttack = HasEffect(Card, [](const FSimCardEffect& E) { return IsAttackType(E.Type); });
		const bool bStatusOnTarget = HasEffect(Card, [](const FSimCardEffect& E) { return E.Type == ESimEffectType::ApplyStatus && E.Who == ESimEffectWho::Target; });
		const bool bAllySupport = (Card.Target == ESimCardTarget::Ally || Card.Target == ESimCardTarget::AllyOrSelf)
			&& HasEffect(Card, [](const FSimCardEffect& E) { return (E.Type == ESimEffectType::Heal || E.Type == ESimEffectType::Guard) && E.Who == ESimEffectWho::Target && E.Value.IsRolled(); });
		const bool bAreaBlast = HasEffect(Card, [](const FSimCardEffect& E) { return IsDamageType(E.Type) && E.Who == ESimEffectWho::EnemiesNearTarget; })
			|| (Card.Delivery.Burst > 0.0 && Card.Delivery.Area <= 0.0 && Card.Delivery.Kind != ESimDeliveryKind::Nova
				&& HasEffect(Card, [](const FSimCardEffect& E) { return IsDamageType(E.Type) && E.Who == ESimEffectWho::Target; }));

		TArray<ELegend> Out;
		// (Not on a card that already reaches its targets through a spray, a seek or a blast.)
		if (bEnemyTarget && bAttackOnTarget && !bChainOrMissiles && !IsSpell(Card) && !Card.IsAimed())
		{
			Out.Add(ELegend::Sweeping);
		}
		if (bEnemyTarget && bWeaponOnTarget && !bChainOrMissiles)
		{
			Out.Add(ELegend::Relentless);
		}
		if (bEnemyTarget && bDamage)
		{
			Out.Add(ELegend::Executing);
		}
		if (Card.Cost >= 1)
		{
			Out.Add(ELegend::Effortless);
		}
		if (bEnemyTarget && !bAnyAttack && bStatusOnTarget)
		{
			Out.Add(ELegend::Contagious);
		}
		if (bAllySupport)
		{
			Out.Add(ELegend::Communal);
		}
		if (bDamage)
		{
			Out.Add(ELegend::Leeching);
		}
		if (bAreaBlast)
		{
			Out.Add(ELegend::Cataclysmic);
		}
		Out.Add(ELegend::Rallying);
		return Out;
	}

	/** Applies a Legendary modifier; returns its rules line. */
	FString ApplyLegend(FSimCardDef& Card, ELegend Legend, bool bStrong, double Strength)
	{
		switch (Legend)
		{
		case ELegend::Sweeping:
			// Everything the card does to its target, it does to every enemy next to the target too.
			for (FSimCardEffect& Effect : Card.Effects)
			{
				if (Effect.Who == ESimEffectWho::Target && (Effect.Type == ESimEffectType::Attack || Effect.Type == ESimEffectType::Damage
					|| Effect.Type == ESimEffectType::ApplyStatus || Effect.Type == ESimEffectType::Push || Effect.Type == ESimEffectType::Pull))
				{
					Effect.Who = ESimEffectWho::EnemiesNearTarget;
					Effect.Radius = SimGeo::MeleeReach;
				}
			}
			return TEXT("Strikes every enemy next to the target as well.");
		case ELegend::Relentless:
		{
			// A second swing after everything else, only if the first one landed.
			const int32 Idx = FirstEffect(Card, [](const FSimCardEffect& E) { return E.Type == ESimEffectType::Attack && E.Who == ESimEffectWho::Target && E.Weapon > 0.0; });
			FSimCardEffect Again = Card.Effects[Idx];
			Again.Condition = FSimCardCondition();
			Again.Condition.Type = ESimConditionType::OnHit;
			Again.bHalfDamage = true;
			Again.Accuracy += bStrong ? 2 : 0;
			Card.Effects.Add(Again);
			return bStrong ? FString(TEXT("On a hit, strikes again at +10% to hit for half damage.")) : FString(TEXT("On a hit, strikes again for half damage."));
		}
		case ELegend::Executing:
		{
			FSimCardEffect Effect;
			Effect.Type = ESimEffectType::Damage;
			Effect.Who = ESimEffectWho::Target;
			Effect.Value = StrengthRange(FSimRange(2.0, 12.0), FSimRange(2.0, 16.0), Strength);
			Effect.Step = Effect.Value * 0.5;
			Effect.bAddModifier = false;
			Effect.Condition.Type = ESimConditionType::TargetBloodied;
			Card.Effects.Add(Effect);
			return FString::Printf(TEXT("A Bloodied target also takes %s damage."), *Effect.Value.ToString());
		}
		case ELegend::Effortless:
		{
			const int32 Old = Card.Cost;
			Card.Cost = 0;
			RewriteCost(Card, Old);
			return TEXT("Costs nothing.");
		}
		case ELegend::Contagious:
		{
			const double Radius = SimCardGen::StrengthMetres(1.5, 3.0, Strength);
			for (FSimCardEffect& Effect : Card.Effects)
			{
				if (Effect.Type == ESimEffectType::ApplyStatus && Effect.Who == ESimEffectWho::Target)
				{
					Effect.Who = ESimEffectWho::EnemiesNearTarget;
					Effect.Radius = Radius;
				}
			}
			return FString::Printf(TEXT("Its statuses also take every enemy within %s of the target."), *SimGeo::Metres(Radius));
		}
		case ELegend::Communal:
		{
			const double Radius = SimCardGen::StrengthMetres(3.0, 4.5, Strength);
			TArray<FSimCardEffect> Copies;
			for (const FSimCardEffect& Effect : Card.Effects)
			{
				if ((Effect.Type == ESimEffectType::Heal || Effect.Type == ESimEffectType::Guard) && Effect.Who == ESimEffectWho::Target && Effect.Value.IsRolled())
				{
					FSimCardEffect Copy = Effect;
					Copy.Who = ESimEffectWho::AlliesNearSelf;
					Copy.Radius = Radius;
					Copy.Value = (Effect.Value * 0.5).Tenths();
					Copy.Step = (Effect.StepRange() * 0.5).Tenths();
					Copy.bAddModifier = false;
					Copy.Condition = FSimCardCondition();
					Copies.Add(Copy);
				}
			}
			Card.Effects.Append(Copies);
			return FString::Printf(TEXT("You and every ally within %s also get half of it."), *SimGeo::Metres(Radius));
		}
		case ELegend::Leeching:
		{
			const bool bAttack = HasEffect(Card, [](const FSimCardEffect& E) { return IsAttackType(E.Type); });
			FSimCardEffect Effect;
			Effect.Type = ESimEffectType::Heal;
			Effect.Who = ESimEffectWho::Self;
			Effect.Value = StrengthRange(FSimRange(1.0, 6.0), FSimRange(1.0, 8.0), Strength);
			Effect.bAddModifier = false;
			Effect.Condition.Type = bAttack ? ESimConditionType::OnHit : ESimConditionType::Always;
			Card.Effects.Add(Effect);
			return FString::Printf(TEXT("%sou heal %s."), bAttack ? TEXT("On a hit, y") : TEXT("Y"), *Effect.Value.ToString());
		}
		case ELegend::Cataclysmic:
		{
			// Fireball into Meteor: a bigger blast that leaves the ground broken.
			const int32 Turns = bStrong ? 3 : 2;
			const double Added = SimCardGen::StrengthMetres(1.0, 2.0, Strength);
			double Radius = SimGeo::MeleeReach;
			for (FSimCardEffect& Effect : Card.Effects)
			{
				if (Effect.Who == ESimEffectWho::EnemiesNearTarget)
				{
					Effect.Radius += Added;
					Radius = FMath::Max(Radius, Effect.Radius);
				}
			}
			if (Card.Delivery.Burst > 0.0)
			{
				// A delivered blast (Fireball's lob, a strike from above) grows the same way.
				Card.Delivery.Burst += Added;
				Radius = FMath::Max(Radius, Card.Delivery.Burst);
			}
			FSimCardEffect Scar;
			Scar.Type = ESimEffectType::CreateTerrain;
			Scar.Terrain = ESimTerrain::Difficult;
			Scar.Radius = Radius;
			Scar.Duration = Turns;
			Card.Effects.Add(Scar);
			return FString::Printf(TEXT("Its blast grows by %s and leaves Difficult ground for %d turns."), *SimGeo::Metres(Added), Turns);
		}
		case ELegend::Rallying:
		{
			FSimCardEffect Effect;
			Effect.Type = ESimEffectType::Guard;
			Effect.Who = ESimEffectWho::AlliesNearSelf;
			Effect.Radius = SimCardGen::StrengthMetres(3.0, 4.5, Strength);
			Effect.Value = StrengthRange(FSimRange(1.0, 6.0), FSimRange(1.0, 8.0), Strength);
			Effect.bAddModifier = false;
			Card.Effects.Add(Effect);
			return FString::Printf(TEXT("You and every ally within %s gain %s Guard."), *SimGeo::Metres(Effect.Radius), *Effect.Value.ToString());
		}
		default:
			return FString();
		}
	}

	/**
	 * The seed's pick from a pool, and its strength: a real number from 0 to 1 that sets where the modifier's ranges
	 * fall between weak and strong; whole-number values take the strong value at SimCardGen::StrongFraction and up.
	 * Shuffles with the seed so the order is fixed.
	 */
	template <typename T>
	bool PickFromSeed(TArray<T> Fitting, int32 Seed, uint64 Stream, T& OutPick, bool& bOutStrong, double& OutStrength)
	{
		if (Fitting.Num() == 0)
		{
			return false;
		}
		FSimRng Order(static_cast<uint64>(Seed) + 1, Stream);
		for (int32 Index = Fitting.Num() - 1; Index > 0; --Index)
		{
			Fitting.Swap(Index, Order.RangeInclusive(0, Index));
		}
		OutPick = Fitting[0];
		OutStrength = Order.NextUnit();
		bOutStrong = OutStrength >= SimCardGen::StrongFraction;
		return true;
	}

	/**
	 * A card without Legendaries of its own still has just 3 (Sam 2026-12-02, collecting): the 3 of the fitting shared
	 * Legendaries that rank first for this card id, in a fixed order the id decides.
	 */
	template <typename T>
	TArray<T> CardsOwnThree(TArray<T> Fitting, FName BaseId)
	{
		const uint32 IdHash = FCrc::StrCrc32(*BaseId.ToString().ToLower());
		Fitting.Sort([IdHash](const T& A, const T& B)
		{
			const uint32 HashA = HashCombine(IdHash, ::GetTypeHash(static_cast<int32>(A)) * 2654435761u);
			const uint32 HashB = HashCombine(IdHash, ::GetTypeHash(static_cast<int32>(B)) * 2654435761u);
			return HashA != HashB ? HashA < HashB : static_cast<int32>(A) < static_cast<int32>(B);
		});
		if (Fitting.Num() > 3)
		{
			Fitting.SetNum(3);
		}
		return Fitting;
	}

	bool ParseInt(const FString& Text, int32& Out)
	{
		Out = 0;
		if (Text.IsEmpty() || Text.Len() > 6)
		{
			return false;
		}
		for (int32 Index = 0; Index < Text.Len(); ++Index)
		{
			const TCHAR Digit = Text[Index];
			if (Digit < TEXT('0') || Digit > TEXT('9'))
			{
				return false;
			}
			Out = Out * 10 + (Digit - TEXT('0'));
		}
		return true;
	}
}

double SimCardGen::QualityFraction(int32 Quality)
{
	return FMath::Clamp((Quality - 1) / 99.0, 0.0, 1.5);
}

double SimCardGen::TierStepScale(int32 Tier, int32 Quality)
{
	return Tier >= 1 ? UncommonStepLow + (UncommonStepHigh - UncommonStepLow) * QualityFraction(Quality) : 0.0;
}

double SimCardGen::TierFlat(int32 Tier, int32 Quality)
{
	return Tier >= 1 ? UncommonFlatHigh * QualityFraction(Quality) : 0.0;
}

int32 SimCardGen::TierNonDiceSteps(int32 Tier, int32 Quality)
{
	return Tier >= 1 ? 1 + (Quality >= QualityTop ? 1 : 0) : 0;
}

double SimCardGen::TierMetres(int32 Tier, int32 Quality)
{
	if (Tier < 1)
	{
		return 0.0;
	}
	return FMath::RoundToDouble(SimGeo::TileSize * (0.8 + 0.9 * QualityFraction(Quality)) * 10.0) / 10.0;
}

double SimCardGen::StrengthMetres(double Weak, double Strong, double Strength)
{
	return FMath::RoundToDouble((Weak + (Strong - Weak) * FMath::Clamp(Strength, 0.0, 1.0)) * 10.0) / 10.0;
}

FName SimCardGen::InstanceId(FName BaseId, int32 Tier, int32 Quality, int32 Seed)
{
	return FName(*FString::Printf(TEXT("%s~%d.%d.%d"), *BaseId.ToString(), Tier, Quality, Seed));
}

bool SimCardGen::ParseInstanceId(FName Id, FName& OutBaseId, int32& OutTier, int32& OutQuality, int32& OutSeed)
{
	const FString Text = Id.ToString();
	FString BasePart;
	FString Rest;
	if (!Text.Split(TEXT("~"), &BasePart, &Rest) || BasePart.IsEmpty())
	{
		return false;
	}
	FString TierPart;
	FString QualityPart;
	FString SeedPart;
	FString Tail;
	if (!Rest.Split(TEXT("."), &TierPart, &Tail) || !Tail.Split(TEXT("."), &QualityPart, &SeedPart))
	{
		return false;
	}
	if (!ParseInt(TierPart, OutTier) || !ParseInt(QualityPart, OutQuality) || !ParseInt(SeedPart, OutSeed))
	{
		return false;
	}
	OutBaseId = FName(*BasePart);
	return OutTier >= 1 && OutTier <= 3;
}

FName SimCardGen::CardForTier(const FSimContent& Content, FName BaseId, int32 Tier, int32 Quality, int32 Seed)
{
	const FSimCardDef* Base = Content.FindCard(BaseId);
	if (!Base)
	{
		return NAME_None;
	}
	if (!Base->VariantOf.IsNone())
	{
		BaseId = Base->VariantOf;
	}
	if (Tier <= 0)
	{
		return BaseId;
	}
	// A card with its own hand-written Rares / Legendary (deck pass) rolls from those; older variant cards stand aside.
	const FSimAuthoredRarity* Authored = Content.AuthoredRarity.Find(BaseId);
	const bool bAuthored = Authored && (Authored->Rares.Num() > 0 || Authored->Legendaries.Num() > 0);
	if (const FSimCardDef* Written = bAuthored ? nullptr : Content.FindVariant(BaseId, Tier))
	{
		return Written->Id;
	}
	return InstanceId(BaseId, FMath::Min(Tier, 3), FMath::Max(1, Quality), FMath::Clamp(Seed, 0, MaxSeed));
}

int32 SimCardGen::GenerateLegendary(const FSimContent& Content, FName BaseId, const FString& Name, int32 Quality, FSimCardDef& Out)
{
	for (int32 Seed = 1; Seed <= 256; ++Seed)
	{
		if (Generate(Content, BaseId, 3, Quality, Seed, Out) && Out.TierLines.Num() > 2 && Out.TierLines.Last().Modifier == Name)
		{
			return Seed;
		}
	}
	return INDEX_NONE;
}

bool SimCardGen::Generate(const FSimContent& Content, FName BaseId, int32 Tier, int32 Quality, int32 Seed, FSimCardDef& Out)
{
	const FSimCardDef* Base = Content.FindCard(BaseId);
	if (!Base || Tier < 1 || Tier > 3)
	{
		return false;
	}
	if (!Base->VariantOf.IsNone())
	{
		BaseId = Base->VariantOf;
		Base = Content.FindCard(BaseId);
		if (!Base)
		{
			return false;
		}
	}
	// A card with its own Rare options and Legendary (deck rework, Sam 2026-12-02): the seed picks one of its Rares (the
	// Legendary keeps the Rare it grew from), and the Uncommon numbers go on top. Cards without them use the shared pools.
	const FSimAuthoredRarity* Authored = Content.AuthoredRarity.Find(BaseId);
	const int32 AuthoredRares = Authored ? Authored->Rares.Num() : 0;
	const int32 AuthoredLegends = Authored ? Authored->Legendaries.Num() : 0;

	// Build on the best hand-written tier at or below this one; generated lines stack on top of it. Older variant cards
	// (Ice Storm, Meteor, the roars) stand aside once the card has its own Rares / Legendary.
	const FSimCardDef* Source = Base;
	int32 SourceTier = 0;
	for (int32 Below = Tier; Below >= 1 && AuthoredRares + AuthoredLegends == 0; --Below)
	{
		if (const FSimCardDef* Written = Content.FindVariant(BaseId, Below))
		{
			Source = Written;
			SourceTier = Below;
			break;
		}
	}
	if (SourceTier < 2 && ((Tier == 2 && AuthoredRares > 0) || (Tier >= 3 && (AuthoredRares > 0 || AuthoredLegends > 0))))
	{
		FSimRng Order(static_cast<uint64>(Seed) + 1, 7);
		// The seed picks the Rare, then (separately) which of the card's Legendaries grows from it.
		const int32 Pick = Order.RangeInclusive(0, Authored->Bases() - 1);
		const int32 Kind = Authored->LegendaryKinds > 0 ? Order.RangeInclusive(0, Authored->LegendaryKinds - 1) : 0;
		const FSimAuthoredTier* Rare = Authored->Rares.IsValidIndex(Pick) ? &Authored->Rares[Pick] : nullptr;
		const FSimAuthoredTier* Legend = Tier >= 3 && AuthoredLegends > 0 ? Authored->Legendary(Kind, Pick) : nullptr;
		Out = Legend ? Legend->Card : (Rare ? Rare->Card : *Source);
		Out.Id = InstanceId(BaseId, Tier, Quality, Seed);
		Out.VariantOf = BaseId;
		Out.Number = Base->Number;
		Out.Rarity = FName(SimFormulas::RarityName(Tier));
		Out.Text = Source->Text;
		Out.Flavor = Source->Flavor;
		Out.TierLines.Reset();
		{
			FSimCardTierLine& Line = Out.TierLines.AddDefaulted_GetRef();
			Line.Tier = 1;
			Line.Modifier = TEXT("Numbers");
			Line.Text = ApplyNumbers(Content, Out, Quality);
			if (Line.Text.IsEmpty())
			{
				Line.Text = ApplyNumbersFallback(Out, Quality);
			}
		}
		if (Rare)
		{
			FSimCardTierLine& Line = Out.TierLines.AddDefaulted_GetRef();
			Line.Tier = 2;
			Line.Modifier = Rare->Name;
			Line.Text = Rare->Text;
		}
		if (Legend)
		{
			FSimCardTierLine& Line = Out.TierLines.AddDefaulted_GetRef();
			Line.Tier = 3;
			Line.Modifier = Legend->Name;
			Line.Text = Legend->Text;
			Out.Name = Legend->Name;
			if (!Legend->Flavor.IsEmpty())
			{
				Out.Flavor = Legend->Flavor;
			}
			return true;
		}
		Out.Name = Rare ? Rare->Name + TEXT(" ") + Source->Name : Source->Name;
		if (Tier < 3)
		{
			return true;
		}
		// A Legendary of a card that has Rares of its own but no Legendary: the shared pool's.
		ELegend SharedLegend = ELegend::Rallying;
		bool bStrong = false;
		double Strength = 0.0;
		if (PickFromSeed(CardsOwnThree(FittingLegends(Out), BaseId), Seed, 13, SharedLegend, bStrong, Strength))
		{
			FSimCardTierLine& Line = Out.TierLines.AddDefaulted_GetRef();
			Line.Tier = 3;
			Line.Modifier = LegendInfo(SharedLegend).Name;
			Line.bStrong = bStrong;
			Line.Text = ApplyLegend(Out, SharedLegend, bStrong, Strength);
			Out.Name += FString(TEXT(" of ")) + LegendInfo(SharedLegend).Title;
			if (Out.Flavor.IsEmpty())
			{
				Out.Flavor = LegendInfo(SharedLegend).Flavor;
			}
		}
		return true;
	}

	Out = *Source;
	Out.Id = InstanceId(BaseId, Tier, Quality, Seed);
	Out.VariantOf = BaseId;
	Out.Number = Base->Number;
	Out.Rarity = FName(SimFormulas::RarityName(Tier));
	Out.TierLines.Reset();

	FString Prefix;
	FString Suffix;
	if (SourceTier < 1 && Tier >= 1)
	{
		FSimCardTierLine& Line = Out.TierLines.AddDefaulted_GetRef();
		Line.Tier = 1;
		Line.Modifier = TEXT("Numbers");
		Line.Text = ApplyNumbers(Content, Out, Quality);
		if (Line.Text.IsEmpty())
		{
			Line.Text = ApplyNumbersFallback(Out, Quality);
		}
	}
	if (SourceTier < 2 && Tier >= 2)
	{
		// Rare: fit is read from the card as written, so every tier of one seed agrees on it.
		ERare Rare = ERare::Warding;
		bool bStrong = false;
		double Strength = 0.0;
		if (PickFromSeed(FittingRares(Content, *Source), Seed, 7, Rare, bStrong, Strength))
		{
			FSimCardTierLine& Line = Out.TierLines.AddDefaulted_GetRef();
			Line.Tier = 2;
			Line.Modifier = RareInfo(Rare).Name;
			Line.bStrong = bStrong;
			Line.Text = ApplyRare(Content, Out, Rare, bStrong, Strength);
			Prefix = FString(RareInfo(Rare).Name) + TEXT(" ");
		}
	}
	if (SourceTier < 3 && Tier >= 3)
	{
		// Legendary: fit is read after the Rare line (an Arcing bolt is a chain now, so it can't also sweep).
		ELegend Legend = ELegend::Rallying;
		bool bStrong = false;
		double Strength = 0.0;
		if (PickFromSeed(CardsOwnThree(FittingLegends(Out), BaseId), Seed, 13, Legend, bStrong, Strength))
		{
			FSimCardTierLine& Line = Out.TierLines.AddDefaulted_GetRef();
			Line.Tier = 3;
			Line.Modifier = LegendInfo(Legend).Name;
			Line.bStrong = bStrong;
			Line.Text = ApplyLegend(Out, Legend, bStrong, Strength);
			Suffix = FString(TEXT(" of ")) + LegendInfo(Legend).Title;
			if (Out.Flavor.IsEmpty())
			{
				Out.Flavor = LegendInfo(Legend).Flavor;
			}
		}
	}
	Out.Name = Prefix + Source->Name + Suffix;
	return true;
}

void SimCardGen::ModifierNames(const FSimContent& Content, FName CardId, FString& OutRare, FString& OutLegendary)
{
	OutRare.Reset();
	OutLegendary.Reset();
	if (const FSimCardDef* Card = Content.FindCard(CardId))
	{
		for (const FSimCardTierLine& Line : Card->TierLines)
		{
			if (Line.Tier == 2) { OutRare = Line.Modifier; }
			if (Line.Tier == 3) { OutLegendary = Line.Modifier; }
		}
	}
}

void SimCardGen::AllModifierNames(TArray<FString>& OutRare, TArray<FString>& OutLegendary)
{
	OutRare.Reset();
	OutLegendary.Reset();
	for (int32 Index = 0; Index < static_cast<int32>(ERare::Count); ++Index)
	{
		OutRare.Add(RareInfo(static_cast<ERare>(Index)).Name);
	}
	for (int32 Index = 0; Index < static_cast<int32>(ELegend::Count); ++Index)
	{
		OutLegendary.Add(LegendInfo(static_cast<ELegend>(Index)).Name);
	}
}

SimCardGen::FSimCardDrop SimCardGen::RollDrop(FSimRng& Rng, int32 LuckModifier)
{
	FSimCardDrop Drop;
	Drop.Tier = SimFormulas::DeckRollTier(Rng.RollPercent(), LuckModifier);
	Drop.Quality = RollQuality(Rng, LuckModifier);
	Drop.Seed = Rng.RangeInclusive(0, MaxSeed);
	return Drop;
}

int32 SimCardGen::RollQuality(FSimRng& Rng, int32 LuckModifier)
{
	return FMath::Max(1, Rng.RollPercent() + QualityPerLuck * LuckModifier);
}

SimCardGen::FSimCardDrop SimCardGen::RollDropAtTier(FSimRng& Rng, int32 Tier, int32 LuckModifier)
{
	FSimCardDrop Drop;
	Drop.Tier = FMath::Clamp(Tier, 0, 3);
	Drop.Quality = RollQuality(Rng, LuckModifier);
	Drop.Seed = Rng.RangeInclusive(0, MaxSeed);
	return Drop;
}
