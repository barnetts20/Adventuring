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
edit(S + 'Public/SimCombatMath.h', [(
"""	ADVENTURINGSIM_API bool InGuardianZone(const FSimState& State, const FSimUnit& Attacker, const FSimUnit& Target);
""",
"""	ADVENTURINGSIM_API bool InGuardianZone(const FSimState& State, const FSimUnit& Attacker, const FSimUnit& Target);

	/**
	 * Cross-class setups that pay another class's path an extra die (design doc, Class fantasy and synergies):
	 * a Rooted or Stunned target gives the Assassin one more sneak die, a Marked or Slowed target gives the
	 * Marksman one more [W] on Steady Aim. True when Target is set up for Unit's path.
	 */
	ADVENTURINGSIM_API bool IsSetUpFor(const FSimUnit& Unit, const FSimUnit& Target);
""")])
edit(S + 'Private/SimCombatMath.cpp', [(
"""	int32 GetTauntSourceId(const FSimState& State, const FSimUnit& Unit)
	{""",
"""	bool IsSetUpFor(const FSimUnit& Unit, const FSimUnit& Target)
	{
		switch (Unit.Path)
		{
		case ESimPath::ExploitOpening: return Target.HasStatus(ESimStatus::Rooted) || Target.HasStatus(ESimStatus::Stunned);
		case ESimPath::SteadyAim:      return Target.HasStatus(ESimStatus::Marked) || Target.HasStatus(ESimStatus::Slowed);
		default:                       return false;
		}
	}

	int32 GetTauntSourceId(const FSimState& State, const FSimUnit& Unit)
	{""")])
edit(S + 'Private/SimRules.cpp', [
("""		// ---- Path bonus, once per turn: Exploit Opening sneak dice (2d6 / 3d6 at 5 / 4d6 at 11), Steady Aim +1[W],""",
"""		// ---- Path bonus, once per turn: Exploit Opening sneak dice (2d6 / 3d6 at 5 / 4d6 at 11), Steady Aim +1[W],
		// each one die more against a target another class set up (SimCombatMath::IsSetUpFor),"""),
("""					BonusDice = SimFormulas::SneakDice(PathUser->Level) + (bAttackerWasHidden ? 1 : 0);""",
"""					BonusDice = SimFormulas::SneakDice(PathUser->Level) + (bAttackerWasHidden ? 1 : 0)
						+ (SimCombatMath::IsSetUpFor(*PathUser, *Original) ? 1 : 0);"""),
("""					BonusDice = SimFormulas::PathBonusWeaponDice(PathUser->Path, PathUser->Level);""",
"""					BonusDice = SimFormulas::PathBonusWeaponDice(PathUser->Path, PathUser->Level)
						+ (SimCombatMath::IsSetUpFor(*PathUser, *Original) ? 1 : 0);"""),
])
# the Original pointer is in scope there? check
p = os.path.join(root, S + 'Private/SimRules.cpp'); s = open(p, newline='').read()
i = s.index('+ (SimCombatMath::IsSetUpFor(*PathUser, *Original) ? 1 : 0);')
assert 'const FSimUnit* Original = State.FindUnit(TargetId);' in s[i-4000:i]
# AI: targets set up for the unit's path come right after openings
edit(S + 'Private/SimController.cpp', [
("""	 * taunter if they can. Exploit Opening units take a target with an opening over a weaker one without.
	 */""",
"""	 * taunter if they can. Exploit Opening units take a target with an opening over a weaker one without,
	 * and then one an ally set up for them (SimCombatMath::IsSetUpFor) over one nobody did.
	 */"""),
("""			if (bOtherOpen != bBestOpen)
			{
				Best = bOtherOpen ? &Other : Best;
			}
			else if (Other.HP < Best->HP""",
"""			const bool bOtherSetUp = SimCombatMath::IsSetUpFor(Unit, Other);
			const bool bBestSetUp = SimCombatMath::IsSetUpFor(Unit, *Best);
			if (bOtherOpen != bBestOpen)
			{
				Best = bOtherOpen ? &Other : Best;
			}
			else if (bOtherSetUp != bBestSetUp)
			{
				Best = bOtherSetUp ? &Other : Best;
			}
			else if (Other.HP < Best->HP"""),
])
# Card value: setting up a target for an ally's path is worth that ally's extra die
edit(S + 'Private/SimCards.cpp', [(
"""						// Binding Weave: control on an enemy pays the Enchanter Mana back each turn it holds.""",
"""						// Setting the target up for an ally's path (Rooted / Stunned for an Assassin, Marked / Slowed for a
						// Marksman) is worth about that ally's extra die.
						if (bEnemy)
						{
							FSimUnit Probe = *Unit;
							FSimStatusInstance Added;
							Added.Status = Effect.Status;
							Added.Duration = Effect.Duration;
							Probe.Statuses.Add(Added);
							for (const FSimUnit& Ally : State.Units)
							{
								if (Ally.Id != Actor.Id && Ally.Team == Actor.Team && Ally.IsAlive()
									&& !SimCombatMath::IsSetUpFor(Ally, *Unit) && SimCombatMath::IsSetUpFor(Ally, Probe))
								{
									Value += 2.0;
									break;
								}
							}
						}
						// Binding Weave: control on an enemy pays the Enchanter Mana back each turn it holds.""")])
print("ok")
T = 'Source/AdventuringHarness/Private/Tests/'
edit(T + 'SimPathTests.cpp', [
("""			const int32 ExpectedDice = SimFormulas::SneakDice(1) + (Mode == 5 ? 1 : 0);""",
"""			// Hidden (mode 5) and a Rooted or Stunned target (modes 6 and 7) each add one more sneak die.
			const int32 ExpectedDice = SimFormulas::SneakDice(1) + (Mode >= 5 ? 1 : 0);"""),
("""			TestTrue(FString::Printf(TEXT("Steady Aim (mode %d) adds +1[W]"), Mode), Triggered && Triggered->Name == FName(TEXT("SteadyAim")));""",
"""			// A Marked or Slowed target (modes 3 and 4) adds one more [W].
			const int32 ExpectedDice = SimFormulas::PathBonusWeaponDice(ESimPath::SteadyAim, 1) + (Mode >= 3 ? 1 : 0);
			TestTrue(FString::Printf(TEXT("Steady Aim (mode %d) adds +%d[W]"), Mode, ExpectedDice),
				Triggered && Triggered->Name == FName(TEXT("SteadyAim")) && Triggered->Value == ExpectedDice);"""),
])
print("ok tests")
