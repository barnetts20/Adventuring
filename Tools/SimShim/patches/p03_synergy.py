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
# ---- Exploit Opening: Rooted / Stunned targets are open
edit(S + 'Private/SimRules.cpp', [
("""	 * Exploit Opening: the target has an opening when one of the attacker's allies is adjacent
	 * to it, when the attacker was Hidden, when the target hasn't taken a turn yet this fight, or when
	 * the attacker stands behind it (AttackerFrom: where the attacker was when it swung).
	 */
	bool RulesHasOpening(const FSimState& State, const FSimUnit& Attacker, const FSimUnit& Target, bool bAttackerWasHidden,
		const FIntPoint& AttackerFrom)
	{
		if (bAttackerWasHidden || Target.TurnsTaken == 0 || SimCombatMath::IsBehind(Target, AttackerFrom))""",
"""	 * Exploit Opening: the target has an opening when one of the attacker's allies is adjacent
	 * to it, when the attacker was Hidden, when the target hasn't taken a turn yet this fight, when
	 * the attacker stands behind it (AttackerFrom: where the attacker was when it swung), or when the
	 * target is Rooted or Stunned (synergy: the Enchanter's control sets up the Assassin).
	 */
	bool RulesHasOpening(const FSimState& State, const FSimUnit& Attacker, const FSimUnit& Target, bool bAttackerWasHidden,
		const FIntPoint& AttackerFrom)
	{
		if (bAttackerWasHidden || Target.TurnsTaken == 0 || SimCombatMath::IsBehind(Target, AttackerFrom)
			|| Target.HasStatus(ESimStatus::Rooted) || Target.HasStatus(ESimStatus::Stunned))"""),
# ---- Steady Aim: Marked or Slowed targets
("""					bPathBonus = !PathUser->Budget.bMovedThisTurn || MyHeight > TheirHeight;""",
"""					// Synergy: a Marked or Slowed target gives Steady Aim even after moving.
					bPathBonus = !PathUser->Budget.bMovedThisTurn || MyHeight > TheirHeight
						|| Original->HasStatus(ESimStatus::Marked) || Original->HasStatus(ESimStatus::Slowed);"""),
# ---- Protective Instinct covers a ranged attack's line of fire
("""		// ---- Window: attack hit (Parry, Protective Instinct, Intercept, Warding Prayer) ----
		// The target is asked first, then its allies in unit order: adjacent ones, and Clerics within Warding Prayer range.
		TArray<int32> Reactors;
		Reactors.Add(TargetId);
		for (const FSimUnit& Unit : State.Units)
		{
			const int32 Distance = FSimGrid::Distance(Unit.Position, Target->Position);
			const bool bNear = Distance <= 1 || (Unit.HasReaction(ESimReaction::WardingPrayer) && Distance <= SimFormulas::WardingPrayerRange);""",
"""		// ---- Window: attack hit (Parry, Protective Instinct, Intercept, Warding Prayer) ----
		// The target is asked first, then its allies in unit order: adjacent ones, Clerics within Warding Prayer range,
		// and for a ranged attack, Guardians next to its line of fire (Protective Instinct steps into the shot).
		TArray<FIntPoint> FireLine;
		if (!bMelee)
		{
			SimCombatMath::TraceLine(AttackerFrom, Target->Position, FireLine);
		}
		auto NextToFireLine = [&FireLine](const FIntPoint& Tile)
		{
			return FireLine.ContainsByPredicate([&Tile](const FIntPoint& Line) { return FSimGrid::Distance(Line, Tile) <= 1; });
		};
		TArray<int32> Reactors;
		Reactors.Add(TargetId);
		for (const FSimUnit& Unit : State.Units)
		{
			const int32 Distance = FSimGrid::Distance(Unit.Position, Target->Position);
			const bool bNear = Distance <= 1 || (Unit.HasReaction(ESimReaction::WardingPrayer) && Distance <= SimFormulas::WardingPrayerRange)
				|| (Unit.HasReaction(ESimReaction::ProtectiveInstinct) && NextToFireLine(Unit.Position));"""),
("""				const bool bAdjacent = FSimGrid::Distance(Reactor->Position, HitTile) <= 1;
				if (bAdjacent && !bRedirected)
				{
					if (Reactor->HasReaction(ESimReaction::ProtectiveInstinct))""",
"""				const bool bAdjacent = FSimGrid::Distance(Reactor->Position, HitTile) <= 1;
				const bool bCoversShot = NextToFireLine(Reactor->Position);
				if ((bAdjacent || bCoversShot) && !bRedirected && Reactor->HasReaction(ESimReaction::ProtectiveInstinct))
				{
					AddReactionOption(Decision.Options, ESimReaction::ProtectiveInstinct);
				}
				if (bAdjacent && !bRedirected)
				{
					if (false)"""),
])
# simplify the leftover "if (false)" block back into the Intercept-only branch
p = os.path.join(root, S + 'Private/SimRules.cpp')
s = open(p, newline='').read()
old = """				if (bAdjacent && !bRedirected)
				{
					if (false)
					{
						AddReactionOption(Decision.Options, ESimReaction::ProtectiveInstinct);
					}
					if (const FSimCardDef* Card = FindReactionCard(Content, *Reactor, ESimReaction::Intercept))"""
