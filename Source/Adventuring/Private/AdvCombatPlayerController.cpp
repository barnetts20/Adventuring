// Adventuring - greybox combat presentation.

#include "AdvCombatPlayerController.h"

#include "AdvCameraPawn.h"
#include "AdvCombatDirector.h"
#include "AdvCombatHUD.h"
#include "AdvUnitActor.h"
#include "InputCoreTypes.h"
#include "SimCardDefs.h"
#include "SimCards.h"
#include "SimCombatMath.h"
#include "SimFormulas.h"
#include "SimPathfinding.h"
#include "SimTypes.h"

namespace
{
	/** 1-9 by index (function-local so it's built after the engine's key table). */
	const FKey& AdvNumberKey(int32 Index)
	{
		static const FKey Keys[9] = { EKeys::One, EKeys::Two, EKeys::Three, EKeys::Four, EKeys::Five,
			EKeys::Six, EKeys::Seven, EKeys::Eight, EKeys::Nine };
		return Keys[FMath::Clamp(Index, 0, 8)];
	}

	FString AdvDescribeStatuses(const FSimUnit& Unit)
	{
		FString Result;
		for (const FSimStatusInstance& Status : Unit.Statuses)
		{
			if (!Result.IsEmpty())
			{
				Result += TEXT(", ");
			}
			Result += FString::Printf(TEXT("%s (%d)"), SimEnums::ToString(Status.Status), Status.Duration);
		}
		return Result;
	}
}

AAdvCombatPlayerController::AAdvCombatPlayerController()
{
	bShowMouseCursor = true;
	bEnableClickEvents = false;
	bEnableMouseOverEvents = false;
	DefaultMouseCursor = EMouseCursor::Default;
}

void AAdvCombatPlayerController::BeginPlay()
{
	Super::BeginPlay();

	FInputModeGameAndUI InputMode;
	InputMode.SetHideCursorDuringCapture(false);
	InputMode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
	SetInputMode(InputMode);
	bShowMouseCursor = true;
}

AAdvCombatDirector* AAdvCombatPlayerController::GetDirector()
{
	if (!CachedDirector.IsValid())
	{
		CachedDirector = AAdvCombatDirector::Find(GetWorld());
	}
	return CachedDirector.Get();
}

AAdvCameraPawn* AAdvCombatPlayerController::GetCameraPawn() const
{
	return Cast<AAdvCameraPawn>(GetPawn());
}

void AAdvCombatPlayerController::PlayerTick(float DeltaTime)
{
	Super::PlayerTick(DeltaTime);

	AAdvCombatDirector* Director = GetDirector();
	if (!Director || !Director->IsReady())
	{
		return;
	}

	if (AAdvCameraPawn* CameraPawn = GetCameraPawn())
	{
		if (!bCameraPlaced)
		{
			CameraPawn->FocusOn(Director->GetGridCenter(), true);
			bCameraPlaced = true;
		}

		// Follow whoever's turn just started.
		int32 FocusUnitId = INDEX_NONE;
		const int32 FocusCounter = Director->GetFocusRequest(FocusUnitId);
		if (FocusCounter != LastFocusCounter)
		{
			LastFocusCounter = FocusCounter;
			if (const FSimUnit* Unit = Director->GetState().FindUnit(FocusUnitId))
			{
				CameraPawn->FocusOn(Director->TileToWorld(Unit->Position));
			}
		}
	}

	UpdateCamera(DeltaTime);
	UpdateHover();
	UpdateHighlightsAndInfo();
	HandleKeys();
	HandleMouse();
}

