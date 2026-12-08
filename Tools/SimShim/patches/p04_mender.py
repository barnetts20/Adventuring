import sys, os
root = sys.argv[1]
def edit(path, pairs):
    p = os.path.join(root, path)
    s = open(p, newline='').read()
    for old, new in pairs:
        n = s.count(old)
        assert n == 1, (path, n, old[:70])
        s = s.replace(old, new)
    open(p, 'w', newline='').write(s)
S = 'Source/AdventuringSim/'
edit(S + 'Public/SimFormulas.h', [(
"""	ADVENTURINGSIM_API int32 OverchannelCap(int32 Level);
""",
"""	ADVENTURINGSIM_API int32 OverchannelCap(int32 Level);

	/**
	 * Answered Prayer (Mender): extra dice on every heal the Mender casts, of the heal's own die. 1, 2 from level 5,
	 * 3 from level 11 (the sneak dice steps). Tuning, 16-party run: the Mender healed less than the Zealot
	 * (1.7 against 2.0 a round in Boss fights) and Mender parties won 56% of Boss fights against 81%.
	 */
	ADVENTURINGSIM_API int32 MenderHealDice(int32 Level);
""")])
edit(S + 'Private/SimFormulas.cpp', [(
"""	int32 OverchannelCap(int32 Level)
	{
		return 1 + (Level >= 5 ? 1 : 0) + (Level >= 11 ? 1 : 0);
	}
""",
"""	int32 OverchannelCap(int32 Level)
	{
		return 1 + (Level >= 5 ? 1 : 0) + (Level >= 11 ? 1 : 0);
	}

	int32 MenderHealDice(int32 Level)
	{
		return 1 + (Level >= 5 ? 1 : 0) + (Level >= 11 ? 1 : 0);
	}
""")])
edit(S + 'Private/SimCards.cpp', [
("""					SimRules::Heal(State, ActorId, UnitId, Effect.Dice.Roll(State.CombatRng) + (Effect.bAddModifier ? GoverningMod : 0), OutEvents);""",
"""					int32 HealAmount = Effect.Dice.Roll(State.CombatRng) + (Effect.bAddModifier ? GoverningMod : 0);
					if (Actor->Path == ESimPath::AnsweredPrayer && Effect.Dice.Count > 0)
					{
						HealAmount += State.CombatRng.RollDice(SimFormulas::MenderHealDice(Actor->Level), Effect.Dice.Sides);
					}
					SimRules::Heal(State, ActorId, UnitId, HealAmount, OutEvents);"""),
("""					const double Amount = Effect.Dice.Average() + (Effect.bAddModifier ? GoverningMod : 0);
					Value = FMath::Min(Amount, static_cast<double>(Unit->Stats.MaxHP - Unit->HP)) * (Unit->IsBloodied() ? 1.0 : 0.4);""",
"""					double Amount = Effect.Dice.Average() + (Effect.bAddModifier ? GoverningMod : 0);
					if (Actor.Path == ESimPath::AnsweredPrayer && Effect.Dice.Count > 0)
					{
						Amount += SimFormulas::MenderHealDice(Actor.Level) * (Effect.Dice.Sides + 1) * 0.5;
					}
					Value = FMath::Min(Amount, static_cast<double>(Unit->Stats.MaxHP - Unit->HP)) * (Unit->IsBloodied() ? 1.0 : 0.4);"""),
])
p = os.path.join(root, S + 'Private/SimCards.cpp')
s = open(p, newline='').read()
if '#include "SimFormulas.h"' not in s:
    s = s.replace('#include "SimCards.h"\n', '#include "SimCards.h"\n#include "SimFormulas.h"\n', 1)
    open(p, 'w', newline='').write(s)
edit(S + 'Private/SimUnit.cpp', [(
"""	Unit.Path = Template.Path;
	if (Unit.Path == ESimPath::ProtectiveInstinct)""",
"""	Unit.Path = Template.Path;
	if (Unit.Path == ESimPath::AnsweredPrayer)
	{
		// Mending Word is the Mender's basic heal (design doc, Cleric): usable on its turn as well as through Answered Prayer.
		Unit.BasicActions.AddUnique(FName(SimFormulas::MendingWordCardId));
	}
	if (Unit.Path == ESimPath::ProtectiveInstinct)""")])
p = os.path.join(root, S + 'Private/SimUnit.cpp')
s = open(p, newline='').read()
if '#include "SimFormulas.h"' not in s:
    s = s.replace('#include "SimUnit.h"\n', '#include "SimUnit.h"\n#include "SimFormulas.h"\n', 1)
    open(p, 'w', newline='').write(s)
