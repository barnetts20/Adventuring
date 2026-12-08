// Adventuring - headless sim tests: party AI tactics (AI pass, 2026-12-03). The Marksman finds a clear line instead of
// shooting through its friends, and picks the target its shot is worth most against; the Assassin takes a flank only
// when this turn's movement gets there at no extra risk, and otherwise strikes from where it stands.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimCardDefs.h"
#include "SimCards.h"
#include "SimCombat.h"
#include "SimCombatMath.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimController.h"
#include "SimFormulas.h"
#include "SimGeo.h"
#include "SimGrid.h"
#include "SimState.h"
#include "SimUnit.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	bool AiTacLoad(FAutomationTestBase& Test, FSimContent& OutContent)
	{
		TArray<FString> Errors;
		const bool bLoaded = FSimContentLoader::LoadFromDirectory(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")), OutContent, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return bLoaded;
	}

	int32 AiTacPlace(FAutomationTestBase& Test, const FSimContent& Content, FSimState& State, const TCHAR* TemplateId, ESimTeam Team,
		const FSimPos& At, int32 HP = 500)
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
		Unit.Stats.MaxHP = FMath::Max(HP, 500);
		Unit.HP = HP;
		Unit.Hand.Reset(); // the basic attack and movement only
		FString PlaceError;
		const int32 Id = State.AddUnit(Unit, PlaceError);
		if (Id == INDEX_NONE)
		{
			Test.AddError(FString::Printf(TEXT("Could not place '%s': %s"), TemplateId, *PlaceError));
		}
		return Id;
	}

	/** Mid-fight (round 2, everyone has acted), UnitId to act with a fresh budget. */
	void AiTacGiveTurn(FSimState& State, int32 UnitId)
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

	FString AiTacDescribe(const FSimCommand& Command)
	{
		return FString::Printf(TEXT("type %d, card %s, target %d, path %d"), static_cast<int32>(Command.Type), *Command.CardId.ToString(),
			Command.TargetId, Command.Path.Num());
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimAiShooterClearLineTest, "Adventuring.Sim.AI.ShooterClearLine", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimAiShooterClearLineTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!AiTacLoad(*this, Content))
	{
		return false;
	}
	// The Marksman 12 m back on the row; the Guardian in melee with the brute, standing right on the line between them.
	FSimState State;
	State.Grid.Init(SimGeo::Tiles(16), SimGeo::Tiles(10));
	State.SeedRng(5);
	const int32 Marksman = AiTacPlace(*this, Content, State, TEXT("marksman_rogue"), ESimTeam::Party, FSimPos(1.5, 7.5));
	const int32 Guardian = AiTacPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FSimPos(12.0, 7.5));
	const int32 Brute = AiTacPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FSimPos(13.8, 7.5), 100);
	if (Marksman == INDEX_NONE || Guardian == INDEX_NONE || Brute == INDEX_NONE)
	{
		return false;
	}
	AiTacGiveTurn(State, Marksman);
	const FSimUnit& Shooter = *State.FindUnit(Marksman);
	TestTrue(TEXT("The shot from here would land on the Guardian (worth less than nothing)"),
		SimCards::EstimateBasicAttack(State, Content, Shooter, *State.FindUnit(Brute)) <= 0.0);

	// Free to move: it walks to a clear line rather than Steadying or shooting into its friend.
	FSimBasicAI Ai;
	const FSimCommand Choice = Ai.ChooseCommand(State, Content, Marksman);
	TestTrue(FString::Printf(TEXT("It moves to a better shot (%s)"), *AiTacDescribe(Choice)), Choice.Type == ESimCommandType::Move && Choice.Path.Num() > 0);
	if (Choice.Type == ESimCommandType::Move && Choice.Path.Num() > 0)
	{
		FSimUnit There = Shooter;
		There.Position = Choice.Path.Last();
		There.Budget.bMovedThisTurn = true;
		const double Clear = SimCards::EstimateBasicAttack(State, Content, There, *State.FindUnit(Brute));
		TestTrue(FString::Printf(TEXT("From there the shot is clear (worth %.2f)"), Clear), Clear > 0.0);
		TestFalse(TEXT("And it doesn't end next to the brute"), SimCombatMath::IsEngaged(State, There));
	}

	// Can't move (already walked its fill): it holds its fire rather than shooting the Guardian.
	FSimState Stuck = State;
	AiTacGiveTurn(Stuck, Marksman);
	Stuck.FindUnit(Marksman)->Budget.MoveLeft = 0.0;
	Stuck.FindUnit(Marksman)->Budget.bMovedThisTurn = true;
	const FSimCommand Held = Ai.ChooseCommand(Stuck, Content, Marksman);
	TestFalse(FString::Printf(TEXT("No shot into a friend's back (%s)"), *AiTacDescribe(Held)),
		Held.Type == ESimCommandType::Attack && Held.TargetId == Brute);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimAiShooterTargetTest, "Adventuring.Sim.AI.ShooterTarget", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimAiShooterTargetTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!AiTacLoad(*this, Content))
	{
		return false;
	}
	// A weak brute screened by the Guardian, and a healthy one in the clear. The Marksman can't move this turn.
	FSimState State;
	State.Grid.Init(SimGeo::Tiles(16), SimGeo::Tiles(10));
	State.SeedRng(7);
	const int32 Marksman = AiTacPlace(*this, Content, State, TEXT("marksman_rogue"), ESimTeam::Party, FSimPos(1.5, 7.5));
	const int32 Guardian = AiTacPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FSimPos(12.0, 7.5));
	const int32 Weak = AiTacPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FSimPos(13.8, 7.5), 20);
	const int32 Clear = AiTacPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FSimPos(11.0, 1.5), 400);
	if (Marksman == INDEX_NONE || Guardian == INDEX_NONE || Weak == INDEX_NONE || Clear == INDEX_NONE)
	{
		return false;
	}
	AiTacGiveTurn(State, Marksman);
	FSimUnit& Shooter = *State.FindUnit(Marksman);
	Shooter.Budget.MoveLeft = 0.0;
	Shooter.Budget.bMovedThisTurn = true;

	FSimBasicAI Ai;
	const FSimCommand Choice = Ai.ChooseCommand(State, Content, Marksman);
	TestTrue(FString::Printf(TEXT("It shoots the brute in the clear, not the weaker one behind the Guardian (%s)"), *AiTacDescribe(Choice)),
		Choice.Type == ESimCommandType::Attack && Choice.TargetId == Clear);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimAiAssassinFlankReachTest, "Adventuring.Sim.AI.AssassinFlankReach", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimAiAssassinFlankReachTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!AiTacLoad(*this, Content))
	{
		return false;
	}
	// The Assassin alone against a brute facing it, 8 m off: this turn's movement reaches its front, not its back.
	FSimState State;
	State.Grid.Init(SimGeo::Tiles(14), SimGeo::Tiles(8));
	State.SeedRng(9);
	const int32 Assassin = AiTacPlace(*this, Content, State, TEXT("assassin_rogue"), ESimTeam::Party, FSimPos(1.5, 6.0));
	const int32 Brute = AiTacPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FSimPos(9.5, 6.0));
	if (Assassin == INDEX_NONE || Brute == INDEX_NONE)
	{
		return false;
	}
	AiTacGiveTurn(State, Assassin);
	State.FindUnit(Brute)->Facing = FSimPos(-1.0, 0.0);
	State.FindUnit(Assassin)->Budget.MoveLeft = 7.0;

	FSimBasicAI Ai;
	const FSimCommand Choice = Ai.ChooseCommand(State, Content, Assassin);
	TestTrue(FString::Printf(TEXT("It moves (%s)"), *AiTacDescribe(Choice)), Choice.Type == ESimCommandType::Move && Choice.Path.Num() > 0);
	if (Choice.Type == ESimCommandType::Move && Choice.Path.Num() > 0)
	{
		const FSimPos End = Choice.Path.Last();
		const FSimUnit& Unit = *State.FindUnit(Assassin);
		const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Unit);
		TestTrue(FString::Printf(TEXT("It ends in reach of the brute this turn (at %.2f, %.2f)"), End.X, End.Y),
			SimCombatMath::CanAttackFrom(State, Profile, Unit, End, *State.FindUnit(Brute)));
		TestTrue(TEXT("On the near side, not walking round for a flank it can't reach"), End.X < State.FindUnit(Brute)->Position.X);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimAiAssassinFlankRiskTest, "Adventuring.Sim.AI.AssassinFlankRisk", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimAiAssassinFlankRiskTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!AiTacLoad(*this, Content))
	{
		return false;
	}
	// The Assassin in front of a brute that faces it; behind the brute, optionally, two cutthroats guard its back.
	auto Choose = [&](bool bGuarded, FSimCommand& OutCommand) -> bool
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(10), SimGeo::Tiles(8));
		State.SeedRng(13);
		const int32 Assassin = AiTacPlace(*this, Content, State, TEXT("assassin_rogue"), ESimTeam::Party, FSimPos(5.0, 6.0));
		const int32 Brute = AiTacPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FSimPos(6.9, 6.0));
		if (Assassin == INDEX_NONE || Brute == INDEX_NONE)
		{
			return false;
		}
		if (bGuarded)
		{
			const int32 Left = AiTacPlace(*this, Content, State, TEXT("bandit_cutthroat"), ESimTeam::Enemy, FSimPos(9.3, 7.6));
			const int32 Right = AiTacPlace(*this, Content, State, TEXT("bandit_cutthroat"), ESimTeam::Enemy, FSimPos(9.3, 4.4));
			if (Left == INDEX_NONE || Right == INDEX_NONE)
			{
				return false;
			}
		}
		AiTacGiveTurn(State, Assassin);
		State.FindUnit(Brute)->Facing = FSimPos(-1.0, 0.0);
		FSimBasicAI Ai;
		OutCommand = Ai.ChooseCommand(State, Content, Assassin);
		return true;
	};

	FSimCommand Open;
	FSimCommand Guarded;
	if (!Choose(false, Open) || !Choose(true, Guarded))
	{
		return false;
	}
	TestTrue(FString::Printf(TEXT("With the brute's back clear it slips round behind it (%s)"), *AiTacDescribe(Open)),
		Open.Type == ESimCommandType::Move);
	TestTrue(FString::Printf(TEXT("With two more blades at its back it strikes from where it stands (%s)"), *AiTacDescribe(Guarded)),
		Guarded.Type == ESimCommandType::Attack);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
