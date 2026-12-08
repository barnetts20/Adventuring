// Adventuring - headless rules core.

#include "SimRarePool.h"

#include "SimContent.h"

namespace
{
	bool IsDamageType(ESimEffectType Type)
	{
		return Type == ESimEffectType::Attack || Type == ESimEffectType::Damage || Type == ESimEffectType::Chain || Type == ESimEffectType::Missiles;
	}

	/** A Damage or Attack the card's player pays themselves (Blood Frenzy): not damage to an enemy. */
	bool HitsSelf(const FSimCardDef& Card, const FSimCardEffect& Effect)
	{
		return Effect.Who == ESimEffectWho::Self
			|| (Card.Target == ESimCardTarget::Self && !Card.Delivery.HasDelivery() && Effect.Who == ESimEffectWho::Target);
	}

	bool AppliesStatus(const FSimCardDef& Card, ESimStatus Status)
	{
		return Card.Effects.ContainsByPredicate([Status](const FSimCardEffect& Effect)
		{
			return Effect.Type == ESimEffectType::ApplyStatus && Effect.Status == Status;
		});
	}

	/** The card already carries this attack rider (rares.json "everyAttack" field name). */
	bool HasRider(const FSimCardDef& Card, FName Rider)
	{
		for (const FSimCardEffect& Effect : Card.Effects)
		{
			if ((Rider == TEXT("ricochet") && Effect.Ricochet > 0) || (Rider == TEXT("fork") && Effect.Fork > 0)
				|| (Rider == TEXT("returns") && Effect.bReturns) || (Rider == TEXT("overkill") && Effect.bOverkill)
				|| (Rider == TEXT("detonates") && Effect.bDetonates) || (Rider == TEXT("momentum") && Effect.MomentumGain > 0)
				|| (Rider == TEXT("finisher") && Effect.bMomentumFinisher))
			{
				return true;
			}
		}
		return false;
	}
}

bool SimRarePool::IsHelpfulStatus(ESimStatus Status)
{
	return Status == ESimStatus::Hidden || Status == ESimStatus::Images || Status == ESimStatus::Hasted || Status == ESimStatus::Emboldened
		|| Status == ESimStatus::Pressed || Status == ESimStatus::SixthSense || Status == ESimStatus::Covered || Status == ESimStatus::Braced
		|| Status == ESimStatus::Reflecting || Status == ESimStatus::Warded || Status == ESimStatus::Mending || Status == ESimStatus::Sheltered
		|| Status == ESimStatus::Aegis || Status == ESimStatus::Destined || Status == ESimStatus::Deflecting
		|| Status == ESimStatus::Holding || Status == ESimStatus::Spurred || Status == ESimStatus::Momentum
		|| Status == ESimStatus::Riposting || Status == ESimStatus::Counterspelling || Status == ESimStatus::Watchful;
}

FName SimRarePool::CardMode(const FSimCardDef& Card)
{
	const ESimDeliveryKind Kind = Card.Delivery.Kind;
	if (Card.Tags.Contains(FName(TEXT("Spell"))))
	{
		return FName(TEXT("spell"));
	}
	if (Kind == ESimDeliveryKind::Swing || Kind == ESimDeliveryKind::Sweep || Card.RangeKind == ESimCardRange::Melee
		|| Card.Tags.Contains(FName(TEXT("Melee"))))
	{
		return FName(TEXT("melee"));
	}
	if (Kind == ESimDeliveryKind::Shot || Kind == ESimDeliveryKind::Throw
		|| EnumHasAnyFlags(Card.RequiresWeapon, ESimWeaponTags::Ranged | ESimWeaponTags::Thrown) || Card.Tags.Contains(FName(TEXT("Ranged"))))
	{
		return FName(TEXT("ranged"));
	}
	if (Card.HasEffect(ESimEffectType::Attack))
	{
		return FName(TEXT("weapon"));
	}
	return FName(TEXT("none"));
}

TArray<FName> SimRarePool::CardRoles(const FSimCardDef& Card)
{
	TArray<FName> Roles;
	for (const FSimCardEffect& Effect : Card.Effects)
	{
		const ESimEffectType Type = Effect.Type;
		if (IsDamageType(Type) && !HitsSelf(Card, Effect))
		{
			Roles.AddUnique(TEXT("damage"));
		}
		if (Type == ESimEffectType::Heal || Type == ESimEffectType::RemoveStatus)
		{
			Roles.AddUnique(TEXT("heal"));
		}
		if (Type == ESimEffectType::Guard)
		{
			Roles.AddUnique(TEXT("guard"));
		}
		if (Type == ESimEffectType::ApplyStatus)
		{
			Roles.AddUnique(IsHelpfulStatus(Effect.Status) ? TEXT("buff") : TEXT("control"));
		}
		if (Type == ESimEffectType::Push || Type == ESimEffectType::Pull || Type == ESimEffectType::BreakIntent || Type == ESimEffectType::StripGuard
			|| Type == ESimEffectType::Purge || Type == ESimEffectType::StealCard)
		{
			Roles.AddUnique(TEXT("control"));
		}
		if (Type == ESimEffectType::Move || Type == ESimEffectType::GainMovement || Type == ESimEffectType::Swap)
		{
			Roles.AddUnique(TEXT("move"));
		}
		if (Type == ESimEffectType::CreateTerrain || Type == ESimEffectType::CreateZone || Type == ESimEffectType::CreateWall
			|| Type == ESimEffectType::Summon || Type == ESimEffectType::SummonIllusion)
		{
			Roles.AddUnique(TEXT("zone"));
		}
		if (Type == ESimEffectType::Draw || Type == ESimEffectType::GainResource || Type == ESimEffectType::GainOmen)
		{
			Roles.AddUnique(TEXT("draw"));
		}
	}
	return Roles;
}