new = """				if (bAdjacent && !bRedirected)
				{
					if (const FSimCardDef* Card = FindReactionCard(Content, *Reactor, ESimReaction::Intercept))"""
assert s.count(old) == 1
s = s.replace(old, new)
# AttackerFrom must exist before the hit window: it does (set before the roll). Check order.
assert s.index('const FIntPoint AttackerFrom = Attacker->Position;') < s.index('SimCombatMath::TraceLine(AttackerFrom')
open(p, 'w', newline='').write(s)

edit(S + 'Private/SimController.cpp', [
("""		if (Unit.HasStatus(ESimStatus::Hidden) || Target.TurnsTaken == 0 || SimCombatMath::IsBehind(Target, From))""",
"""		if (Unit.HasStatus(ESimStatus::Hidden) || Target.TurnsTaken == 0 || SimCombatMath::IsBehind(Target, From)
			|| Target.HasStatus(ESimStatus::Rooted) || Target.HasStatus(ESimStatus::Stunned))"""),
("""	 * Exploit Opening heroes want targets with an opening (an ally of theirs next to it, it hasn't acted
	 * yet, or they'd strike from behind it from From), so they flank instead of diving alone""",
"""	 * Exploit Opening heroes want targets with an opening (an ally of theirs next to it, it hasn't acted
	 * yet, it's Rooted or Stunned, or they'd strike from behind it from From), so they flank instead of diving alone"""),
])
# ---- Guardian zone covers allies next to the Guardian
edit(S + 'Private/SimCombatMath.cpp', [
("""			if (Other.Path == ESimPath::ProtectiveInstinct && Other.Id != Target.Id && Other.Id != Attacker.Id
				&& Other.IsAlive() && !Other.HasStatus(ESimStatus::Stunned)
				&& Other.Team != Attacker.Team && Other.Team != ESimTeam::Neutral
				&& FSimGrid::Distance(Other.Position, Attacker.Position) == 1)""",
"""			// It holds an attacker standing next to the Guardian, and covers an ally standing next to it
			// (synergy: the Magus behind the Guardian).
			const bool bHoldsAttacker = FSimGrid::Distance(Other.Position, Attacker.Position) == 1;
			const bool bCoversTarget = Other.Team == Target.Team && FSimGrid::Distance(Other.Position, Target.Position) == 1;
			if (Other.Path == ESimPath::ProtectiveInstinct && Other.Id != Target.Id && Other.Id != Attacker.Id
				&& Other.IsAlive() && !Other.HasStatus(ESimStatus::Stunned)
				&& Other.Team != Attacker.Team && Other.Team != ESimTeam::Neutral
				&& (bHoldsAttacker || bCoversTarget))"""),
])
edit(S + 'Public/SimCombatMath.h', [
("""	 * Guardian's zone: Attacker stands next to a living, unstunned enemy on the Protective Instinct path
	 * who isn't Target, so the attack takes SimFormulas::GuardianZonePenalty. Bosses ignore the zone""",
"""	 * Guardian's zone: Attacker stands next to a living, unstunned enemy on the Protective Instinct path
	 * who isn't Target, or Target stands next to such a Guardian on its own side (the zone covers the
	 * Guardian's neighbours), so the attack takes SimFormulas::GuardianZonePenalty. Bosses ignore the zone"""),
])
edit(S + 'Public/SimFormulas.h', [
("""	 * Guardian's zone (Protective Instinct, tuning pass 9): an enemy standing next to a Guardian takes this
	 * penalty to hit anyone but the Guardian. Doesn't stack with Marked; the larger penalty applies.""",
"""	 * Guardian's zone (Protective Instinct, tuning pass 9): an enemy standing next to a Guardian takes this
	 * penalty to hit anyone but the Guardian, and so does any attack on an ally standing next to the Guardian.
	 * Doesn't stack with Marked; the larger penalty applies."""),
])
edit(S + 'Public/SimTypes.h', [
("""	/** Guardian path: roll against an attack on you or an adjacent ally; on a win take it at half damage and counter. */""",
"""	/**
	 * Guardian path: roll against an attack on you or an adjacent ally, or a ranged attack whose line of fire passes
	 * next to you; on a win take it at half damage and counter (if the attacker is in reach).
	 */"""),
("""	/** Assassin: once per turn, a melee hit on an enemy with an opening deals +1[W]. */""",
"""	/** Assassin: once per turn, a melee hit on an enemy with an opening (an ally next to it, Hidden, behind it, it hasn't acted, Rooted or Stunned) adds sneak dice. */"""),
("""	/** Marksman: once per turn, a ranged hit deals +1[W] if you haven't moved this turn or stand higher than the target. */""",
"""	/** Marksman: once per turn, a ranged hit deals +1[W] if you haven't moved this turn, stand higher than the target, or the target is Marked or Slowed. */"""),
])