void AAdvCombatPlayerController::UpdateCamera(float DeltaTime)
{
	AAdvCameraPawn* CameraPawn = GetCameraPawn();
	if (!CameraPawn)
	{
		return;
	}

	FVector2D Pan = FVector2D::ZeroVector;
	if (IsInputKeyDown(EKeys::W) || IsInputKeyDown(EKeys::Up))    { Pan.Y += 1.f; }
	if (IsInputKeyDown(EKeys::S) || IsInputKeyDown(EKeys::Down))  { Pan.Y -= 1.f; }
	if (IsInputKeyDown(EKeys::D) || IsInputKeyDown(EKeys::Right)) { Pan.X += 1.f; }
	if (IsInputKeyDown(EKeys::A) || IsInputKeyDown(EKeys::Left))  { Pan.X -= 1.f; }
	CameraPawn->Pan(Pan.GetSafeNormal(), DeltaTime);

	if (WasInputKeyJustPressed(EKeys::Q)) { CameraPawn->RotateStep(1); }
	if (WasInputKeyJustPressed(EKeys::E)) { CameraPawn->RotateStep(-1); }
	if (WasInputKeyJustPressed(EKeys::MouseScrollUp))   { CameraPawn->Zoom(1.f); }
	if (WasInputKeyJustPressed(EKeys::MouseScrollDown)) { CameraPawn->Zoom(-1.f); }
}

void AAdvCombatPlayerController::UpdateHover()
{
	bHasHoverTile = false;
	AAdvCombatDirector* Director = GetDirector();
	FVector Origin;
	FVector Direction;
	if (!Director || !DeprojectMousePositionToWorld(Origin, Direction) || Direction.Z > -0.01f)
	{
		return;
	}
	const float Distance = (Director->GetGridTopZ() - Origin.Z) / Direction.Z;
	const FVector Point = Origin + Direction * Distance;
	FIntPoint Tile;
	if (Director->WorldToTile(Point, Tile))
	{
		HoverTile = Tile;
		bHasHoverTile = true;
	}
}

