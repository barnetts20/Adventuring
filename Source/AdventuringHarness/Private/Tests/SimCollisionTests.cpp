// Adventuring - headless sim tests: collision combat (Sam, 2026-12-01). No hit roll: shots are traced from the
// shooter with an aim error, swings sweep an arc, blasts reach whoever has a clear line, and what is touched is struck.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimCardDefs.h"
#include "SimCards.h"
#include "SimCombat.h"
#include "SimCombatMath.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimController.h"
#include "SimDelivery.h"
#include "SimFormulas.h"
#include "SimGeo.h"
#include "SimGrid.h"
#include "SimRng.h"
#include "SimState.h"
#include "SimUnit.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	bool HitTestLoadContent(FAutomationTestBase& Test, FSimContent& OutContent)
	{
		TArray<FString> Errors;
		const bool bLoaded = FSimContentLoader::LoadFromDirectory(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")), OutContent, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return bLoaded;
	}

	/** A bare unit with a radius, at a point. */
	int32 HitTestBody(FSimState& State, const FSimPos& At, ESimTeam Team, double Radius = 0.4)
	{
		FSimUnit Unit;
		Unit.Name = TEXT("Body");
		Unit.Team = Team;
		Unit.Position = At;
		Unit.Radius = Radius;
		Unit.HP = 100;
		Unit.Stats.MaxHP = 100;
		FString Error;
		return State.AddUnit(Unit, Error);
	}

	int32 HitTestPlace(FAutomationTestBase& Test, const FSimContent& Content, FSimState& State, const TCHAR* TemplateId, ESimTeam Team, const FSimPos& At)
	{
		const FSimUnitTemplate* Template = Content.FindUnit(FName(TemplateId));
		if (!Template)
		{
			Test.AddError(FString::Printf(TEXT("Missing unit template '%s'"), TemplateId));
			return INDEX_NONE;
		}
		FSimUnit Unit;
		TArray<FString> Errors;
		if (!FSimUnitFactory::Build(Content, *Template, 0, Unit, Errors))
		{
			for (const FString& Error : Errors)
			{
				Test.AddError(Error);
			}
			return INDEX_NONE;
		}
		Unit.Team = Team;
		Unit.Position = At;
		Unit.Stats.MaxHP = 500;
		Unit.HP = 500;
		FString PlaceError;
		return State.AddUnit(Unit, PlaceError);
	}

	void HitTestGiveTurn(FSimState& State, int32 UnitId)
	{
		State.bCombatStarted = true;
		State.bCombatOver = false;
		State.Round = 2;
		State.InitiativeOrder.Reset();
		State.InitiativeOrder.Add(UnitId);
		for (const FSimUnit& Unit : State.Units)
		{
			if (Unit.Id != UnitId)
			{
				State.InitiativeOrder.Add(Unit.Id);
			}
		}
		State.GroupStart = 0;
		State.GroupEnd = 1;
		for (FSimUnit& Unit : State.Units)
		{
			Unit.Budget = FSimTurnBudget();
			Unit.Budget.MoveLeft = Unit.Stats.Speed;
			Unit.TurnsTaken = 2;
		}
	}

	bool HitTestApply(FSimState& State, const FSimContent& Content, const FSimCommand& Command, TArray<FSimEvent>& OutEvents)
	{
		FString Error;
		return SimCombat::ApplyCommand(State, Content, Command, OutEvents, Error);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCollisionShotTest, "Adventuring.Sim.Collision.Shots", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCollisionShotTest::RunTest(const FString& Parameters)
{
	// The aim error is set so a medium target 6 m off is struck as often as the old hit chance said.
	for (const int32 Accuracy : { 0, 4, 8 })
	{
		const double Error = SimDelivery::AimErrorRadians(Accuracy);
		const double Expected = SimCombatMath::HitChancePercent(Accuracy, SimFormulas::AimReferenceEvasion) / 100.0;
		TestTrue(FString::Printf(TEXT("Accuracy %d: 6 m odds match the old hit chance"), Accuracy),
			FMath::Abs(SimDelivery::ShotChance(Error, SimFormulas::AimReferenceDistance, SimFormulas::AimReferenceRadius) - Expected) < 0.01);
		TestTrue(TEXT("Closer is surer"), SimDelivery::ShotChance(Error, 3.0, 0.4) > Expected);
		TestTrue(TEXT("Bigger is surer"), SimDelivery::ShotChance(Error, 6.0, 0.6) > Expected);
		TestTrue(TEXT("Further is harder"), SimDelivery::ShotChance(Error, 12.0, 0.4) < Expected);
	}
	TestTrue(TEXT("Better accuracy aims steadier"), SimDelivery::AimErrorRadians(8) < SimDelivery::AimErrorRadians(0));
	TestTrue(TEXT("Dazzled doubles the error"), FMath::IsNearlyEqual(SimDelivery::AimErrorRadians(4, 1.0, true), 2.0 * SimDelivery::AimErrorRadians(4), 1.0e-9));

	// A dead-steady shot down a row: the first body on the line takes it, friend or foe.
	FSimState State;
	State.Grid.Init(SimGeo::Tiles(12), SimGeo::Tiles(3));
	const int32 Shooter = HitTestBody(State, FSimPos(1.0, 2.25), ESimTeam::Party);
	const int32 Friend = HitTestBody(State, FSimPos(4.0, 2.25), ESimTeam::Party);
	const int32 Foe = HitTestBody(State, FSimPos(8.0, 2.25), ESimTeam::Enemy);
	const int32 Behind = HitTestBody(State, FSimPos(10.0, 2.25), ESimTeam::Enemy);
	FSimRng Rng(1);
	TArray<int32> Struck;
	FSimTrace Trace = SimDelivery::Shoot(State, *State.FindUnit(Shooter), State.FindUnit(Foe)->Position, 9.0, 1.0e-6, Rng, Struck);
	TestEqual(TEXT("The friend in the way takes the shot"), Trace.UnitId, Friend);
	TestTrue(TEXT("It stops at the friend's edge"), FMath::Abs(Trace.To.X - (4.0 - 0.4)) < 0.01);
	Trace = SimDelivery::Shoot(State, *State.FindUnit(Shooter), State.FindUnit(Foe)->Position, 9.0, 1.0e-6, Rng, Struck, 2);
	TestEqual(TEXT("Pierce 2 carries through three bodies"), Struck.Num(), 3);
	TestTrue(TEXT("...in order"), Struck.Num() == 3 && Struck[0] == Friend && Struck[1] == Foe && Struck[2] == Behind);

	// Aimed wide of everyone: it flies on and strikes nothing.
	Trace = SimDelivery::Shoot(State, *State.FindUnit(Shooter), FSimPos(8.0, 0.2), 9.0, 1.0e-6, Rng, Struck);
	TestEqual(TEXT("A clean miss"), Trace.UnitId, INDEX_NONE);
	TestTrue(TEXT("It flies on past the aim point"), SimGeo::Distance(Trace.From, Trace.To) > 7.0);

	// A wall between: the shot stops on it.
	FSimWall& Wall = State.Grid.Walls.AddDefaulted_GetRef();
	Wall.A = FSimPos(2.5, 0.0);
	Wall.B = FSimPos(2.5, 4.5);
	State.Grid.MarkGeometryChanged();
	Trace = SimDelivery::Shoot(State, *State.FindUnit(Shooter), State.FindUnit(Foe)->Position, 9.0, 1.0e-6, Rng, Struck);
	TestEqual(TEXT("Behind a wall, nobody is struck"), Trace.UnitId, INDEX_NONE);
	TestTrue(TEXT("The wall stopped it"), Trace.bBlocked && Trace.To.X < 2.6);

	// Many shots with a real aim error: the odds come out close to ShotChance.
	FSimState Open;
	Open.Grid.Init(SimGeo::Tiles(12), SimGeo::Tiles(6));
	const int32 Archer = HitTestBody(Open, FSimPos(1.0, 4.5), ESimTeam::Party);
	const int32 Mark = HitTestBody(Open, FSimPos(7.0, 4.5), ESimTeam::Enemy);
	const double Error = SimDelivery::AimErrorRadians(4);
	int32 Hits = 0;
	const int32 Shots = 2000;
	for (int32 Shot = 0; Shot < Shots; ++Shot)
	{
		SimDelivery::Shoot(Open, *Open.FindUnit(Archer), Open.FindUnit(Mark)->Position, 9.0, Error, Rng, Struck);
		Hits += Struck.Contains(Mark) ? 1 : 0;
	}
	const double Rate = double(Hits) / Shots;
	TestTrue(FString::Printf(TEXT("Sampled odds %.3f near %.3f"), Rate, SimDelivery::ShotChance(Error, 6.0, 0.4)),
		FMath::Abs(Rate - SimDelivery::ShotChance(Error, 6.0, 0.4)) < 0.04);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCollisionSwingTest, "Adventuring.Sim.Collision.Swings", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCollisionSwingTest::RunTest(const FString& Parameters)
{
	// Attacker at the origin facing east at its target; a friend just off to one side, inside the sweep.
	FSimState State;
	State.Grid.Init(SimGeo::Tiles(8), SimGeo::Tiles(8));
	const FSimPos Centre(6.0, 6.0);
	const int32 Attacker = HitTestBody(State, Centre, ESimTeam::Enemy);
	const int32 Target = HitTestBody(State, Centre + FSimPos(1.0, 0.0), ESimTeam::Party);
	const int32 Friend = HitTestBody(State, Centre + FSimPos(0.6, 0.8), ESimTeam::Enemy);
	const FSimUnit& A = *State.FindUnit(Attacker);
	const FSimUnit& T = *State.FindUnit(Target);

	FSimSwingResult Swing = SimDelivery::Swing(State, A, T, 1.5, 90.0);
	TestEqual(TEXT("A friend on one side: it swings in from the other side and meets the target"), Swing.StruckId, Target);
	TestTrue(TEXT("The sweep ends at the target"), Swing.Trace.Kind == ESimTraceKind::Swing && Swing.Trace.UnitId == Target);

	// Now a second friend on the other side: no clean side, the blade meets a friend first.
	const int32 Other = HitTestBody(State, Centre + FSimPos(0.6, -0.8), ESimTeam::Enemy);
	Swing = SimDelivery::Swing(State, *State.FindUnit(Attacker), *State.FindUnit(Target), 1.5, 90.0);
	TestTrue(TEXT("Crowded on both sides: a friend gets clipped"), Swing.StruckId == Friend || Swing.StruckId == Other);
	// A narrow swing (a rapier's 30 degrees) slips between them.
	Swing = SimDelivery::Swing(State, *State.FindUnit(Attacker), *State.FindUnit(Target), 1.5, 30.0);
	TestEqual(TEXT("A narrow arc misses the bystanders"), Swing.StruckId, Target);
	// A thrust goes straight in.
	Swing = SimDelivery::Swing(State, *State.FindUnit(Attacker), *State.FindUnit(Target), 1.5, 0.0);
	TestTrue(TEXT("A thrust is a straight line"), Swing.StruckId == Target && Swing.Trace.Kind == ESimTraceKind::Thrust);

	// A body in front of a spear's target takes the thrust.
	FSimState Line;
	Line.Grid.Init(SimGeo::Tiles(8), SimGeo::Tiles(3));
	const int32 Spear = HitTestBody(Line, FSimPos(1.0, 2.25), ESimTeam::Party);
	const int32 Near = HitTestBody(Line, FSimPos(2.0, 2.25), ESimTeam::Enemy);
	const int32 Far = HitTestBody(Line, FSimPos(3.2, 2.25), ESimTeam::Enemy);
	Swing = SimDelivery::Swing(Line, *Line.FindUnit(Spear), *Line.FindUnit(Far), 3.0, 0.0);
	TestEqual(TEXT("The thrust meets the nearer body"), Swing.StruckId, Near);

	// Weapon sweeps from the tags.
	FSimWeaponDef Weapon;
	TestEqual(TEXT("A plain weapon sweeps 90"), Weapon.SwingDegrees(), 90.0);
	Weapon.Tags = ESimWeaponTags::Heavy;
	TestEqual(TEXT("Heavy sweeps 120"), Weapon.SwingDegrees(), 120.0);
	Weapon.Tags = ESimWeaponTags::Reach;
	TestEqual(TEXT("Reach thrusts"), Weapon.SwingDegrees(), 0.0);
	Weapon.SwingArc = 45.0;
	TestEqual(TEXT("An arc in the data wins"), Weapon.SwingDegrees(), 45.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCollisionCardsTest, "Adventuring.Sim.Collision.AimedCards", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCollisionCardsTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!HitTestLoadContent(*this, Content))
	{
		return false;
	}
	const FSimCardDef* Fireball = Content.FindCard(FName(TEXT("fireball")));
	const FSimCardDef* Spray = Content.FindCard(FName(TEXT("ice_spray")));
	const FSimCardDef* Chain = Content.FindCard(FName(TEXT("chain_lightning")));
	if (!Fireball || !Spray || !Chain)
	{
		AddError(TEXT("Missing the aimed cards"));
		return false;
	}
	TestTrue(TEXT("Fireball is lobbed with a 3 m blast"), Fireball->Delivery.Kind == ESimDeliveryKind::Lob && Fireball->Delivery.Burst == 3.0);
	TestTrue(TEXT("Ice Spray fans 6 pellets"), Spray->Delivery.Kind == ESimDeliveryKind::Spray && Spray->Delivery.Pellets == 6);
	TestTrue(TEXT("Chain Lightning is a bolt"), Chain->Delivery.Kind == ESimDeliveryKind::Bolt);


	// A Fireball: everyone near where it lands is struck, friends too; a wall shields whoever is behind it.
	FSimState State;
	State.Grid.Init(SimGeo::Tiles(14), SimGeo::Tiles(8));
	State.SeedRng(5);
	const int32 Evoker = HitTestPlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FSimPos(1.0, 6.0));
	const int32 Brute = HitTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FSimPos(9.0, 6.0));
	const int32 Edge = HitTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FSimPos(11.2, 6.0));
	const int32 Ally = HitTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FSimPos(9.0, 7.8));
	const int32 Sheltered = HitTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FSimPos(9.0, 3.4));
	FSimWall& Wall = State.Grid.Walls.AddDefaulted_GetRef();
	Wall.A = FSimPos(7.0, 4.4);
	Wall.B = FSimPos(11.0, 4.4);
	State.Grid.MarkGeometryChanged();
	if (Evoker == INDEX_NONE || Brute == INDEX_NONE || Edge == INDEX_NONE || Ally == INDEX_NONE || Sheltered == INDEX_NONE)
	{
		return false;
	}
	FSimCardDef Steady = *Fireball;
	Steady.Delivery.Spread = 0.0; // lands right on the aim point
	FSimRng Rng(3);
	FSimCastResult Cast;
	SimDelivery::Cast(State, Content, *State.FindUnit(Evoker), Steady, State.FindUnit(Brute)->Position, Rng, Cast);
	auto Percent = [&Cast](int32 UnitId)
	{
		const FSimStrike* Strike = Cast.Strikes.FindByPredicate([UnitId](const FSimStrike& S) { return S.UnitId == UnitId; });
		return Strike ? Strike->DamagePercent : 0;
	};
	TestTrue(TEXT("It came down where aimed"), Cast.Landed.IsSet() && SimGeo::Distance(Cast.Landed, State.FindUnit(Brute)->Position) < 0.01);
	TestEqual(TEXT("The brute it landed on takes all of it"), Percent(Brute), 100);
	TestEqual(TEXT("The brute near the edge takes half"), Percent(Edge), SimFormulas::BurstEdgePercent);
	TestTrue(TEXT("The ally next to it is caught too"), Percent(Ally) > 0);
	TestEqual(TEXT("The wall shelters the brute behind it"), Percent(Sheltered), 0);
	TestEqual(TEXT("The caster is far enough away"), Percent(Evoker), 0);
	TestTrue(TEXT("A lob and a burst are traced"), Cast.Traces.Num() == 2 && Cast.Traces[0].Kind == ESimTraceKind::Lob && Cast.Traces[1].Kind == ESimTraceKind::Burst);

	// Shrapnel (the old Meteor card's delivery, kept as an engine feature): fragments fly out, each one striking at most
	// one body for a share of the damage.
	FSimCardDef Rock = *Fireball;
	Rock.Delivery.Spread = 0.0;
	Rock.Delivery.Burst = 2.0;
	Rock.Delivery.Shrapnel = 10;
	Rock.Delivery.ShrapnelRange = 6.0;
	SimDelivery::Cast(State, Content, *State.FindUnit(Evoker), Rock, State.FindUnit(Brute)->Position, Rng, Cast);
	const int32 Fragments = Cast.Traces.FilterByPredicate([](const FSimTrace& T) { return T.Kind == ESimTraceKind::Shrapnel; }).Num();
	TestEqual(TEXT("Every fragment is traced"), Fragments, Rock.Delivery.Shrapnel);
	TestTrue(TEXT("Shrapnel strikes for its share"), Cast.Strikes.ContainsByPredicate([](const FSimStrike& S) { return S.DamagePercent == SimFormulas::ShrapnelPercent; }));

	// Ice Spray: at most one strike per pellet, falloff with distance, and the same answer for the same question.
	FSimState Spraying;
	Spraying.Grid.Init(SimGeo::Tiles(10), SimGeo::Tiles(6));
	Spraying.SeedRng(7);
	const int32 Caster = HitTestPlace(*this, Content, Spraying, TEXT("evoker_magus"), ESimTeam::Party, FSimPos(1.0, 4.5));
	const int32 Close = HitTestPlace(*this, Content, Spraying, TEXT("orc_brute"), ESimTeam::Enemy, FSimPos(3.0, 4.5));
	FSimCastResult SprayCast;
	SimDelivery::Cast(Spraying, Content, *Spraying.FindUnit(Caster), *Spray, Spraying.FindUnit(Close)->Position, Rng, SprayCast);
	TestEqual(TEXT("Six pellets"), SprayCast.Traces.FilterByPredicate([](const FSimTrace& T) { return T.Kind == ESimTraceKind::Pellet; }).Num(), 6);
	TestTrue(TEXT("At most a strike a pellet"), SprayCast.Strikes.Num() <= 6);
	TestTrue(TEXT("Close up, most pellets land"), SprayCast.Strikes.Num() >= 3);
	TestTrue(TEXT("Falloff: under full strength after flying"), SprayCast.Strikes.Num() > 0 && SprayCast.Strikes[0].DamagePercent < 100);
	FSimCastPreview First;
	FSimCastPreview Again;
	SimDelivery::Preview(Spraying, Content, *Spraying.FindUnit(Caster), *Spray, Spraying.FindUnit(Close)->Position, 50, First);
	SimDelivery::Preview(Spraying, Content, *Spraying.FindUnit(Caster), *Spray, Spraying.FindUnit(Close)->Position, 50, Again);
	TestTrue(TEXT("The preview is repeatable"), FMath::IsNearlyEqual(First.DamageShare.FindRef(Close), Again.DamageShare.FindRef(Close), 1.0e-12));
	TestTrue(TEXT("The preview says the brute is nearly always struck"), First.StruckChance.FindRef(Close) > 0.9);

	// Played as a card: the strikes become blows. The Common no longer slows (Numbing, a Rare, does).
	HitTestGiveTurn(Spraying, Caster);
	FSimUnit* Magus = Spraying.FindUnit(Caster);
	Magus->ResourceCurrent = Magus->ResourceMax;
	Magus->Hand = { Spray->Id };
	TArray<FSimEvent> Events;
	TestTrue(TEXT("Ice Spray plays at a point"), HitTestApply(Spraying, Content,
		FSimCommand::MakePlayCard(Caster, Spray->Id, INDEX_NONE, Spraying.FindUnit(Close)->Position), Events));
	const int32 Pellets = Events.FilterByPredicate([](const FSimEvent& E) { return E.Type == ESimEventType::Traced && E.Trace == ESimTraceKind::Pellet; }).Num();
	const int32 Blows = Events.FilterByPredicate([Caster](const FSimEvent& E) { return E.Type == ESimEventType::AttackRolled && E.SourceId == Caster; }).Num();
	const int32 Slows = Events.FilterByPredicate([](const FSimEvent& E) { return E.Type == ESimEventType::StatusApplied && E.Status == ESimStatus::Slowed; }).Num();
	TestEqual(TEXT("Six pellets traced"), Pellets, 6);
	TestTrue(TEXT("A blow for each pellet that struck"), Blows >= 1 && Blows <= 6);
	TestEqual(TEXT("The Common Ice Spray doesn't slow"), Slows, 0);

	// The AI's estimate: aiming a Fireball onto its own side is worth less than aiming it at the enemy.
	FSimCardTargetOption AtEnemy;
	AtEnemy.Tile = State.FindUnit(Edge)->Position;
	FSimCardTargetOption AtFriend;
	AtFriend.Tile = State.FindUnit(Ally)->Position + FSimPos(0.0, 0.3);
	HitTestGiveTurn(State, Evoker);
	State.FindUnit(Evoker)->ResourceCurrent = State.FindUnit(Evoker)->ResourceMax;
	TestTrue(TEXT("The AI would rather not lob it onto a friend"),
		SimCards::EstimateValue(State, Content, *State.FindUnit(Evoker), *Fireball, AtEnemy)
		> SimCards::EstimateValue(State, Content, *State.FindUnit(Evoker), *Fireball, AtFriend));
	TArray<FSimCardTargetOption> Options;
	SimCards::ListTargets(State, Content, *State.FindUnit(Evoker), *Fireball, Options);
	TestTrue(TEXT("The AI is offered aim points"), Options.Num() >= 2 && Options[0].Tile.IsSet());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCollisionCombatTest, "Adventuring.Sim.Collision.Combat", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCollisionCombatTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!HitTestLoadContent(*this, Content))
	{
		return false;
	}
	// An archer shooting past a friend: over enough seeds, some shots strike the friend, some the target, some nothing.
	int32 OnFriend = 0;
	int32 OnTarget = 0;
	int32 Wide = 0;
	for (int32 Seed = 1; Seed <= 60; ++Seed)
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(14), SimGeo::Tiles(6));
		State.SeedRng(Seed);
		const int32 Archer = HitTestPlace(*this, Content, State, TEXT("bandit_archer"), ESimTeam::Enemy, FSimPos(1.0, 4.5));
		const int32 Friend = HitTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FSimPos(6.0, 4.0));
		const int32 Target = HitTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FSimPos(10.0, 4.5));
		if (Archer == INDEX_NONE || Friend == INDEX_NONE || Target == INDEX_NONE)
		{
			return false;
		}
		HitTestGiveTurn(State, Archer);
		if (Seed == 1)
		{
			// The hover readout's odds: sampled on a private stream, so asking doesn't move the fight's dice.
			const FSimRng Before = State.CombatRng;
			FSimCastPreview Odds;
			SimDelivery::PreviewAttack(State, Content, *State.FindUnit(Archer), *State.FindUnit(Target), 200, Odds);
			TestEqual(TEXT("Every sampled shot ends somewhere"), Odds.Ends.Num(), 200);
			TestTrue(TEXT("The friend in the way has a real chance of taking it"), Odds.StruckChance.FindRef(Friend) > 0.0);
			TestTrue(TEXT("Odds add up to at most 1"), Odds.StruckChance.FindRef(Friend) + Odds.StruckChance.FindRef(Target) <= 1.0 + 1.0e-9);
			TestTrue(TEXT("The fight's dice did not move"), State.CombatRng.NextUInt32() == FSimRng(Before).NextUInt32());
			FSimCastPreview Swing;
			SimDelivery::PreviewAttack(State, Content, *State.FindUnit(Friend), *State.FindUnit(Archer), 200, Swing);
			TestEqual(TEXT("A swing is worked out once, not sampled"), Swing.Casts, 1);
		}
		TArray<FSimEvent> Events;
		if (!HitTestApply(State, Content, FSimCommand::MakeAttack(Archer, Target), Events))
		{
			AddError(TEXT("The archer's attack was rejected"));
			return false;
		}
		const FSimEvent* Shot = Events.FindByPredicate([](const FSimEvent& E) { return E.Type == ESimEventType::Traced && E.Trace != ESimTraceKind::Jink; });
		if (!TestNotNull(TEXT("Every shot is traced"), Shot))
		{
			return false;
		}
		OnFriend += Shot->TargetId == Friend ? 1 : 0;
		OnTarget += Shot->TargetId == Target ? 1 : 0;
		Wide += Shot->TargetId == INDEX_NONE ? 1 : 0;
		if (Shot->TargetId == Friend)
		{
			TestTrue(TEXT("The friend in the way takes the damage"), State.FindUnit(Friend)->HP < 500);
		}
		if (Shot->TargetId == INDEX_NONE)
		{
			TestEqual(TEXT("A clean miss hurts no one"), State.FindUnit(Target)->HP + State.FindUnit(Friend)->HP, 1000);
		}
	}
	TestTrue(FString::Printf(TEXT("Shots spread across friend %d, target %d, wide %d"), OnFriend, OnTarget, Wide), OnFriend > 0 && OnTarget > 0 && Wide > 0);

	// A swing is traced and lands on the target with no roll to miss.
	FSimState Melee;
	Melee.Grid.Init(SimGeo::Tiles(6), SimGeo::Tiles(3));
	Melee.SeedRng(9);
	const int32 Brute = HitTestPlace(*this, Content, Melee, TEXT("orc_brute"), ESimTeam::Enemy, FSimPos(2.25, 2.25));
	const int32 Hero = HitTestPlace(*this, Content, Melee, TEXT("guardian_warrior"), ESimTeam::Party, FSimPos(3.75, 2.25));
	Melee.FindUnit(Hero)->Stats.Evasion = SimFormulas::JinkFloorEvasion; // too slow to slip: every swing should land
	int32 Landed = 0;
	for (int32 Swing = 0; Swing < 10; ++Swing)
	{
		HitTestGiveTurn(Melee, Brute);
		TArray<FSimEvent> Events;
		HitTestApply(Melee, Content, FSimCommand::MakeAttack(Brute, Hero), Events);
		const FSimEvent* Traced = Events.FindByPredicate([](const FSimEvent& E) { return E.Type == ESimEventType::Traced && E.Trace != ESimTraceKind::Jink; });
		TestFalse(TEXT("No jink at the floor"), Events.ContainsByPredicate([](const FSimEvent& E) { return E.Type == ESimEventType::Traced && E.Trace == ESimTraceKind::Jink; }));
		TestTrue(TEXT("The swing is traced as a sweep"), Traced && Traced->Trace == ESimTraceKind::Swing && Traced->TargetId == Hero);
		Landed += Events.ContainsByPredicate([Brute](const FSimEvent& E) { return E.Type == ESimEventType::AttackRolled && E.SourceId == Brute && E.bHit; }) ? 1 : 0;
	}
	TestEqual(TEXT("Every swing in reach lands"), Landed, 10);

	// A nimble target slips some swings: the jink is traced, and some swings sweep clean past.
	Melee.FindUnit(Hero)->Stats.Evasion = 16;
	int32 Slips = 0;
	int32 Missed = 0;
	for (int32 Swing = 0; Swing < 60; ++Swing)
	{
		HitTestGiveTurn(Melee, Brute);
		TArray<FSimEvent> Events;
		HitTestApply(Melee, Content, FSimCommand::MakeAttack(Brute, Hero), Events);
		Slips += Events.ContainsByPredicate([](const FSimEvent& E) { return E.Type == ESimEventType::Traced && E.Trace == ESimTraceKind::Jink; }) ? 1 : 0;
		Missed += Events.ContainsByPredicate([Brute](const FSimEvent& E) { return E.Type == ESimEventType::AttackRolled && E.SourceId == Brute && !E.bHit; }) ? 1 : 0;
	}
	TestEqual(TEXT("Every blow it sees coming, it slips"), Slips, 60);
	TestTrue(FString::Printf(TEXT("Some swings miss the slipping body (%d of 60)"), Missed), Missed > 0 && Missed < 60);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCollisionJinkTest, "Adventuring.Sim.Collision.Jink", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCollisionJinkTest::RunTest(const FString& Parameters)
{
	// Evasion sets the slip: nothing at the floor, a tenth of a metre a point above it, half when Rooted, none when Stunned.
	FSimUnit Unit;
	Unit.Id = 1;
	Unit.HP = 10;
	Unit.Stats.MaxHP = 10;
	Unit.Stats.Evasion = SimFormulas::JinkFloorEvasion;
	TestEqual(TEXT("No slip at the floor"), SimDelivery::JinkMetres(Unit), 0.0);
	Unit.Stats.Evasion = SimFormulas::JinkFloorEvasion + 6;
	TestTrue(TEXT("Six points: 0.6 m"), FMath::IsNearlyEqual(SimDelivery::JinkMetres(Unit), 6.0 * SimFormulas::JinkMetresPerPoint, 1.0e-9));
	FSimStatusInstance Rooted;
	Rooted.Status = ESimStatus::Rooted;
	Unit.Statuses.Add(Rooted);
	TestTrue(TEXT("Rooted: half"), FMath::IsNearlyEqual(SimDelivery::JinkMetres(Unit), 3.0 * SimFormulas::JinkMetresPerPoint, 1.0e-9));
	FSimStatusInstance Stunned;
	Stunned.Status = ESimStatus::Stunned;
	Unit.Statuses.Add(Stunned);
	TestEqual(TEXT("Stunned: none"), SimDelivery::JinkMetres(Unit), 0.0);

	// A swing aimed at where the target stood: a body that slipped back toward the blade is met, one that slipped
	// past the end of the sweep or out of reach is missed.
	FSimState State;
	State.Grid.Init(SimGeo::Tiles(8), SimGeo::Tiles(8));
	const FSimPos Centre(6.0, 6.0);
	const int32 Attacker = HitTestBody(State, Centre, ESimTeam::Enemy);
	const int32 Target = HitTestBody(State, Centre + FSimPos(1.0, 0.0), ESimTeam::Party);
	const FSimUnit& A = *State.FindUnit(Attacker);
	const FSimUnit& T = *State.FindUnit(Target);
	const FSimSwingResult Aimed = SimDelivery::Swing(State, A, T, 1.5, 90.0);
	const double SweepSide = Aimed.Trace.ArcFrom > SimGeo::AngleOf(T.Position - A.Position) ? 1.0 : -1.0;
	FSimBodyShift Toward;
	Toward.UnitId = Target;
	Toward.To = T.Position + FSimPos(0.0, 0.5 * SweepSide);
	TestEqual(TEXT("Slipping into the blade's path: met"), SimDelivery::Swing(State, A, T, 1.5, 90.0, Toward).StruckId, Target);
	FSimBodyShift Past;
	Past.UnitId = Target;
	Past.To = T.Position + FSimPos(0.0, -0.6 * SweepSide);
	TestEqual(TEXT("Slipping past the end of the sweep: missed"), SimDelivery::Swing(State, A, T, 1.5, 90.0, Past).StruckId, INDEX_NONE);
	FSimBodyShift Back;
	Back.UnitId = Target;
	Back.To = T.Position + FSimPos(2.5, 0.0);
	TestEqual(TEXT("Slipping out of reach: missed"), SimDelivery::Swing(State, A, T, 1.5, 90.0, Back).StruckId, INDEX_NONE);
	TestEqual(TEXT("A thrust at where it stood misses a body that stepped aside"),
		SimDelivery::Swing(State, A, T, 1.5, 0.0, Past).StruckId, INDEX_NONE);

	// Shots: the sideways slip adds to the aim error, so a nimble target is struck less often.
	const double Error = SimDelivery::AimErrorRadians(4);
	TestTrue(TEXT("A jink widens the effective error"), SimDelivery::ErrorWithJink(Error, 0.6, 6.0) > Error);
	TestEqual(TEXT("No jink, no change"), SimDelivery::ErrorWithJink(Error, 0.0, 6.0), Error);
	FSimState Range;
	Range.Grid.Init(SimGeo::Tiles(12), SimGeo::Tiles(6));
	const int32 Archer = HitTestBody(Range, FSimPos(1.0, 4.5), ESimTeam::Party);
	const int32 Mark = HitTestBody(Range, FSimPos(7.0, 4.5), ESimTeam::Enemy);
	Range.FindUnit(Mark)->Stats.Evasion = SimFormulas::JinkFloorEvasion + 6;
	FSimRng Rng(11);
	TArray<int32> Struck;
	int32 Still = 0;
	int32 Nimble = 0;
	for (int32 Shot = 0; Shot < 3000; ++Shot)
	{
		SimDelivery::Shoot(Range, *Range.FindUnit(Archer), Range.FindUnit(Mark)->Position, 9.0, Error, Rng, Struck);
		Still += Struck.Contains(Mark) ? 1 : 0;
		SimDelivery::Shoot(Range, *Range.FindUnit(Archer), Range.FindUnit(Mark)->Position, 9.0, Error, Rng, Struck, 0,
			SimDelivery::DrawJink(*Range.FindUnit(Mark), Rng));
		Nimble += Struck.Contains(Mark) ? 1 : 0;
	}
	TestTrue(FString::Printf(TEXT("The nimble mark is struck less (%d vs %d of 3000)"), Nimble, Still), Nimble < Still);
	const double Predicted = SimDelivery::ShotChance(SimDelivery::ErrorWithJink(Error, 0.6, 6.0), 6.0, 0.4);
	TestTrue(FString::Printf(TEXT("The AI's estimate %.3f is near the sampled %.3f"), Predicted, Nimble / 3000.0),
		FMath::Abs(Predicted - Nimble / 3000.0) < 0.05);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCollisionSteadyTest, "Adventuring.Sim.Collision.Steady", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCollisionSteadyTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!HitTestLoadContent(*this, Content))
	{
		return false;
	}
	FSimState State;
	State.Grid.Init(SimGeo::Tiles(16), SimGeo::Tiles(6));
	State.SeedRng(3);
	const int32 Marksman = HitTestPlace(*this, Content, State, TEXT("marksman_rogue"), ESimTeam::Party, FSimPos(1.0, 4.5));
	const int32 Brute = HitTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FSimPos(16.0, 4.5));
	if (Marksman == INDEX_NONE || Brute == INDEX_NONE)
	{
		return false;
	}
	HitTestGiveTurn(State, Marksman);
	const FSimCardDef* Steady = Content.FindCard(FName(SimFormulas::SteadyCardId));
	if (!TestNotNull(TEXT("Steady is in the content"), Steady))
	{
		return false;
	}
	TestTrue(TEXT("The Marksman has Steady"), State.FindUnit(Marksman)->BasicActions.Contains(Steady->Id));
	FString Why;
	const bool bUsable = SimCards::CanUseBasicAction(State, Content, *State.FindUnit(Marksman), *Steady, Why);
	TestTrue(FString::Printf(TEXT("Steady is usable before moving (%s)"), *Why), bUsable);

	FSimCastPreview Before;
	SimDelivery::PreviewAttack(State, Content, *State.FindUnit(Marksman), *State.FindUnit(Brute), 400, Before);
	TArray<FSimEvent> Events;
	TestTrue(TEXT("Steady applies"), HitTestApply(State, Content, FSimCommand::MakeBasicAction(Marksman, Steady->Id, Marksman), Events));
	const FSimUnit& Steadied = *State.FindUnit(Marksman);
	TestTrue(TEXT("The movement is gone"), Steadied.Budget.MoveLeft <= 0.0 && Steadied.Budget.bSteadied);
	TestFalse(TEXT("It takes no action slot"), Steadied.Budget.bQuickUsed || Steadied.Budget.bPrimaryUsed || Steadied.Budget.bBonusUsed);
	TestFalse(TEXT("Not twice"), SimCards::CanUseBasicAction(State, Content, Steadied, *Steady, Why));
	TestEqual(TEXT("The aim error shrinks"), SimDelivery::ShooterSpread(Steadied), SimFormulas::SteadiedSpreadScale);
	FSimCastPreview After;
	SimDelivery::PreviewAttack(State, Content, Steadied, *State.FindUnit(Brute), 400, After);
	TestTrue(FString::Printf(TEXT("A steadied long shot lands more often (%.2f vs %.2f)"), After.StruckChance.FindRef(Brute), Before.StruckChance.FindRef(Brute)),
		After.StruckChance.FindRef(Brute) > Before.StruckChance.FindRef(Brute) + 0.1);

	// After moving it can't steady.
	FSimState Moved = State;
	HitTestGiveTurn(Moved, Marksman);
	Moved.FindUnit(Marksman)->Budget.bMovedThisTurn = true;
	TestFalse(TEXT("Only before moving"), SimCards::CanUseBasicAction(Moved, Content, *Moved.FindUnit(Marksman), *Steady, Why));

	// The AI steadies before a long shot.
	HitTestGiveTurn(State, Marksman);
	FSimBasicAI Ai;
	const FSimCommand Choice = Ai.ChooseCommand(State, Content, Marksman);
	TestTrue(TEXT("The AI steadies first"), Choice.Type == ESimCommandType::BasicAction && Choice.CardId == Steady->Id);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCollisionThrownTest, "Adventuring.Sim.Collision.Thrown", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCollisionThrownTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!HitTestLoadContent(*this, Content))
	{
		return false;
	}
	const FName Knife(TEXT("throwing_knife"));
	if (!TestNotNull(TEXT("Throwing Knife exists"), Content.FindCard(Knife)))
	{
		return false;
	}
	// A knife thrown 6 m by someone holding a sword flies as a throw (it used to be traced as a sword swing from 6 m
	// away), is no melee blow (the warrior can't Parry it), and an ally standing on the line takes most of them.
	for (const bool bAllyInWay : { false, true })
	{
		int32 Throws = 0;
		int32 Swings = 0;
		int32 OnTarget = 0;
		int32 OnAlly = 0;
		int32 Parries = 0;
		for (int32 Seed = 1; Seed <= 40; ++Seed)
		{
			FSimState State;
			State.Grid.Init(SimGeo::Tiles(16), SimGeo::Tiles(6));
			State.SeedRng(Seed);
			const int32 Thrower = HitTestPlace(*this, Content, State, TEXT("assassin_rogue"), ESimTeam::Party, FSimPos(1.0, 4.5));
			const int32 Warrior = HitTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Enemy, FSimPos(7.0, 4.5));
			const int32 Ally = bAllyInWay ? HitTestBody(State, FSimPos(4.0, 4.5), ESimTeam::Party) : INDEX_NONE;
			if (Thrower == INDEX_NONE || Warrior == INDEX_NONE)
			{
				return false;
			}
			HitTestGiveTurn(State, Thrower);
			FSimUnit* T = State.FindUnit(Thrower);
			T->Statuses.Reset(); // not Hidden: the target may slip it
			T->Hand.Reset();
			T->Hand.Add(Knife);
			T->ResourceCurrent = T->ResourceMax;
			TArray<FSimEvent> Events;
			TestTrue(TEXT("The knife is thrown"), HitTestApply(State, Content, FSimCommand::MakePlayCard(Thrower, Knife, Warrior), Events));
			for (const FSimEvent& Event : Events)
			{
				if (Event.Type == ESimEventType::Traced && Event.SourceId == Thrower)
				{
					Throws += Event.Trace == ESimTraceKind::Throw ? 1 : 0;
					Swings += Event.Trace == ESimTraceKind::Swing ? 1 : 0;
					OnTarget += Event.TargetId == Warrior ? 1 : 0;
					OnAlly += (Ally != INDEX_NONE && Event.TargetId == Ally) ? 1 : 0;
				}
				Parries += (Event.Type == ESimEventType::ReactionUsed && Event.Name == FName(TEXT("Parry"))) ? 1 : 0;
			}
		}
		TestEqual(TEXT("Every knife is a throw"), Throws, 40);
		TestEqual(TEXT("No knife is a swing"), Swings, 0);
		TestEqual(TEXT("A thrown knife can't be Parried"), Parries, 0);
		if (bAllyInWay)
		{
			TestTrue(FString::Printf(TEXT("An ally on the line takes most knives (%d on the ally, %d on the target)"), OnAlly, OnTarget), OnAlly > OnTarget);
		}
		else
		{
			TestTrue(FString::Printf(TEXT("Most knives land at 6 m, some miss (%d of 40)"), OnTarget), OnTarget >= 15 && OnTarget < 40);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCollisionDropTest, "Adventuring.Sim.Collision.Drop", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCollisionDropTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!HitTestLoadContent(*this, Content))
	{
		return false;
	}
	const FSimCardDef* Column = Content.FindCard(FName(TEXT("column_of_light")));
	const FSimCardDef* Blizzard = Content.FindCard(FName(TEXT("blizzard")));
	const FSimCardDef* Fireball = Content.FindCard(FName(TEXT("fireball")));
	if (!Column || !Blizzard || !Fireball)
	{
		AddError(TEXT("Missing Column of Light, Blizzard or Fireball"));
		return false;
	}
	TestTrue(TEXT("Column of Light strikes from above with a 1.5 m burst"), Column->Delivery.Kind == ESimDeliveryKind::Drop && Column->Delivery.Burst == 1.5);
	TestTrue(TEXT("Blizzard is a storm over 3 m"), Blizzard->Delivery.Kind == ESimDeliveryKind::Drop && Blizzard->Delivery.Strikes > 1 && Blizzard->Delivery.Area == 3.0);
	// The storm below: 10 strikes over 3 m (the old Ice Storm card's numbers).
	FSimCardDef StormCard = *Blizzard;
	StormCard.Delivery.Strikes = 10;
	const FSimCardDef* Storm = &StormCard;

	// A brute behind a wall: a lobbed Fireball comes down against the wall, a column of light comes straight down on it.
	FSimState State;
	State.Grid.Init(SimGeo::Tiles(14), SimGeo::Tiles(8));
	State.SeedRng(5);
	const int32 Caster = HitTestPlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FSimPos(1.0, 6.0));
	const int32 Brute = HitTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FSimPos(9.0, 6.0));
	const int32 Ally = HitTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FSimPos(9.0, 7.0));
	if (Caster == INDEX_NONE || Brute == INDEX_NONE || Ally == INDEX_NONE)
	{
		return false;
	}
	FSimWall& Wall = State.Grid.Walls.AddDefaulted_GetRef();
	Wall.A = FSimPos(5.0, 0.5);
	Wall.B = FSimPos(5.0, 11.5);
	State.Grid.MarkGeometryChanged();
	const FSimPos Aim = State.FindUnit(Brute)->Position;
	auto StruckIn = [](const FSimCastResult& Cast, int32 UnitId)
	{
		return Cast.Strikes.ContainsByPredicate([UnitId](const FSimStrike& S) { return S.UnitId == UnitId; });
	};
	FSimRng Rng(9);
	FSimCardDef Lob = *Fireball;
	Lob.Delivery.Spread = 0.0;
	FSimCastResult Thrown;
	SimDelivery::Cast(State, Content, *State.FindUnit(Caster), Lob, Aim, Rng, Thrown);
	TestFalse(TEXT("A lob stops at the wall"), StruckIn(Thrown, Brute));
	FSimCardDef Light = *Column;
	Light.Delivery.Spread = 0.0;
	FSimCastResult Fell;
	SimDelivery::Cast(State, Content, *State.FindUnit(Caster), Light, Aim, Rng, Fell);
	TestTrue(TEXT("A strike from above isn't stopped by the wall"), StruckIn(Fell, Brute));
	// Holy light is selective: the ally next to the brute is spared. Without that, it would be caught.
	TestFalse(TEXT("...and spares the ally next to the brute (selective)"), StruckIn(Fell, Ally));
	FSimCardDef Plain = Light;
	Plain.Delivery.bSelective = false;
	FSimCastResult Unspared;
	SimDelivery::Cast(State, Content, *State.FindUnit(Caster), Plain, Aim, Rng, Unspared);
	TestTrue(TEXT("...which a plain drop would catch"), StruckIn(Unspared, Ally) && StruckIn(Unspared, Brute));
	TestTrue(TEXT("A drop and its burst are traced"), Fell.Traces.Num() == 2 && Fell.Traces[0].Kind == ESimTraceKind::Drop && Fell.Traces[1].Kind == ESimTraceKind::Burst);
	TestTrue(TEXT("It came down where aimed"), Fell.Landed.IsSet() && SimGeo::Distance(Fell.Landed, Aim) < 0.01);

	// A storm: every strike lands within its area of where it settled; over many storms the brute takes a few stones each.
	FSimCardDef Hail = *Storm;
	Hail.Delivery.Spread = 0.0;
	int32 OnBrute = 0;
	bool bAllInside = true;
	bool bTenDrops = true;
	for (int32 Cast = 0; Cast < 50; ++Cast)
	{
		FSimCastResult Result;
		SimDelivery::Cast(State, Content, *State.FindUnit(Caster), Hail, Aim, Rng, Result);
		const TArray<FSimTrace> Drops = Result.Traces.FilterByPredicate([](const FSimTrace& T) { return T.Kind == ESimTraceKind::Drop; });
		bTenDrops &= Drops.Num() == 10;
		for (const FSimTrace& Drop : Drops)
		{
			bAllInside &= SimGeo::Distance(Drop.To, Aim) <= 3.0 + 1e-6;
		}
		OnBrute += Result.Strikes.FilterByPredicate([Brute](const FSimStrike& S) { return S.UnitId == Brute; }).Num();
		TestFalse(TEXT("A storm shows every strike, not one landing"), Result.Landed.IsSet());
	}
	TestTrue(TEXT("Ten strikes a storm"), bTenDrops);
	TestTrue(TEXT("Every strike within the storm's 3 m"), bAllInside);
	const double PerStorm = OnBrute / 50.0;
	TestTrue(FString::Printf(TEXT("The brute in the middle takes about 1 to 3 stones a storm (%.2f)"), PerStorm), PerStorm >= 1.0 && PerStorm <= 3.5);

	// Evasion against an aimed bolt: a dead-on Chain Lightning always meets a still brute; a nimble one slips some.
	if (const FSimCardDef* Chain = Content.FindCard(FName(TEXT("chain_lightning"))))
	{
		FSimState Open;
		Open.Grid.Init(SimGeo::Tiles(14), SimGeo::Tiles(8));
		const int32 Zapper = HitTestPlace(*this, Content, Open, TEXT("evoker_magus"), ESimTeam::Party, FSimPos(1.0, 4.0));
		const int32 Mark = HitTestPlace(*this, Content, Open, TEXT("orc_brute"), ESimTeam::Enemy, FSimPos(7.0, 4.0));
		FSimCardDef Bolt = *Chain;
		Bolt.Delivery.Spread = 0.0;
		int32 Still = 0;
		int32 Nimble = 0;
		bool bJinkTraced = false;
		for (int32 Cast = 0; Cast < 200; ++Cast)
		{
			FSimCastResult Result;
			Open.FindUnit(Mark)->Stats.Evasion = SimFormulas::JinkFloorEvasion;
			SimDelivery::Cast(Open, Content, *Open.FindUnit(Zapper), Bolt, Open.FindUnit(Mark)->Position, Rng, Result);
			Still += StruckIn(Result, Mark) ? 1 : 0;
			Open.FindUnit(Mark)->Stats.Evasion = SimFormulas::JinkFloorEvasion + 8;
			SimDelivery::Cast(Open, Content, *Open.FindUnit(Zapper), Bolt, Open.FindUnit(Mark)->Position, Rng, Result);
			Nimble += StruckIn(Result, Mark) ? 1 : 0;
			bJinkTraced |= Result.Traces.ContainsByPredicate([Mark](const FSimTrace& T) { return T.Kind == ESimTraceKind::Jink && T.UnitId == Mark; });
		}
		TestEqual(TEXT("A dead-on bolt always meets a still brute"), Still, 200);
		TestTrue(FString::Printf(TEXT("A nimble brute slips some bolts (%d of 200 land)"), Nimble), Nimble < 190 && Nimble > 20);
		TestTrue(TEXT("Its slip is traced"), bJinkTraced);
	}

	// The content checks: strikes and area belong to a Drop.
	FSimContent Broken = Content;
	Broken.Cards.FindChecked(FName(TEXT("fireball"))).Delivery.Strikes = 3;
	TArray<FString> Errors;
	FSimContentLoader::Validate(Broken, Errors);
	TestTrue(TEXT("Strikes on a lob is refused"), Errors.ContainsByPredicate([](const FString& E) { return E.Contains(TEXT("Drop delivery")); }));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCollisionAreaKindsTest, "Adventuring.Sim.Collision.AreaKinds", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCollisionAreaKindsTest::RunTest(const FString& Parameters)
{
	// Sam, 2026-12-01: every card reaches its targets through a delivery. Areas take friends too unless the card is
	// selective (holy, support, taunts).
	FSimContent Content;
	if (!HitTestLoadContent(*this, Content))
	{
		return false;
	}
	const FSimCardDef* Cleave = Content.FindCard(FName(TEXT("cleave")));
	const FSimCardDef* Whirlwind = Content.FindCard(FName(TEXT("whirlwind")));
	const FSimCardDef* Consecrated = Content.FindCard(FName(TEXT("consecrated_strike")));
	const FSimCardDef* FrostNova = Content.FindCard(FName(TEXT("frost_nova")));
	const FSimCardDef* HolyNova = Content.FindCard(FName(TEXT("holy_nova")));
	const FSimCardDef* Darts = Content.FindCard(FName(TEXT("arcane_darts")));
	const FSimCardDef* Sleep = Content.FindCard(FName(TEXT("sleep")));
	if (!Cleave || !Whirlwind || !Consecrated || !FrostNova || !HolyNova || !Darts || !Sleep)
	{
		AddError(TEXT("Missing an area card"));
		return false;
	}
	TestTrue(TEXT("Cleave sweeps 180 degrees"), Cleave->Delivery.Kind == ESimDeliveryKind::Sweep && Cleave->Delivery.Arc == 180.0);
	TestTrue(TEXT("Whirlwind spins at weapon reach"), Whirlwind->Delivery.Kind == ESimDeliveryKind::Nova && Whirlwind->Delivery.Burst == 0.0 && Whirlwind->Target == ESimCardTarget::Self);
	TestTrue(TEXT("Consecrated Strike is a selective spin"), Consecrated->Delivery.Kind == ESimDeliveryKind::Nova && Consecrated->Delivery.bSelective);
	TestTrue(TEXT("Arcane Darts seeks"), Darts->Delivery.Kind == ESimDeliveryKind::Seek && Darts->IsAimed());
	TestTrue(TEXT("Sleep seeks and blooms 2 m"), Sleep->Delivery.Kind == ESimDeliveryKind::Seek && Sleep->Delivery.Burst == 2.0);
	const FSimCardDef* Swing = Content.FindCard(FName(TEXT("reckless_swing")));
	const FSimCardDef* Shot = Content.FindCard(FName(TEXT("aimed_shot")));
	const FSimCardDef* Bolt = Content.FindCard(FName(TEXT("firebolt")));
	TestTrue(TEXT("A plain blow is a Swing, not aimed"), Swing && Swing->Delivery.Kind == ESimDeliveryKind::Swing && !Swing->IsAimed());
	TestTrue(TEXT("A bow card is a Shot, not aimed"), Shot && Shot->Delivery.Kind == ESimDeliveryKind::Shot && !Shot->IsAimed());
	TestTrue(TEXT("A spell attack is a plain Bolt, not aimed"), Bolt && Bolt->Delivery.Kind == ESimDeliveryKind::Bolt && !Bolt->IsAimed());

	auto StruckIn = [](const FSimCastResult& Cast, int32 UnitId)
	{
		return Cast.Strikes.ContainsByPredicate([UnitId](const FSimStrike& S) { return S.UnitId == UnitId; });
	};

	// A warrior in the open with a foe in front, a friend at the side, a friend behind and a foe out of reach.
	FSimState State;
	State.Grid.Init(SimGeo::Tiles(10), SimGeo::Tiles(10));
	State.SeedRng(3);
	const int32 Warrior = HitTestPlace(*this, Content, State, TEXT("berserker_warrior"), ESimTeam::Party, FSimPos(7.0, 7.0));
	if (Warrior == INDEX_NONE)
	{
		return false;
	}
	const double Close = State.FindUnit(Warrior)->Radius + 0.4 + 0.3; // a body's edge 0.3 m from the warrior's
	const int32 Front = HitTestBody(State, FSimPos(7.0 + Close, 7.0), ESimTeam::Enemy);
	const int32 Side = HitTestBody(State, FSimPos(7.0, 7.0 + Close), ESimTeam::Party);
	const int32 Back = HitTestBody(State, FSimPos(7.0 - Close, 7.0), ESimTeam::Party);
	const int32 Far = HitTestBody(State, FSimPos(7.0 + 4.0, 7.0 + 2.0), ESimTeam::Enemy);
	FSimRng Rng(11);
	const FSimPos AtFront = State.FindUnit(Front)->Position;
	const FSimUnit& W = *State.FindUnit(Warrior); // (after the bodies are added: adding moves the units)

	FSimCastResult Swept;
	SimDelivery::Cast(State, Content, W, *Cleave, AtFront, Rng, Swept, Front);
	TestTrue(TEXT("Cleave takes the foe in front"), StruckIn(Swept, Front));
	TestTrue(TEXT("...and the friend at its side (180 degrees)"), StruckIn(Swept, Side));
	TestFalse(TEXT("...but not the friend behind"), StruckIn(Swept, Back));
	TestFalse(TEXT("...nor the foe out of reach"), StruckIn(Swept, Far));

	FSimCastResult Spun;
	SimDelivery::Cast(State, Content, W, *Whirlwind, W.Position, Rng, Spun);
	TestTrue(TEXT("Whirlwind takes everyone in reach, friends too"), StruckIn(Spun, Front) && StruckIn(Spun, Side) && StruckIn(Spun, Back));
	TestFalse(TEXT("...but not the foe out of reach"), StruckIn(Spun, Far));
	TestFalse(TEXT("...nor the warrior"), StruckIn(Spun, Warrior));

	FSimCastResult Blessed;
	SimDelivery::Cast(State, Content, W, *Consecrated, W.Position, Rng, Blessed);
	TestTrue(TEXT("A selective spin takes the foe"), StruckIn(Blessed, Front));
	TestFalse(TEXT("...and spares the friends"), StruckIn(Blessed, Side) || StruckIn(Blessed, Back));

	FSimCastResult Frost;
	SimDelivery::Cast(State, Content, W, *FrostNova, W.Position, Rng, Frost);
	FSimCastResult Holy;
	SimDelivery::Cast(State, Content, W, *HolyNova, W.Position, Rng, Holy);
	TestTrue(TEXT("Frost Nova catches friends in its 3 m"), StruckIn(Frost, Side) && StruckIn(Frost, Front));
	TestTrue(TEXT("Holy Nova takes only the foe"), StruckIn(Holy, Front) && !StruckIn(Holy, Side) && !StruckIn(Holy, Back));

	// A nimble foe slips some spins: Evasion moves its body as the blade comes.
	{
		FSimState Open;
		Open.Grid.Init(SimGeo::Tiles(10), SimGeo::Tiles(10));
		const int32 Spinner = HitTestPlace(*this, Content, Open, TEXT("berserker_warrior"), ESimTeam::Party, FSimPos(7.0, 7.0));
		const double Reach = SimCombatMath::GetAttackProfile(Content, *Open.FindUnit(Spinner)).Range;
		// Its edge right at the end of the reach, so any slip outward takes it clear.
		const int32 Nimble = HitTestBody(Open, FSimPos(7.0 + Open.FindUnit(Spinner)->Radius + Reach + 0.4 - 0.05, 7.0), ESimTeam::Enemy);
		const FSimUnit& S = *Open.FindUnit(Spinner);
		Open.FindUnit(Nimble)->Stats.Evasion = SimFormulas::JinkFloorEvasion + 8;
		int32 Met = 0;
		for (int32 Cast = 0; Cast < 200; ++Cast)
		{
			FSimCastResult Result;
			SimDelivery::Cast(Open, Content, S, *Whirlwind, S.Position, Rng, Result);
			Met += StruckIn(Result, Nimble) ? 1 : 0;
		}
		TestTrue(FString::Printf(TEXT("A nimble foe at the edge slips some spins (%d of 200 meet it)"), Met), Met > 20 && Met < 190);
	}

	// Seek: it reaches the unit it is cast at past a body in between, but not past a wall.
	{
		FSimState Seeking;
		Seeking.Grid.Init(SimGeo::Tiles(12), SimGeo::Tiles(6));
		const int32 Caster = HitTestBody(Seeking, FSimPos(1.0, 4.0), ESimTeam::Party);
		const int32 Between = HitTestBody(Seeking, FSimPos(4.0, 4.0), ESimTeam::Party);
		const int32 Mark = HitTestBody(Seeking, FSimPos(8.0, 4.0), ESimTeam::Enemy);
		const int32 Neighbour = HitTestBody(Seeking, FSimPos(8.0, 5.2), ESimTeam::Party);
		FSimCastResult Sought;
		SimDelivery::Cast(Seeking, Content, *Seeking.FindUnit(Caster), *Darts, Seeking.FindUnit(Mark)->Position, Rng, Sought, Mark);
		TestTrue(TEXT("Seek reaches its mark past a body"), StruckIn(Sought, Mark) && !StruckIn(Sought, Between));
		FSimCastResult Bloom;
		SimDelivery::Cast(Seeking, Content, *Seeking.FindUnit(Caster), *Sleep, Seeking.FindUnit(Mark)->Position, Rng, Bloom, Mark);
		TestTrue(TEXT("Sleep blooms on its mark, friends too"), StruckIn(Bloom, Mark) && StruckIn(Bloom, Neighbour) && !StruckIn(Bloom, Between));
		FSimWall& Wall = Seeking.Grid.Walls.AddDefaulted_GetRef();
		Wall.A = FSimPos(6.0, 0.5);
		Wall.B = FSimPos(6.0, 8.5);
		Seeking.Grid.MarkGeometryChanged();
		FSimCastResult Walled;
		SimDelivery::Cast(Seeking, Content, *Seeking.FindUnit(Caster), *Darts, Seeking.FindUnit(Mark)->Position, Rng, Walled, Mark);
		TestFalse(TEXT("...but not past a wall"), StruckIn(Walled, Mark));
	}

	// Played for real: Whirlwind hurts the friend beside the warrior; the AI's estimate counts that against it.
	{
		HitTestGiveTurn(State, Warrior);
		FSimUnit& Spinner = *State.FindUnit(Warrior);
		Spinner.Hand = { Whirlwind->Id };
		Spinner.ResourceCurrent = Whirlwind->Cost;
		const int32 SideHP = State.FindUnit(Side)->HP;
		FSimCardTargetOption Self;
		Self.TargetId = Warrior;
		const double WithFriends = SimCards::EstimateValue(State, Content, Spinner, *Whirlwind, Self);
		TArray<FSimEvent> Events;
		TestTrue(TEXT("Whirlwind played"), HitTestApply(State, Content, FSimCommand::MakePlayCard(Warrior, Whirlwind->Id, Warrior), Events));
		TestTrue(TEXT("The friend beside it was cut"), State.FindUnit(Side)->HP < SideHP);
		FSimCardDef Spared = *Whirlwind;
		Spared.Delivery.bSelective = true;
		State.FindUnit(Warrior)->ResourceCurrent = Whirlwind->Cost;
		TestTrue(TEXT("The estimate counts the friends against it"), SimCards::EstimateValue(State, Content, *State.FindUnit(Warrior), Spared, Self) > WithFriends);
	}

	// The content checks: an arc is a Sweep's.
	FSimContent Broken = Content;
	Broken.Cards.FindChecked(FName(TEXT("whirlwind"))).Delivery.Arc = 90.0;
	TArray<FString> Errors;
	FSimContentLoader::Validate(Broken, Errors);
	TestTrue(TEXT("An arc on a Nova is refused"), Errors.ContainsByPredicate([](const FString& E) { return E.Contains(TEXT("'arc'")); }));
	return true;
}

#endif