# ---- tests
T = 'Source/AdventuringHarness/Private/Tests/'
edit(T + 'SimPathTests.cpp', [
("""	// Mode 5: the Assassin attacks from Hidden (an ambush): the opening plus one more [W].
	for (int32 Mode = 0; Mode < 6; ++Mode)""",
"""	// Mode 5: the Assassin attacks from Hidden (an ambush): the opening plus one more [W].
	// Modes 6 and 7: it has acted and nobody helps, but it's Rooted (6) or Stunned (7): control is an opening.
	for (int32 Mode = 0; Mode < 8; ++Mode)"""),
("""			else if (Mode == 5)
			{
				FSimStatusInstance Hidden;
				Hidden.Status = ESimStatus::Hidden;
				Hidden.Duration = 1;
				Hidden.SourceId = Attacker;
				State.FindUnit(Attacker)->Statuses.Add(Hidden);
			}
			return true;""",
"""			else if (Mode == 5)
			{
				FSimStatusInstance Hidden;
				Hidden.Status = ESimStatus::Hidden;
				Hidden.Duration = 1;
				Hidden.SourceId = Attacker;
				State.FindUnit(Attacker)->Statuses.Add(Hidden);
			}
			else if (Mode == 6 || Mode == 7)
			{
				FSimStatusInstance Control;
				Control.Status = Mode == 6 ? ESimStatus::Rooted : ESimStatus::Stunned;
				Control.Duration = 2;
				Control.SourceId = Attacker;
				State.FindUnit(Target)->Statuses.Add(Control);
			}
			return true;"""),
("""	// Mode 0: hasn't moved. Mode 1: moved on flat ground. Mode 2: moved, but on higher ground.
	for (int32 Mode = 0; Mode < 3; ++Mode)""",
"""	// Mode 0: hasn't moved. Mode 1: moved on flat ground. Mode 2: moved, but on higher ground.
	// Modes 3 and 4: moved on flat ground, but the target is Marked (3) or Slowed (4).
	for (int32 Mode = 0; Mode < 5; ++Mode)"""),
("""			if (Mode == 2)
			{
				State.Grid.GetTile(FIntPoint(0, 0)).Elevation = 1;
			}
			return true;""",
"""			if (Mode == 2)
			{
				State.Grid.GetTile(FIntPoint(0, 0)).Elevation = 1;
			}
			if (Mode == 3 || Mode == 4)
			{
				FSimStatusInstance Status;
				Status.Status = Mode == 3 ? ESimStatus::Marked : ESimStatus::Slowed;
				Status.Duration = 2;
				Status.SourceId = Attacker;
				State.FindUnit(Target)->Statuses.Add(Status);
			}
			return true;"""),
("""	TestFalse(TEXT("The Guardian's allies aren't held"), SimCombatMath::InGuardianZone(State, *State.FindUnit(Assassin), B));
""",
"""	TestFalse(TEXT("The Guardian's allies aren't held"), SimCombatMath::InGuardianZone(State, *State.FindUnit(Assassin), B));

	// The zone also covers an ally standing next to the Guardian, against attackers anywhere (an archer shooting the Magus behind it).
	{
		FSimState Cover = State;
		const int32 Magus = PathTestPlace(*this, Content, Cover, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(0, 0));
		const int32 Archer = PathTestPlace(*this, Content, Cover, TEXT("bandit_archer"), ESimTeam::Enemy, FIntPoint(6, 0));
		if (Magus == INDEX_NONE || Archer == INDEX_NONE)
		{
			return false;
		}
		TestTrue(TEXT("Shooting the Magus next to the Guardian"), SimCombatMath::InGuardianZone(Cover, *Cover.FindUnit(Archer), *Cover.FindUnit(Magus)));
		TestFalse(TEXT("Shooting someone away from the Guardian"), SimCombatMath::InGuardianZone(Cover, *Cover.FindUnit(Archer), *Cover.FindUnit(Berserker)));
	}
"""),
])
edit(T + 'SimReactionTests.cpp', [
("""IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimReactionInterceptTest, "Adventuring.Sim.Reactions.Intercept",""",
"""IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimReactionProtectRangedTest, "Adventuring.Sim.Reactions.ProtectiveInstinctRanged", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimReactionProtectRangedTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ReactTestLoadContent(*this, Content))
	{
		return false;
	}

	// An archer at (0,1) shoots the Magus at (7,1). Mode 0: the Guardian stands at (4,0), next to the line of fire.
	// Mode 1: it stands at (4,3), two tiles off the line, and isn't asked.
	for (int32 Mode = 0; Mode < 2; ++Mode)
	{
		bool bFound = false;
		for (uint64 Seed = 1; Seed < 400 && !bFound; ++Seed)
		{
			FSimState State;
			if (!ReactTestMakeState(*this, { TEXT("........"), TEXT("........"), TEXT("........"), TEXT("........") }, Seed, State))
			{
				return false;
			}
			const int32 Archer = ReactTestPlace(*this, Content, State, TEXT("bandit_archer"), ESimTeam::Enemy, FIntPoint(0, 1));
			const int32 Magus = ReactTestPlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(7, 1));
			const int32 Guardian = ReactTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, Mode == 0 ? FIntPoint(4, 0) : FIntPoint(4, 3));
			if (Archer == INDEX_NONE || Magus == INDEX_NONE || Guardian == INDEX_NONE)
			{
				return false;
			}
			State.FindUnit(Magus)->ResourceCurrent = 0; // no Shield
			ReactTestGiveTurn(State, Archer);

			TArray<FSimEvent> Events;
			TArray<FSimDecision> Decisions;
			ReactTestApply(State, Content, FSimCommand::MakeAttack(Archer, Magus),
				[](const FSimDecision& D) -> int32 { return ReactTestPick(D, ESimReaction::ProtectiveInstinct); }, Events, &Decisions);
			const FSimEvent* Roll = ReactTestFind(Events, ESimEventType::AttackRolled, Archer);
			if (!Roll || !Roll->bHit)
			{
				continue;
			}
			bFound = true;
			bool bAsked = false;
			for (const FSimDecision& Decision : Decisions)
			{
				bAsked |= Decision.ReactorId == Guardian && ReactTestPick(Decision, ESimReaction::ProtectiveInstinct) != INDEX_NONE;
			}
			if (Mode == 1)
			{
				TestFalse(TEXT("A Guardian away from the line of fire isn't asked"), bAsked);
				continue;
			}
			TestTrue(TEXT("The Guardian next to the line of fire is offered Protective Instinct"), bAsked);
			const FSimEvent* Instinct = ReactTestFindReaction(Events, ESimReaction::ProtectiveInstinct);
			if (TestNotNull(TEXT("Protective Instinct is reported"), Instinct) && Instinct->bHit)
			{
				const FSimEvent* Damage = ReactTestFind(Events, ESimEventType::Damaged, Archer);
				TestTrue(TEXT("Won: the Guardian takes the shot"), !Damage || Damage->TargetId == Guardian);
				const FSimStatusInstance* Taunt = State.FindUnit(Archer)->FindStatus(ESimStatus::Taunted);
				TestTrue(TEXT("Won: the archer is Taunted by the Guardian"), Taunt && Taunt->SourceId == Guardian);
			}
		}
		TestTrue(FString::Printf(TEXT("Found a seed where the archer hits (mode %d)"), Mode), bFound);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimReactionInterceptTest, "Adventuring.Sim.Reactions.Intercept","""),
])
print("ok")