edit(S + 'Private/SimController.cpp', [(
"""	// 0b. Exploit Opening: already in reach""",
"""	// 0c. Mending Word (the Mender's basic heal, a quick action): on the ally in range missing the most HP, once
	// that ally is missing at least a full heal.
	if (const FSimCardDef* Mend = AIFindBasicAction(State, Content, *Unit, ESimEffectType::Heal))
	{
		const FSimCardEffect* HealEffect = Mend->Effects.FindByPredicate([](const FSimCardEffect& Effect) { return Effect.Type == ESimEffectType::Heal; });
		const int32 FullHeal = (HealEffect ? HealEffect->Dice.Count * HealEffect->Dice.Sides : 0) + Unit->Attributes.Modifier(Unit->GoverningAttribute);
		const FSimUnit* Best = nullptr;
		for (const FSimUnit& Ally : State.Units)
		{
			const int32 Missing = Ally.Stats.MaxHP - Ally.HP;
			if (Ally.IsAlive() && Ally.Team == Unit->Team && FSimGrid::Distance(Ally.Position, Unit->Position) <= Mend->Range
				&& Missing >= FullHeal && (!Best || Missing > Best->Stats.MaxHP - Best->HP))
			{
				Best = &Ally;
			}
		}
		if (Best)
		{
			return FSimCommand::MakeBasicAction(UnitId, Mend->Id, Best->Id);
		}
	}

	// 0b. Exploit Opening: already in reach""")])
T = 'Source/AdventuringHarness/Private/Tests/'
edit(T + 'SimClassTests.cpp', [
("""	TestEqual(TEXT("Clerics have no Magus basics"), State.FindUnit(Mender)->BasicActions.Num(), 0);
""",
"""	TestEqual(TEXT("Zealots have no basic actions"), State.FindUnit(Zealot)->BasicActions.Num(), 0);
	TestTrue(TEXT("The Mender's basic action is Mending Word"), State.FindUnit(Mender)->BasicActions.Num() == 1
		&& State.FindUnit(Mender)->BasicActions.Contains(FName(SimFormulas::MendingWordCardId)));
"""),
("""		TestTrue(TEXT("AI keeps the last Mana for Shield"), AI.ChooseCommand(State, Content, Evoker).Type == ESimCommandType::EndTurn);
	}
	return true;
}""",
"""		TestTrue(TEXT("AI keeps the last Mana for Shield"), AI.ChooseCommand(State, Content, Evoker).Type == ESimCommandType::EndTurn);
	}

	// Mender: Mending Word as a basic action, with the Mender's extra heal dice; the AI uses it on a hurt ally.
	{
		const FName MendId(SimFormulas::MendingWordCardId);
		FSimState State;
		State.Grid.Init(8, 3);
		State.SeedRng(7);
		const int32 Mender = ClassTestPlace(*this, Content, State, TEXT("mender_cleric"), ESimTeam::Party, FIntPoint(0, 1));
		const int32 Ally = ClassTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(2, 1));
		const int32 Brute = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(7, 1));
		if (Mender == INDEX_NONE || Ally == INDEX_NONE || Brute == INDEX_NONE)
		{
			return false;
		}
		const FSimUnit& M = *State.FindUnit(Mender);
		const int32 SpiritMod = M.Attributes.Modifier(M.GoverningAttribute);
		const int32 Dice = 1 + SimFormulas::MenderHealDice(M.Level);

		FSimBasicAI AI;
		ClassTestGiveTurn(State, Mender);
		State.FindUnit(Mender)->Hand.Reset();
		State.FindUnit(Mender)->ResourceCurrent = 3;
		State.FindUnit(Ally)->HP = 5;
		const FSimCommand Command = AI.ChooseCommand(State, Content, Mender);
		TestTrue(TEXT("AI casts Mending Word on the hurt ally"), Command.Type == ESimCommandType::BasicAction && Command.CardId == MendId && Command.TargetId == Ally);

		TArray<FSimEvent> Events;
		TArray<FSimDecision> Decisions;
		TestTrue(TEXT("Mending Word applies"), ClassTestApply(State, Content, FSimCommand::MakeBasicAction(Mender, MendId, Ally), Events, Decisions, ClassTestPassAll));
		const FSimEvent* Healed = ClassTestFind(Events, ESimEventType::Healed, Mender);
		TestTrue(TEXT("Heals 1d4 + 1d4 (Mender) + Spirit"), Healed && Healed->Value >= Dice + SpiritMod && Healed->Value <= 4 * Dice + SpiritMod);
		TestEqual(TEXT("Costs 1 Faith, and healing an ally gives 1 back"), State.FindUnit(Mender)->ResourceCurrent, 3);
		TestTrue(TEXT("Uses the quick action"), State.FindUnit(Mender)->Budget.bQuickUsed);

		// Nobody hurt enough: no heal.
		ClassTestGiveTurn(State, Mender);
		State.FindUnit(Ally)->HP = State.FindUnit(Ally)->Stats.MaxHP - 1;
		const FSimCommand Idle = AI.ChooseCommand(State, Content, Mender);
		TestFalse(TEXT("No Mending Word on a scratch"), Idle.Type == ESimCommandType::BasicAction && Idle.CardId == MendId);
	}
	return true;
}"""),
])
edit(T + 'SimFormulaTests.cpp', [(
"""	TestEqual(TEXT("Sneak 2d6 at 1"), SimFormulas::SneakDice(1), 2);""",
"""	TestEqual(TEXT("Mender heal dice 1 at 1"), SimFormulas::MenderHealDice(1), 1);
	TestEqual(TEXT("Mender heal dice 2 at 5"), SimFormulas::MenderHealDice(5), 2);
	TestEqual(TEXT("Mender heal dice 3 at 11"), SimFormulas::MenderHealDice(11), 3);
	TestEqual(TEXT("Sneak 2d6 at 1"), SimFormulas::SneakDice(1), 2);""")])
print("ok")