void AAdvCombatPlayerController::UpdateHighlightsAndInfo()
{
	AAdvCombatDirector* Director = GetDirector();
	MoveTiles.Reset();
	AttackTiles.Reset();
	CardTiles.Reset();
	CardUnitTargets.Reset();
	PathPreview.Reset();
	HoverInfo.Reset();

	const FSimState& State = Director->GetState();
	const FSimContent& Content = Director->GetContent();
	const int32 UnitId = Director->GetControlledUnitId();
	const FSimUnit* Unit = (UnitId != INDEX_NONE && !Director->HasPendingDecision()) ? State.FindUnit(UnitId) : nullptr;

	if (!SelectedCard.IsNone() && (!Unit || !Unit->Hand.Contains(SelectedCard)))
	{
		SelectedCard = NAME_None;
	}

	FSimPathMap PathMap;
	FSimAttackProfile Profile;
	if (Unit)
	{
		Profile = SimCombatMath::GetAttackProfile(Content, *Unit);
		if (SelectedCard.IsNone())
		{
			if (Unit->Budget.MoveLeft > 0)
			{
				SimPathfinding::BuildPathMap(State, *Unit, Unit->Budget.MoveLeft, PathMap);
				for (const TPair<FIntPoint, int32>& Entry : PathMap.Cost)
				{
					if (Entry.Key != Unit->Position && SimPathfinding::CanEndOn(State, *Unit, Entry.Key))
					{
						MoveTiles.Add(Entry.Key);
					}
				}
				if (bHasHoverTile && MoveTiles.Contains(HoverTile))
				{
					PathMap.GetPath(HoverTile, PathPreview);
				}
			}
			if (!Unit->Budget.bPrimaryUsed && Profile.IsValid())
			{
				// Taunted: only the taunter, if it can be attacked from here (same rule as the sim).
				const FSimUnit* Taunter = State.FindUnit(SimCombatMath::GetTauntSourceId(State, *Unit));
				const bool bForced = Taunter && SimCombatMath::CanAttackFrom(State, Profile, *Unit, Unit->Position, *Taunter);
				for (const FSimUnit& Other : State.Units)
				{
					if (!Other.IsAlive() || Other.Team == Unit->Team || (bForced && Other.Id != Taunter->Id))
					{
						continue;
					}
					if (SimCombatMath::CanAttackFrom(State, Profile, *Unit, Unit->Position, Other))
					{
						AttackTiles.Add(Other.Position);
					}
				}
			}
		}
		else if (const FSimCardDef* Card = Content.FindCard(SelectedCard))
		{
			TArray<FSimCardTargetOption> Options;
			SimCards::ListTargets(State, Content, *Unit, *Card, Options);
			for (const FSimCardTargetOption& Option : Options)
			{
				if (Card->Target == ESimCardTarget::Tile)
				{
					CardTiles.Add(Option.Tile);
				}
				else if (const FSimUnit* Target = State.FindUnit(Option.TargetId))
				{
					CardUnitTargets.Add(Option.TargetId);
					CardTiles.Add(Target->Position);
				}
			}
		}
	}

	// ---- Hover info ----
	if (bHasHoverTile)
	{
		if (const FSimUnit* Other = State.FindUnitAt(HoverTile))
		{
			HoverInfo = FString::Printf(TEXT("%s (%s)\nHP %d/%d   Armor %d   Evasion %d"),
				*Other->Name, SimEnums::ToString(Other->Team), Other->HP, Other->Stats.MaxHP, Other->Stats.Armor, Other->Stats.Evasion);
			if (Other->Guard > 0)
			{
				HoverInfo += FString::Printf(TEXT("   Guard %d"), Other->Guard);
			}
			const FString Statuses = AdvDescribeStatuses(*Other);
			if (!Statuses.IsEmpty())
			{
				HoverInfo += TEXT("\n") + Statuses;
			}
			if (Unit && SelectedCard.IsNone() && AttackTiles.Contains(HoverTile))
			{
				int32 Accuracy = Profile.Accuracy;
				if (Profile.bRanged && SimCombatMath::IsEngaged(State, *Unit))
				{
					Accuracy -= SimFormulas::RangedWhileEngagedPenalty;
				}
				const bool bCover = Profile.bRanged && SimCombatMath::HasCover(State.Grid, Unit->Position, Other->Position);
				const int32 Evasion = Other->Stats.Evasion + (bCover ? SimFormulas::HalfCoverEvasionBonus : 0);
				HoverInfo += FString::Printf(TEXT("\nAttack: %.0f%% to hit, %.0f%% crit, %s%+d%s"),
					100.0 * SimCombatMath::HitChance(Accuracy, Evasion, Profile.CritRangeMin),
					100.0 * SimCombatMath::CritChance(Profile.CritRangeMin),
					*Profile.Damage.ToString(), Profile.DamageBonus,
					bCover ? TEXT(" (cover)") : TEXT(""));
			}
			else if (CardUnitTargets.Contains(Other->Id))
			{
				HoverInfo += TEXT("\nClick to play the card here");
			}
		}
		else
		{
			const FSimTile& Tile = State.Grid.GetTile(HoverTile);
			HoverInfo = FString::Printf(TEXT("(%d, %d) %s"), HoverTile.X, HoverTile.Y, SimEnums::ToString(Tile.Type));
			if (PathPreview.Num() > 0)
			{
				HoverInfo += FString::Printf(TEXT("\nMove: %d of %d movement"), PathMap.GetCost(HoverTile), Unit ? Unit->Budget.MoveLeft : 0);
			}
		}
	}

	TArray<FIntPoint> Hover;
	if (bHasHoverTile)
	{
		Hover.Add(HoverTile);
	}
	Director->SetHighlights(MoveTiles, PathPreview, SelectedCard.IsNone() ? AttackTiles : CardTiles, Hover);
}