bool SimRarePool::CardIsArea(const FSimCardDef& Card)
{
	const ESimDeliveryKind Kind = Card.Delivery.Kind;
	if (Card.Delivery.Burst > 0.0 || Kind == ESimDeliveryKind::Nova || Kind == ESimDeliveryKind::Sweep || Kind == ESimDeliveryKind::Drop
		|| Kind == ESimDeliveryKind::Spray || Kind == ESimDeliveryKind::Lob)
	{
		return true;
	}
	return Card.Effects.ContainsByPredicate([](const FSimCardEffect& Effect)
	{
		const bool bNear = Effect.Who == ESimEffectWho::EnemiesNearTarget || Effect.Who == ESimEffectWho::EnemiesNearSelf || Effect.Who == ESimEffectWho::Arc;
		return (bNear && (IsDamageType(Effect.Type) || Effect.Type == ESimEffectType::ApplyStatus || Effect.Type == ESimEffectType::Push))
			|| Effect.Type == ESimEffectType::Chain || Effect.Type == ESimEffectType::Missiles;
	});
}

bool SimRarePool::FitMatches(const FSimRareFit& Fit, const FSimCardDef& Card)
{
	const FName Mode = CardMode(Card);
	const TArray<FName> Roles = CardRoles(Card);
	if (Fit.Modes.Num() > 0 && !Fit.Modes.Contains(Mode))
	{
		return false;
	}
	if (Fit.Deliveries.Num() > 0 && !Fit.Deliveries.Contains(Card.Delivery.Kind))
	{
		return false;
	}
	if (Fit.Roles.Num() > 0 && !Fit.Roles.ContainsByPredicate([&Roles](FName Role) { return Roles.Contains(Role); }))
	{
		return false;
	}
	if (Fit.Targets.Num() > 0 && !Fit.Targets.Contains(Card.Target))
	{
		return false;
	}
	if (!Fit.Shape.IsNone() && (Fit.Shape == TEXT("area")) != CardIsArea(Card))
	{
		return false;
	}
	if (Fit.bAttack && !Card.HasEffect(ESimEffectType::Attack))
	{
		return false;
	}
	if (Fit.bWeaponAttack && (!Card.HasEffect(ESimEffectType::Attack) || Mode == TEXT("spell")))
	{
		return false;
	}
	if (Fit.bNoDamage && Roles.Contains(FName(TEXT("damage"))))
	{
		return false;
	}
	if (Card.Cost < Fit.MinCost)
	{
		return false;
	}
	if (Fit.Requires != ESimWeaponTags::None && !EnumHasAnyFlags(Card.RequiresWeapon, Fit.Requires))
	{
		return false;
	}
	if (Fit.NotEffects.ContainsByPredicate([&Card](ESimEffectType Type) { return Card.HasEffect(Type); }))
	{
		return false;
	}
	if (Fit.NotSlots.Contains(Card.Slot) || (Fit.Slots.Num() > 0 && !Fit.Slots.Contains(Card.Slot)))
	{
		return false;
	}
	return true;
}

bool SimRarePool::SharedRareFits(const FSimSharedRare& Rare, const FSimCardDef& Card, const TArray<FSimAuthoredTier>& OwnRares)
{
	if (!Rare.Fits.ContainsByPredicate([&Card](const FSimRareFit& Fit) { return FitMatches(Fit, Card); }))
	{
		return false;
	}
	if (OwnRares.ContainsByPredicate([&Rare](const FSimAuthoredTier& Own) { return Own.Name == Rare.Name; }))
	{
		return false;
	}
	for (const ESimStatus Status : Rare.AddsStatuses)
	{
		if (AppliesStatus(Card, Status)
			|| OwnRares.ContainsByPredicate([Status](const FSimAuthoredTier& Own) { return AppliesStatus(Own.Card, Status); }))
		{
			return false;
		}
	}
	for (const FName Rider : Rare.AttackRiders)
	{
		if (HasRider(Card, Rider))
		{
			return false;
		}
	}
	return !(Rare.bEcho && Card.EchoPercent > 0);
}