void AAdvCombatPlayerController::HandleKeys()
{
	AAdvCombatDirector* Director = GetDirector();
	const FSimState& State = Director->GetState();

	if (WasInputKeyJustPressed(EKeys::H))
	{
		bShowHelp = !bShowHelp;
	}
	if (WasInputKeyJustPressed(EKeys::I))
	{
		bShowIntents = !bShowIntents;
		Director->ShowToast(bShowIntents ? TEXT("Showing enemy intents (debug)") : TEXT("Enemy intents hidden"));
	}
	if (WasInputKeyJustPressed(EKeys::P))
	{
		Director->SetAutoParty(!Director->IsAutoParty());
		Director->ShowToast(Director->IsAutoParty() ? TEXT("Party on autopilot (P to take over)") : TEXT("You command the party"));
	}
	if (WasInputKeyJustPressed(EKeys::F5) || (State.bCombatOver && WasInputKeyJustPressed(EKeys::R)))
	{
		SelectedCard = NAME_None;
		Director->Restart(true);
		return;
	}
	if (WasInputKeyJustPressed(EKeys::F))
	{
		int32 FocusUnitId = Director->GetControlledUnitId();
		if (FocusUnitId == INDEX_NONE)
		{
			Director->GetFocusRequest(FocusUnitId);
		}
		if (const FSimUnit* Unit = State.FindUnit(FocusUnitId))
		{
			if (AAdvCameraPawn* CameraPawn = GetCameraPawn())
			{
				CameraPawn->FocusOn(Director->TileToWorld(Unit->Position));
			}
		}
	}

	if (Director->HasPendingDecision())
	{
		const FSimDecision& Decision = Director->GetPendingDecision();
		for (int32 Index = 0; Index < Decision.Options.Num() && Index < 9; ++Index)
		{
			if (WasInputKeyJustPressed(AdvNumberKey(Index)))
			{
				Director->AnswerDecision(Index);
				return;
			}
		}
		if (WasInputKeyJustPressed(EKeys::X) || WasInputKeyJustPressed(EKeys::Zero))
		{
			Director->AnswerDecision(INDEX_NONE);
		}
		return;
	}

	if (WasInputKeyJustPressed(EKeys::RightMouseButton))
	{
		SelectedCard = NAME_None;
	}
	if (WasInputKeyJustPressed(EKeys::Tab))
	{
		SelectedCard = NAME_None;
		Director->CycleControlledUnit();
	}

	const int32 UnitId = Director->GetControlledUnitId();
	if (UnitId == INDEX_NONE || !Director->IsPlayerTurn())
	{
		return;
	}
	if (WasInputKeyJustPressed(EKeys::SpaceBar) || WasInputKeyJustPressed(EKeys::Enter))
	{
		SelectedCard = NAME_None;
		Submit(FSimCommand::MakeEndTurn(UnitId));
		return;
	}
	if (WasInputKeyJustPressed(EKeys::B))
	{
		Submit(FSimCommand::MakeBrace(UnitId));
		return;
	}
	for (int32 Index = 0; Index < 9; ++Index)
	{
		if (WasInputKeyJustPressed(AdvNumberKey(Index)))
		{
			SelectCard(Index);
			return;
		}
	}
}

void AAdvCombatPlayerController::HandleMouse()
{
	if (!WasInputKeyJustPressed(EKeys::LeftMouseButton))
	{
		return;
	}
	float MouseX = 0.f;
	float MouseY = 0.f;
	if (!GetMousePosition(MouseX, MouseY))
	{
		return;
	}
	if (const AAdvCombatHUD* Hud = Cast<AAdvCombatHUD>(GetHUD()))
	{
		FAdvHudButton Button;
		if (Hud->HitTest(FVector2D(MouseX, MouseY), Button))
		{
			HandleHudButton(Button);
			return;
		}
	}
	HandleWorldClick();
}

void AAdvCombatPlayerController::HandleHudButton(const FAdvHudButton& Button)
{
	AAdvCombatDirector* Director = GetDirector();
	const int32 UnitId = Director->GetControlledUnitId();
	switch (Button.Action)
	{
	case EAdvHudAction::Card:
		SelectCard(Button.Index);
		break;
	case EAdvHudAction::EndTurn:
		if (UnitId != INDEX_NONE)
		{
			SelectedCard = NAME_None;
			Submit(FSimCommand::MakeEndTurn(UnitId));
		}
		break;
	case EAdvHudAction::Brace:
		if (UnitId != INDEX_NONE)
		{
			Submit(FSimCommand::MakeBrace(UnitId));
		}
		break;
	case EAdvHudAction::AutoParty:
		Director->SetAutoParty(!Director->IsAutoParty());
		break;
	case EAdvHudAction::DecisionOption:
		Director->AnswerDecision(Button.Index);
		break;
	case EAdvHudAction::DecisionPass:
		Director->AnswerDecision(INDEX_NONE);
		break;
	case EAdvHudAction::Restart:
		SelectedCard = NAME_None;
		Director->Restart(true);
		break;
	default:
		break;
	}
}

void AAdvCombatPlayerController::HandleWorldClick()
{
	AAdvCombatDirector* Director = GetDirector();
	const int32 UnitId = Director->GetControlledUnitId();
	if (UnitId == INDEX_NONE || !Director->IsPlayerTurn() || !bHasHoverTile)
	{
		return;
	}
	const FSimState& State = Director->GetState();
	const FSimUnit* Target = State.FindUnitAt(HoverTile);

	if (!SelectedCard.IsNone())
	{
		const FSimCardDef* Card = Director->GetContent().FindCard(SelectedCard);
		if (!Card)
		{
			return;
		}
		if (Card->Target == ESimCardTarget::Tile)
		{
			if (CardTiles.Contains(HoverTile))
			{
				Submit(FSimCommand::MakePlayCard(UnitId, SelectedCard, INDEX_NONE, HoverTile));
				return;
			}
		}
		else if (Target && CardUnitTargets.Contains(Target->Id))
		{
			Submit(FSimCommand::MakePlayCard(UnitId, SelectedCard, Target->Id));
			return;
		}
		Director->ShowToast(TEXT("Not a valid target for that card (right click to cancel)"));
		return;
	}

	if (Target && AttackTiles.Contains(HoverTile))
	{
		Submit(FSimCommand::MakeAttack(UnitId, Target->Id));
		return;
	}
	if (MoveTiles.Contains(HoverTile) && PathPreview.Num() > 0)
	{
		Submit(FSimCommand::MakeMove(UnitId, PathPreview));
		return;
	}
	if (Target && Target->Team != ESimTeam::Party)
	{
		Director->ShowToast(TEXT("Out of reach"));
	}
}

void AAdvCombatPlayerController::SelectCard(int32 HandIndex)
{
	AAdvCombatDirector* Director = GetDirector();
	const int32 UnitId = Director->GetControlledUnitId();
	const FSimUnit* Unit = Director->GetState().FindUnit(UnitId);
	if (!Unit || !Director->IsPlayerTurn() || !Unit->Hand.IsValidIndex(HandIndex))
	{
		return;
	}
	const FName CardId = Unit->Hand[HandIndex];
	const FSimCardDef* Card = Director->GetContent().FindCard(CardId);
	if (!Card)
	{
		return;
	}
	if (SelectedCard == CardId)
	{
		SelectedCard = NAME_None;
		return;
	}
	FString Error;
	if (!SimCards::CanPlayNow(Director->GetState(), Director->GetContent(), *Unit, *Card, Error))
	{
		Director->ShowToast(FString::Printf(TEXT("%s: %s"), *Card->Name, *Error));
		return;
	}
	if (Card->Target == ESimCardTarget::Self)
	{
		Submit(FSimCommand::MakePlayCard(UnitId, CardId, UnitId));
		return;
	}
	SelectedCard = CardId;
}

void AAdvCombatPlayerController::Submit(const FSimCommand& Command)
{
	AAdvCombatDirector* Director = GetDirector();
	FString Error;
	if (!Director->SubmitPlayerCommand(Command, Error))
	{
		Director->ShowToast(Error);
		return;
	}
	if (Command.Type == ESimCommandType::PlayCard)
	{
		SelectedCard = NAME_None;
	}
}
