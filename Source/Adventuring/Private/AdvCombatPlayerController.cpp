// Adventuring - greybox combat presentation.

#include "AdvCombatPlayerController.h"

#include "AdvCameraPawn.h"
#include "AdvCampaignSaveGame.h"
#include "AdvCombatDirector.h"
#include "AdvCombatHUD.h"
#include "AdvUnitActor.h"
#include "AdvZoneView.h"
#include "Engine/GameViewportClient.h"
#include "Framework/Application/SlateApplication.h"
#include "InputCoreTypes.h"
#include "SAdvDeckManager.h"
#include "SAdvWorldMap.h"
#include "SimWorldCampaign.h"
#include "SimCardDefs.h"
#include "SimCards.h"
#include "SimCombat.h"
#include "SimCombatMath.h"
#include "SimDelivery.h"
#include "SimFormulas.h"
#include "SimPathfinding.h"
#include "SimTerrainGen.h"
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

	/** Z X C V: the unit's basic actions in order. */
	const FKey& AdvBasicActionKey(int32 Index)
	{
		static const FKey Keys[4] = { EKeys::Z, EKeys::X, EKeys::C, EKeys::V };
		return Keys[FMath::Clamp(Index, 0, 3)];
	}

	/** Basic actions that take discards from hand, and how many (INDEX_NONE: any number). */
	int32 AdvMaxDiscards(FName ActionId)
	{
		if (ActionId == FName(SimFormulas::MindSpikeCardId))
		{
			return SimFormulas::MindSpikeMaxDiscards;
		}
		if (ActionId == FName(SimFormulas::TemptFateCardId))
		{
			return INDEX_NONE;
		}
		if (ActionId == FName(SimFormulas::ForetellCardId))
		{
			return 1; // the heal card to bank
		}
		return 0;
	}

	/** The most extra resource this unit could put into its path bonus right now (0: none). */
	/** The card a Fury action aims with (G, then click): Taunting Throw at an enemy, Stand Fast at an ally. None if it isn't aimed. */
	FName AdvFuryAimCard(ESimPath Path)
	{
		switch (Path)
		{
		case ESimPath::ProtectiveInstinct: return FName(SimFormulas::TauntingThrowCardId);
		case ESimPath::BattleCommand:      return FName(SimFormulas::StandFastCardId);
		default:                           return NAME_None;
		}
	}

	int32 AdvEmpowerMax(const FSimUnit& Unit)
	{
		if (Unit.Budget.bPathBonusUsed)
		{
			return 0;
		}
		if (Unit.Path == ESimPath::Overchannel)
		{
			return FMath::Min(SimFormulas::OverchannelCap(Unit.Level), Unit.ResourceCurrent);
		}
		if (Unit.Path == ESimPath::RighteousSmite)
		{
			return FMath::Min(SimFormulas::PathEmpowerCap(Unit.Level), Unit.ResourceCurrent);
		}
		return 0;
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
	ApplyGameInputMode();
}

void AAdvCombatPlayerController::ApplyGameInputMode()
{
	FInputModeGameAndUI InputMode;
	InputMode.SetHideCursorDuringCapture(false);
	InputMode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
	SetInputMode(InputMode);
	bShowMouseCursor = true;
}

void AAdvCombatPlayerController::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	CloseDeckScreen();
	CloseWorldMap();
	Super::EndPlay(EndPlayReason);
}

void AAdvCombatPlayerController::OpenDeckScreen()
{
	UGameViewportClient* Viewport = GetWorld() ? GetWorld()->GetGameViewport() : nullptr;
	if (DeckScreen.IsValid() || !Viewport)
	{
		return;
	}
	// Open on the hero whose turn it is (or the solo hero).
	FName Subclass;
	if (AAdvCombatDirector* Director = GetDirector())
	{
		const int32 UnitId = Director->GetControlledUnitId() != INDEX_NONE ? Director->GetControlledUnitId() : Director->GetHeroUnitId();
		if (const FSimUnit* Unit = Director->GetState().FindUnit(UnitId))
		{
			Subclass = Unit->TemplateId;
		}
	}
	ClearSelection();

	SAssignNew(DeckScreen, SAdvDeckManager)
		.InitialSubclass(Subclass)
		.OnClose(FSimpleDelegate::CreateUObject(this, &AAdvCombatPlayerController::CloseDeckScreen))
		.OnRestartFight(FSimpleDelegate::CreateUObject(this, &AAdvCombatPlayerController::RestartWithDecks));
	DeckScreenHost = DeckScreen;
	Viewport->AddViewportWidgetContent(DeckScreenHost.ToSharedRef(), 100);

	FInputModeUIOnly InputMode;
	InputMode.SetWidgetToFocus(DeckScreen);
	InputMode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
	SetInputMode(InputMode);
	bShowMouseCursor = true;
	SetPause(true); // enemy turns wait while the screen is open
}

void AAdvCombatPlayerController::CloseDeckScreen()
{
	if (!DeckScreen.IsValid())
	{
		return;
	}
	if (UGameViewportClient* Viewport = GetWorld() ? GetWorld()->GetGameViewport() : nullptr)
	{
		Viewport->RemoveViewportWidgetContent(DeckScreenHost.ToSharedRef());
	}
	DeckScreen.Reset();
	DeckScreenHost.Reset();
	SetPause(false);
	ApplyGameInputMode();
	if (FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().SetAllUserFocusToGameViewport();
	}
}

void AAdvCombatPlayerController::RestartWithDecks()
{
	CloseDeckScreen();
	if (AAdvCombatDirector* Director = GetDirector())
	{
		ClearSelection();
		Empower = 0;
		Director->Restart(false);
	}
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
	if (IsWorldMapOpen() && !IsDeckScreenOpen())
	{
		const bool bZone = WorldMap->IsZoneMode();
		if (bZone != bZoneInput)
		{
			ApplyWorldInputMode(bZone);
		}
		if (bZone)
		{
			HandleZoneInput(DeltaTime);
		}
		return;
	}
	if (IsDeckScreenOpen() || IsWorldMapOpen())
	{
		return; // the deck screen or the world map has the keyboard and mouse
	}

	AAdvCombatDirector* Director = GetDirector();
	if (!Director || !Director->IsReady())
	{
		return;
	}
	if (Director->bOpenWorldOnStart && !bWorldOpenedOnStart)
	{
		bWorldOpenedOnStart = true;
		OpenWorldMap();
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
				CameraPawn->FocusOn(Director->SimToWorld(Unit->Position));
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
	bHasHoverPoint = false;
	AAdvCombatDirector* Director = GetDirector();
	FVector Origin;
	FVector Direction;
	if (!Director || !DeprojectMousePositionToWorld(Origin, Direction) || Direction.Z > -0.01f)
	{
		return;
	}
	// Ray against the ground: start on the flat board, then settle onto the heightfield in a few steps.
	double PlaneZ = Director->GetGridTopZ();
	FSimPos Sim;
	bool bOnBoard = false;
	for (int32 Step = 0; Step < 4; ++Step)
	{
		const double Distance = (PlaneZ - Origin.Z) / Direction.Z;
		bOnBoard = Director->WorldToSim(Origin + Direction * Distance, Sim);
		if (!bOnBoard)
		{
			break;
		}
		PlaneZ = Director->GetGroundZ(Sim);
	}
	if (bOnBoard)
	{
		HoverPoint = Sim;
		bHasHoverPoint = true;
	}
}

namespace
{
	/** Changes whenever anything the movement map depends on changes: who moves, how far, where everyone stands, the terrain. */
	uint32 AdvPathMapKey(const FSimState& State, const FSimUnit& Mover)
	{
		uint32 Key = GetTypeHash(Mover.Id);
		Key = HashCombineFast(Key, GetTypeHash(Mover.Budget.MoveLeft));
		Key = HashCombineFast(Key, GetTypeHash(State.Round));
		Key = HashCombineFast(Key, GetTypeHash(State.TerrainChanges.Num()));
		Key = HashCombineFast(Key, GetTypeHash(State.NextTerrainTag));
		for (const FSimUnit& Other : State.Units)
		{
			Key = HashCombineFast(Key, Other.IsAlive() ? 1u : 0u);
			Key = HashCombineFast(Key, GetTypeHash(Other.Position.X));
			Key = HashCombineFast(Key, GetTypeHash(Other.Position.Y));
		}
		return Key;
	}

	/** Area templates of a card: rings round the aim (unit or point) and round the player. */
	void AdvCardAreas(const FSimCardDef& Card, const FSimUnit& Actor, const FSimUnit* AimUnit, const FSimPos& AimPoint, bool bHasAimPoint,
		TArray<FAdvBoardRing>& OutRings)
	{
		for (const FSimCardEffect& Effect : Card.Effects)
		{
			if (Effect.Radius <= 0.0)
			{
				continue;
			}
			if (Effect.Who == ESimEffectWho::EnemiesNearSelf || Effect.Who == ESimEffectWho::AlliesNearSelf)
			{
				// Within Radius of the player's edge.
				const FAdvBoardRing Ring{ Actor.Position, Actor.Radius + Effect.Radius };
				OutRings.AddUnique(Ring);
			}
			else if (Effect.Who == ESimEffectWho::EnemiesNearTarget)
			{
				if (AimUnit)
				{
					const FAdvBoardRing Ring{ AimUnit->Position, AimUnit->Radius + Effect.Radius };
					OutRings.AddUnique(Ring);
				}
				else if (bHasAimPoint)
				{
					const FAdvBoardRing Ring{ AimPoint, Effect.Radius };
					OutRings.AddUnique(Ring);
				}
			}
		}
	}

	/**
	 * The aim preview as hover text: the spread, then who gets struck how often and for how much of the damage, most
	 * first. Units on the aimer's side are flagged, since collision combat hits whoever is in the way.
	 */
	FString AdvDescribePreview(const FSimState& State, const FSimUnit& Aimer, const FSimCastPreview& Preview, bool bShares)
	{
		FString Text = FString::Printf(TEXT("\nAim spread: %.1f deg (one sigma)"), Preview.ErrorDegrees);
		TArray<TPair<int32, double>> Rows;
		for (const TPair<int32, double>& Pair : Preview.StruckChance)
		{
			Rows.Add(Pair);
		}
		Rows.Sort([&Preview](const TPair<int32, double>& A, const TPair<int32, double>& B)
		{
			return Preview.DamageShare.FindRef(A.Key) > Preview.DamageShare.FindRef(B.Key);
		});
		constexpr int32 MaxRows = 6;
		for (int32 Index = 0; Index < Rows.Num() && Index < MaxRows; ++Index)
		{
			const FSimUnit* Struck = State.FindUnit(Rows[Index].Key);
			if (!Struck || Rows[Index].Value < 0.005)
			{
				continue;
			}
			const bool bOwn = Struck->Team == Aimer.Team;
			Text += FString::Printf(TEXT("\n  %s%s: %.0f%% struck"), *Struck->Name, bOwn ? TEXT(" (ALLY)") : TEXT(""), 100.0 * Rows[Index].Value);
			if (bShares)
			{
				Text += FString::Printf(TEXT(", ~%.2fx damage"), Preview.DamageShare.FindRef(Rows[Index].Key));
			}
		}
		if (Rows.Num() == 0)
		{
			Text += TEXT("\n  strikes no one");
		}
		return Text;
	}

	/** Everyone an aimed card would land on (every effect), as footprints. */
	void AdvCardAffected(const FSimState& State, const FSimUnit& Actor, const FSimCardDef& Card, int32 TargetId, const FSimPos& Point,
		TArray<FAdvBoardDisc>& OutDiscs)
	{
		TArray<int32> Seen;
		for (const FSimCardEffect& Effect : Card.Effects)
		{
			if (Effect.Who == ESimEffectWho::Self)
			{
				continue;
			}
			TArray<int32> Affected;
			SimCards::CollectAffected(State, Actor, Card, Effect, TargetId, Point, Affected);
			for (const int32 Id : Affected)
			{
				const FSimUnit* Hit = State.FindUnit(Id);
				if (Hit && !Seen.Contains(Id))
				{
					Seen.Add(Id);
					OutDiscs.Add({ Hit->Position, Hit->Radius });
				}
			}
		}
	}
}

void AAdvCombatPlayerController::UpdateHighlightsAndInfo()
{
	AAdvCombatDirector* Director = GetDirector();
	AttackTargets.Reset();
	CardUnitTargets.Reset();
	PathPreview.Reset();
	PathGoal = FSimPos::Unset();
	PathCost = 0.0;
	bHoverAimValid = false;
	HoverAimError.Reset();
	HoverAimPreviewText.Reset();
	HoverInfo.Reset();
	FAdvBoardMarks Marks;

	const FSimState& State = Director->GetState();
	const FSimContent& Content = Director->GetContent();
	const int32 UnitId = Director->GetControlledUnitId();
	const FSimUnit* Unit = (UnitId != INDEX_NONE && !Director->HasPendingDecision()) ? State.FindUnit(UnitId) : nullptr;
	const FSimUnit* HoverUnit = bHasHoverPoint ? State.FindUnitAt(HoverPoint) : nullptr;

	if (!SelectedCard.IsNone() && (!Unit || !Unit->Hand.Contains(SelectedCard)))
	{
		SelectedCard = NAME_None;
	}
	if (!SelectedBasicAction.IsNone())
	{
		const FSimCardDef* Action = Content.FindCard(SelectedBasicAction);
		FString ActionError;
		if (!Unit || !Action || !SimCards::CanUseBasicAction(State, Content, *Unit, *Action, ActionError))
		{
			SelectedBasicAction = NAME_None;
		}
	}
	// Marks are hand indices: drop them if the hand moved under them or nothing is collecting discards.
	if (!IsPickingDiscards() || !Unit || DiscardMarks.ContainsByPredicate([Unit](int32 Index) { return !Unit->Hand.IsValidIndex(Index); }))
	{
		DiscardMarks.Reset();
	}
	Empower = Unit ? FMath::Clamp(Empower, 0, AdvEmpowerMax(*Unit)) : 0;
	FString FuryError;
	if (bAimingFuryThrow && (!Unit || AdvFuryAimCard(Unit->Path).IsNone() || !SimCombat::CanUseFuryAction(*Unit, FuryError)))
	{
		bAimingFuryThrow = false;
	}
	if (bAimingFace && (!Unit || Unit->Budget.MoveLeft < SimFormulas::FaceMoveCost))
	{
		bAimingFace = false;
	}
	// The card whose targets to show: the selected hand card, the basic action being aimed, or the aimed Fury action.
	FName AimCard = bAimingFuryThrow ? AdvFuryAimCard(Unit->Path) : SelectedCard;
	if (AimCard.IsNone() && !SelectedBasicAction.IsNone())
	{
		const FSimCardDef* Action = Content.FindCard(SelectedBasicAction);
		AimCard = (Action && Action->Target != ESimCardTarget::Self) ? SelectedBasicAction : NAME_None;
	}

	// The movement map: only rebuilt when the board changes.
	if (!Unit || Unit->Budget.MoveLeft <= 0.0)
	{
		bHasPathMap = false;
		MoveCells.Reset();
	}
	else
	{
		const uint32 Key = AdvPathMapKey(State, *Unit);
		if (!bHasPathMap || Key != PathMapKey)
		{
			SimPathfinding::BuildPathMap(State, *Unit, Unit->Budget.MoveLeft, PathMap);
			PathMapKey = Key;
			bHasPathMap = true;
			MoveCells.Reset();
			for (int32 Node = 0; Node < PathMap.NodeCost.Num(); ++Node)
			{
				if (PathMap.NodeCost[Node] >= 0.0)
				{
					MoveCells.Add(PathMap.NodeCentre(Node));
				}
			}
		}
	}

	FSimAttackProfile Profile;
	if (Unit)
	{
		Profile = SimCombatMath::GetAttackProfile(Content, *Unit);
		if (bAimingFace)
		{
			// Picking a direction: no move or attack highlights.
		}
		else if (AimCard.IsNone())
		{
			if (bHasPathMap)
			{
				Marks.MoveCells = MoveCells;
				// Walk to the exact point under the cursor; failing that, the nearest reachable cell centre around it
				// (so a click just inside a wall's shadow still goes somewhere sensible).
				if (bHasHoverPoint && !HoverUnit)
				{
					const double Budget = Unit->Budget.MoveLeft + SimGeo::Epsilon;
					FSimPos Goal = HoverPoint;
					double Cost = PathMap.GetCost(Goal);
					if (Cost < 0.0 || Cost > Budget)
					{
						Cost = -1.0;
						const int32 Node = PathMap.NodeIndex(HoverPoint);
						if (Node != INDEX_NONE)
						{
							double Best = TNumericLimits<double>::Max();
							const int32 NX = Node % PathMap.NavWidth;
							const int32 NY = Node / PathMap.NavWidth;
							for (int32 DY = -1; DY <= 1; ++DY)
							{
								for (int32 DX = -1; DX <= 1; ++DX)
								{
									const int32 X = NX + DX;
									const int32 Y = NY + DY;
									if (X < 0 || Y < 0 || X >= PathMap.NavWidth || Y >= PathMap.NavHeight)
									{
										continue;
									}
									const int32 Candidate = Y * PathMap.NavWidth + X;
									const double CandidateCost = PathMap.NodeCost[Candidate];
									const FSimPos Centre = PathMap.NodeCentre(Candidate);
									const double Away = SimGeo::Distance(Centre, HoverPoint);
									if (CandidateCost >= 0.0 && CandidateCost <= Budget && Away < Best)
									{
										Best = Away;
										Goal = Centre;
										Cost = CandidateCost;
									}
								}
							}
						}
					}
					if (Cost >= 0.0 && SimGeo::Distance(Goal, Unit->Position) > 0.05 && PathMap.GetPath(Goal, PathPreview))
					{
						PathGoal = Goal;
						PathCost = Cost;
						Marks.Path.Add(Unit->Position);
						Marks.Path.Append(PathPreview);
						Marks.Hover.Add({ Goal, Unit->Radius });
					}
					else
					{
						PathPreview.Reset();
					}
				}
			}
			if (!Unit->Budget.bPrimaryUsed && Profile.IsValid())
			{
				// The attack's reach, edge to edge: an enemy whose edge crosses this ring can be hit (sight permitting).
				// Two loadouts: the usual weapon's ring, and the other one's (a javelin's throw, a Marksman's sword).
				Marks.Reach.Add({ Unit->Position, Unit->Radius + Profile.Range });
				const ESimLoadout OtherLoadout = Profile.Loadout == ESimLoadout::Melee ? ESimLoadout::Ranged : ESimLoadout::Melee;
				if (SimCombatMath::HasLoadout(Content, *Unit, OtherLoadout))
				{
					Marks.Reach.Add({ Unit->Position, Unit->Radius + SimCombatMath::GetAttackProfile(Content, *Unit, OtherLoadout).Range });
				}
				// Taunted: only the taunter, if the weapon the attack would use can reach it (same rule as the sim).
				const FSimUnit* Taunter = State.FindUnit(SimCombatMath::GetTauntSourceId(State, *Unit));
				for (const FSimUnit& Other : State.Units)
				{
					ESimLoadout Using = ESimLoadout::Primary;
					if (!Other.IsAlive() || Other.Team == Unit->Team
						|| !SimCombatMath::BasicAttackLoadout(State, Content, *Unit, Other, ESimLoadout::Primary, Using))
					{
						continue;
					}
					const bool bForced = Taunter && Taunter->Id != Other.Id
						&& SimCombatMath::CanAttackFrom(State, SimCombatMath::GetAttackProfile(Content, *Unit, Using), *Unit, Unit->Position, *Taunter);
					if (!bForced)
					{
						AttackTargets.Add(Other.Id);
						Marks.Targets.Add({ Other.Position, Other.Radius });
					}
				}
			}
		}
		else if (const FSimCardDef* Card = Content.FindCard(AimCard))
		{
			const double Reach = SimCards::GetReach(Content, *Unit, *Card);
			if (Reach > 0.0)
			{
				Marks.Reach.Add({ Unit->Position, Unit->Radius + Reach });
			}
			if (Card->Target == ESimCardTarget::Tile)
			{
				// Point cards aim anywhere: check the point under the cursor.
				if (bHasHoverPoint && Card->IsAimed())
				{
					// Collision delivery: show where the casts would really go. The scatter dots are sampled casts (where
					// each lob came down, or each shot or pellet stopped); the rings are the blast; units in the odds are marked.
					bHoverAimValid = SimCards::ValidateTarget(State, Content, *Unit, *Card, INDEX_NONE, HoverPoint, HoverAimError);
					Marks.Hover.Add({ HoverPoint, 0.15 });
					if (bHoverAimValid)
					{
						const FSimCastPreview& Preview = GetAimPreview(State, Content, *Unit, Card, nullptr, HoverPoint);
						for (const FSimPos& End : Preview.Ends)
						{
							Marks.Hover.Add({ End, 0.05 });
						}
						for (const TPair<int32, double>& Pair : Preview.StruckChance)
						{
							const FSimUnit* Struck = State.FindUnit(Pair.Key);
							if (Struck && Pair.Value >= 0.02)
							{
								Marks.Targets.Add({ Struck->Position, Struck->Radius });
							}
						}
						const FSimCardDelivery& Delivery = Card->Delivery;
						if (Delivery.Burst > 0.0)
						{
							Marks.Areas.AddUnique({ HoverPoint, Delivery.Burst });
							Marks.Areas.AddUnique({ HoverPoint, Delivery.Burst * 0.5 });
						}
						if (Delivery.Area > 0.0)
						{
							// A storm: its strikes land within this of where it settles.
							Marks.Areas.AddUnique({ HoverPoint, Delivery.Area });
						}
						if (Delivery.Kind == ESimDeliveryKind::Spray && Delivery.Cone > 0.0)
						{
							// The cone's edges, out to the card's reach.
							const FSimPos Toward = HoverPoint - Unit->Position;
							const double Base = SimGeo::AngleOf(Toward.IsZero() ? FSimPos(1.0, 0.0) : Toward);
							const double Length = Unit->Radius + SimCards::GetReach(Content, *Unit, *Card);
							Marks.Path.Add(Unit->Position + SimGeo::FromAngle(Base - 0.5 * Delivery.Cone) * Length);
							Marks.Path.Add(Unit->Position);
							Marks.Path.Add(Unit->Position + SimGeo::FromAngle(Base + 0.5 * Delivery.Cone) * Length);
						}
						HoverAimPreviewText = AdvDescribePreview(State, *Unit, Preview, true);
					}
				}
				else if (bHasHoverPoint)
				{
					bHoverAimValid = SimCards::ValidateTarget(State, Content, *Unit, *Card, INDEX_NONE, HoverPoint, HoverAimError);
					AdvCardAreas(*Card, *Unit, nullptr, HoverPoint, true, Marks.Areas);
					const bool bArea = Marks.Areas.Num() > 0;
					// A landing spot shows the unit's footprint; an area shows a small aim mark.
					Marks.Hover.Add({ HoverPoint, bArea ? 0.15 : Unit->Radius });
					if (bHoverAimValid)
					{
						AdvCardAffected(State, *Unit, *Card, INDEX_NONE, HoverPoint, Marks.Targets);
					}
				}
			}
			else
			{
				TArray<FSimCardTargetOption> Options;
				SimCards::ListTargets(State, Content, *Unit, *Card, Options);
				for (const FSimCardTargetOption& Option : Options)
				{
					if (const FSimUnit* Target = State.FindUnit(Option.TargetId))
					{
						CardUnitTargets.AddUnique(Option.TargetId);
						Marks.Targets.Add({ Target->Position, Target->Radius });
					}
				}
				const bool bAimingAtTarget = HoverUnit && CardUnitTargets.Contains(HoverUnit->Id);
				AdvCardAreas(*Card, *Unit, bAimingAtTarget ? HoverUnit : nullptr, FSimPos::Unset(), false, Marks.Areas);
				if (Card->IsAimed() && (bAimingAtTarget || Card->Target == ESimCardTarget::Self))
				{
					// A delivered card at a unit (a seek, a spray, a bolt that bursts) or out from the player (a nova):
					// sample the casts and mark everyone they could reach, friends included.
					const bool bNova = Card->Target == ESimCardTarget::Self;
					const FSimUnit* Aimed = bNova ? nullptr : HoverUnit;
					const FSimPos Aim = bNova ? Unit->Position : HoverUnit->Position;
					const FSimCastPreview& Preview = GetAimPreview(State, Content, *Unit, Card, Aimed, Aim);
					Marks.Targets.Reset();
					for (const TPair<int32, double>& Pair : Preview.StruckChance)
					{
						const FSimUnit* Struck = State.FindUnit(Pair.Key);
						if (Struck && Pair.Value >= 0.02)
						{
							Marks.Targets.Add({ Struck->Position, Struck->Radius });
						}
					}
					for (const FSimPos& End : Preview.Ends)
					{
						Marks.Hover.Add({ End, 0.05 });
					}
					const FSimCardDelivery& Delivery = Card->Delivery;
					if (bNova)
					{
						// The ring it goes out to: its burst, or (a spin) the weapon's reach.
						Marks.Areas.AddUnique({ Unit->Position, Unit->Radius + (Delivery.Burst > 0.0 ? Delivery.Burst : Profile.Range) });
					}
					else if (Delivery.Burst > 0.0)
					{
						Marks.Areas.AddUnique({ Aim, Delivery.Burst });
					}
					if ((Delivery.Kind == ESimDeliveryKind::Spray && Delivery.Cone > 0.0) || Delivery.Kind == ESimDeliveryKind::Sweep)
					{
						// The fan's edges: a spray's cone out to the card's reach, a sweep's arc out to the weapon's.
						const FSimPos Toward = Aim - Unit->Position;
						const double Base = SimGeo::AngleOf(Toward.IsZero() ? FSimPos(1.0, 0.0) : Toward);
						const double Width = Delivery.Kind == ESimDeliveryKind::Spray ? Delivery.Cone
							: (Delivery.Arc > 0.0 ? Delivery.Arc : (Profile.Weapon ? Profile.Weapon->SwingDegrees() : 90.0));
						const double Length = Unit->Radius + (Delivery.Kind == ESimDeliveryKind::Spray ? SimCards::GetReach(Content, *Unit, *Card) : Profile.Range);
						Marks.Path.Add(Unit->Position + SimGeo::FromAngle(Base - 0.5 * Width) * Length);
						Marks.Path.Add(Unit->Position);
						Marks.Path.Add(Unit->Position + SimGeo::FromAngle(Base + 0.5 * Width) * Length);
					}
					HoverAimPreviewText = AdvDescribePreview(State, *Unit, Preview, true);
					if (Delivery.bSelective)
					{
						HoverAimPreviewText += TEXT("\nSelective: your side is spared");
					}
				}
				else if (bAimingAtTarget)
				{
					// Show who the card would actually land on from this aim.
					Marks.Targets.Reset();
					AdvCardAffected(State, *Unit, *Card, HoverUnit->Id, FSimPos::Unset(), Marks.Targets);
					Marks.Targets.Add({ HoverUnit->Position, HoverUnit->Radius });
				}
			}
		}
	}

	// ---- Hover info ----
	if (bHasHoverPoint)
	{
		if (HoverUnit)
		{
			const FSimUnit* Other = HoverUnit;
			HoverInfo = FString::Printf(TEXT("%s (%s)\nHP %d/%d   Armor %d   Evasion %d (slips up to %s)"),
				*Other->Name, SimEnums::ToString(Other->Team), Other->HP, Other->Stats.MaxHP, Other->Stats.Armor, Other->GetEvasion(),
				*SimGeo::Metres(SimDelivery::JinkMetres(*Other)));
			if (Other->Guard > 0)
			{
				HoverInfo += FString::Printf(TEXT("   Guard %d"), Other->Guard);
			}
			const FString Statuses = AdvDescribeStatuses(*Other);
			if (!Statuses.IsEmpty())
			{
				HoverInfo += TEXT("\n") + Statuses;
			}
			if (Unit && Other != Unit)
			{
				HoverInfo += FString::Printf(TEXT("\n%s away (edge to edge)"), *SimGeo::Metres(FMath::Max(0.0, SimGeo::Gap(*Unit, *Other))));
			}
			if (Unit && AimCard.IsNone() && AttackTargets.Contains(Other->Id))
			{
				// Collision combat: no hit roll. A swing lands on whatever the blade meets first; a shot is sampled.
				const FSimCastPreview& Preview = GetAimPreview(State, Content, *Unit, nullptr, Other, Other->Position);
				const bool bCover = Profile.bRanged && SimCombatMath::HasCover(State.Grid, Unit->Position, Other->Position);
				HoverInfo += FString::Printf(TEXT("\nAttack: %.0f%% crit on contact, %s%+d%s"),
					100.0 * SimCombatMath::CritChance(Profile.CritChance), *Profile.Damage.ToString(), Profile.DamageBonus,
					bCover ? TEXT(" (low cover: half the shots that reach it stop)") : TEXT(""));
				if (!Profile.bRanged)
				{
					int32 FirstId = INDEX_NONE;
					double Lands = 0.0;
					for (const TPair<int32, double>& Pair : Preview.StruckChance)
					{
						FirstId = Pair.Key;
						Lands = Pair.Value;
					}
					const FSimUnit* First = State.FindUnit(FirstId);
					if (!First)
					{
						HoverInfo += TEXT("\nSwing: the blade meets nothing");
					}
					else if (First->Id == Other->Id)
					{
						HoverInfo += FString::Printf(TEXT("\nSwing lands (%.0f%%)"), 100.0 * Lands);
					}
					else
					{
						HoverInfo += FString::Printf(TEXT("\nSwing meets %s%s first, in the sweep"), *First->Name, First->Team == Unit->Team ? TEXT(" (ALLY)") : TEXT(""));
					}
				}
				else
				{
					HoverInfo += AdvDescribePreview(State, *Unit, Preview, false);
					for (const FSimPos& End : Preview.Ends)
					{
						Marks.Hover.Add({ End, 0.05 });
					}
				}
			}
			else if (CardUnitTargets.Contains(Other->Id))
			{
				// A delivered card shows its odds from this aim (who it could reach, friends too).
				HoverInfo += HoverAimPreviewText;
				HoverInfo += SelectedBasicAction.IsNone() ? TEXT("\nClick to play the card here") : TEXT("\nClick to use it here");
			}
			else if (bHoverAimValid && !HoverAimPreviewText.IsEmpty())
			{
				// An aimed card pointed at a unit: the odds from this aim.
				HoverInfo += HoverAimPreviewText;
				HoverInfo += SelectedBasicAction.IsNone() ? TEXT("\nClick to play the card here") : TEXT("\nClick to use it here");
			}
		}
		else
		{
			// What the ground is right here: off the board, in something, hard going, raised, or open.
			const TCHAR* Ground = TEXT("Open");
			if (!State.Grid.IsInBounds(HoverPoint))
			{
				Ground = TEXT("off the board");
			}
			else if (const int32 Block = State.Grid.BlockAt(HoverPoint, 0.05); Block > 0)
			{
				Ground = Block == 2 ? TEXT("Wall") : TEXT("LowWall");
			}
			else if (State.Grid.MoveMultiplierAt(HoverPoint) > 1.0)
			{
				Ground = TEXT("Difficult");
			}
			HoverInfo = FString::Printf(TEXT("(%.1f, %.1f) m  %s"), HoverPoint.X, HoverPoint.Y, Ground);
			const double GroundHeight = State.Grid.IsInBounds(HoverPoint) ? State.Grid.HeightAt(HoverPoint) : 0.0;
			if (GroundHeight >= 0.05)
			{
				HoverInfo += FString::Printf(TEXT(", %s up"), *SimGeo::Metres(GroundHeight));
			}
			if (PathPreview.Num() > 0 && Unit)
			{
				HoverInfo += FString::Printf(TEXT("\nWalk: %s of %s movement"), *SimGeo::Metres(PathCost), *SimGeo::Metres(Unit->Budget.MoveLeft));
			}
			else if (!AimCard.IsNone())
			{
				if (bHoverAimValid)
				{
					HoverInfo += HoverAimPreviewText;
					HoverInfo += SelectedBasicAction.IsNone() ? TEXT("\nClick to play the card here") : TEXT("\nClick to use it here");
				}
				else if (!HoverAimError.IsEmpty())
				{
					HoverInfo += FString(TEXT("\n")) + HoverAimError;
				}
			}
		}
	}

	if (bAimingFace && Unit && bHasHoverPoint)
	{
		const FSimPos Toward = HoverPoint - Unit->Position;
		if (Toward.Size() < 0.05)
		{
			HoverInfo = TEXT("Pick a point away from the unit");
		}
		else
		{
			// Compass bearing on the board: 0 is up (sim -Y), clockwise.
			const double Bearing = FMath::Fmod(SimGeo::AngleOf(Toward) + 450.0, 360.0);
			HoverInfo = FString::Printf(TEXT("Face this way (%.0f deg) for %s of movement"), Bearing, *SimGeo::Metres(SimFormulas::FaceMoveCost));
			Marks.Path.Add(Unit->Position);
			Marks.Path.Add(Unit->Position + Toward.Normal() * (Unit->Radius + 1.0));
		}
	}

	if (bHasHoverPoint && Marks.Hover.Num() == 0)
	{
		Marks.Hover.Add({ HoverPoint, 0.12 });
	}
	Director->SetMarks(Marks);
}

void AAdvCombatPlayerController::HandleKeys()
{
	AAdvCombatDirector* Director = GetDirector();
	const FSimState& State = Director->GetState();

	if (WasInputKeyJustPressed(EKeys::K))
	{
		OpenDeckScreen();
		return;
	}
	if (WasInputKeyJustPressed(EKeys::O) || (State.bCombatOver && Director->IsWorldFight() && WasInputKeyJustPressed(EKeys::R)))
	{
		OpenWorldMap();
		return;
	}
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
		ClearSelection();
		Empower = 0;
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
				CameraPawn->FocusOn(Director->SimToWorld(Unit->Position));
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
		ClearSelection();
	}
	if (WasInputKeyJustPressed(EKeys::M))
	{
		ToggleControlMode();
	}
	if (WasInputKeyJustPressed(EKeys::Tab))
	{
		ClearSelection();
		Empower = 0;
		if (Director->IsSoloHero())
		{
			Director->CycleHero();
			if (const FSimUnit* Hero = Director->GetState().FindUnit(Director->GetHeroUnitId()))
			{
				Director->ShowToast(FString::Printf(TEXT("You play %s; the AI plays the rest"), *Hero->Name));
			}
		}
		else
		{
			Director->CycleControlledUnit();
		}
	}

	const int32 UnitId = Director->GetControlledUnitId();
	if (UnitId == INDEX_NONE || !Director->IsPlayerTurn())
	{
		return;
	}
	if (WasInputKeyJustPressed(EKeys::SpaceBar) || WasInputKeyJustPressed(EKeys::Enter))
	{
		ClearSelection();
		Empower = 0;
		Submit(FSimCommand::MakeEndTurn(UnitId));
		return;
	}
	for (int32 Index = 0; Index < 4; ++Index)
	{
		if (WasInputKeyJustPressed(AdvBasicActionKey(Index)))
		{
			UseBasicAction(Index);
			return;
		}
	}
	if (WasInputKeyJustPressed(EKeys::LeftBracket))
	{
		AdjustEmpower(-1);
	}
	if (WasInputKeyJustPressed(EKeys::RightBracket))
	{
		AdjustEmpower(1);
	}
	if (WasInputKeyJustPressed(EKeys::B))
	{
		Submit(FSimCommand::MakeBrace(UnitId));
		return;
	}
	if (WasInputKeyJustPressed(EKeys::G))
	{
		UseFuryAction(UnitId);
		return;
	}
	if (WasInputKeyJustPressed(EKeys::T))
	{
		ToggleAimFace();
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
			ClearSelection();
			Empower = 0;
			Submit(FSimCommand::MakeEndTurn(UnitId));
		}
		break;
	case EAdvHudAction::BasicAction:
		UseBasicAction(Button.Index);
		break;
	case EAdvHudAction::EmpowerDown:
		AdjustEmpower(-1);
		break;
	case EAdvHudAction::EmpowerUp:
		AdjustEmpower(1);
		break;
	case EAdvHudAction::Brace:
		if (UnitId != INDEX_NONE)
		{
			Submit(FSimCommand::MakeBrace(UnitId));
		}
		break;
	case EAdvHudAction::FuryAction:
		if (UnitId != INDEX_NONE)
		{
			UseFuryAction(UnitId);
		}
		break;
	case EAdvHudAction::AutoParty:
		Director->SetAutoParty(!Director->IsAutoParty());
		break;
	case EAdvHudAction::ControlMode:
		ToggleControlMode();
		break;
	case EAdvHudAction::Face:
		ToggleAimFace();
		break;
	case EAdvHudAction::DecisionOption:
		Director->AnswerDecision(Button.Index);
		break;
	case EAdvHudAction::DecisionPass:
		Director->AnswerDecision(INDEX_NONE);
		break;
	case EAdvHudAction::Restart:
		ClearSelection();
		Empower = 0;
		if (Director->IsWorldFight())
		{
			OpenWorldMap();
			break;
		}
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
	if (UnitId == INDEX_NONE || !Director->IsPlayerTurn() || !bHasHoverPoint)
	{
		return;
	}
	const FSimState& State = Director->GetState();
	const FSimUnit* Target = State.FindUnitAt(HoverPoint);

	if (bAimingFace)
	{
		Submit(FSimCommand::MakeFace(UnitId, HoverPoint));
		return;
	}

	if (bAimingFuryThrow)
	{
		if (Target && CardUnitTargets.Contains(Target->Id))
		{
			Submit(FSimCommand::MakeFuryAction(UnitId, Target->Id));
			return;
		}
		const FSimUnit* Aimer = State.FindUnit(UnitId);
		Director->ShowToast(Aimer && Aimer->Path == ESimPath::BattleCommand
			? TEXT("Not a valid ally for Stand Fast (right click to cancel)")
			: TEXT("Not a valid target for Taunting Throw (right click to cancel)"));
		return;
	}

	if (!SelectedBasicAction.IsNone())
	{
		const FSimCardDef* Action = Director->GetContent().FindCard(SelectedBasicAction);
		if (!Action || Action->Target == ESimCardTarget::Self)
		{
			Director->ShowToast(TEXT("Mark cards to discard, then press the action again (right click to cancel)"));
			return;
		}
		const FSimUnit* Actor = State.FindUnit(UnitId);
		FSimCommand Command;
		if (Action->Target == ESimCardTarget::Tile && bHoverAimValid)
		{
			Command = FSimCommand::MakeBasicAction(UnitId, SelectedBasicAction, INDEX_NONE, HoverPoint);
		}
		else if (Action->Target != ESimCardTarget::Tile && Target && CardUnitTargets.Contains(Target->Id))
		{
			Command = FSimCommand::MakeBasicAction(UnitId, SelectedBasicAction, Target->Id);
		}
		else
		{
			Director->ShowToast(FString::Printf(TEXT("Not a valid target for %s (right click to cancel)"), *Action->Name));
			return;
		}
		for (const int32 Index : DiscardMarks)
		{
			if (Actor && Actor->Hand.IsValidIndex(Index))
			{
				Command.Discards.Add(Actor->Hand[Index]);
			}
		}
		Submit(Command);
		return;
	}

	if (!SelectedCard.IsNone())
	{
		const FSimCardDef* Card = Director->GetContent().FindCard(SelectedCard);
		if (!Card)
		{
			return;
		}
		// Cards that pick a second thing (deck rework): a leap point, a target per missile or arrow, or an ally.
		if (Card->PickKind == ESimCardPick::Point)
		{
			if (!PickedPoint.IsSet())
			{
				if (Target)
				{
					Director->ShowToast(TEXT("First click where to leap to (right click to cancel)"));
					return;
				}
				PickedPoint = HoverPoint;
				Director->ShowToast(TEXT("Now click the enemy to shoot from there"));
				return;
			}
			if (Target && Target->Team != State.FindUnit(UnitId)->Team)
			{
				Submit(FSimCommand::MakePlayCard(UnitId, SelectedCard, Target->Id, PickedPoint));
				return;
			}
			PickedPoint = HoverPoint;
			Director->ShowToast(TEXT("Leap point moved; click the enemy to shoot"));
			return;
		}
		if (Card->PickKind == ESimCardPick::Enemies && Card->Target == ESimCardTarget::Enemy)
		{
			const FSimUnit* Actor = State.FindUnit(UnitId);
			const int32 Wanted = Actor ? SimCards::MaxPicks(*Actor, *Card) - (Card->HasEffect(ESimEffectType::Missiles) ? SimFormulas::OverchannelCap(Actor->Level) : 0)
				+ (Card->HasEffect(ESimEffectType::Missiles) ? FMath::Max(0, Empower) : 0) : 1;
			if (Target && CardUnitTargets.Contains(Target->Id))
			{
				PickedIds.Add(Target->Id);
			}
			else if (PickedIds.Num() == 0)
			{
				Director->ShowToast(TEXT("Click an enemy for each shot (right click to cancel)"));
				return;
			}
			// Done when every shot has a target, or on a click off the enemies (the rest go to the first pick).
			if (PickedIds.Num() >= Wanted || !Target || !CardUnitTargets.Contains(Target->Id))
			{
				const TArray<int32> Picks = PickedIds;
				Submit(FSimCommand::MakePlayCard(UnitId, SelectedCard, Picks[0], FSimPos::Unset(), Picks));
				return;
			}
			Director->ShowToast(FString::Printf(TEXT("%d of %d picked: click the next target, or the ground to finish"), PickedIds.Num(), Wanted));
			return;
		}
		if (Card->PickKind == ESimCardPick::Ally)
		{
			const FSimUnit* Actor = State.FindUnit(UnitId);
			if (PickedIds.Num() == 0)
			{
				if (Target && CardUnitTargets.Contains(Target->Id))
				{
					PickedIds.Add(Target->Id);
					Director->ShowToast(TEXT("Now click the ally it should go after"));
					return;
				}
				Director->ShowToast(TEXT("Not a valid target for that card (right click to cancel)"));
				return;
			}
			if (Target && Actor && Target->Team == Actor->Team && Target->Id != UnitId)
			{
				const int32 EnemyId = PickedIds[0];
				Submit(FSimCommand::MakePlayCard(UnitId, SelectedCard, EnemyId, FSimPos::Unset(), TArray<int32>{ Target->Id }));
				return;
			}
			Director->ShowToast(TEXT("Click an ally (not yourself) for it to go after"));
			return;
		}
		if (Card->Target == ESimCardTarget::Tile)
		{
			if (bHoverAimValid)
			{
				Submit(FSimCommand::MakePlayCard(UnitId, SelectedCard, INDEX_NONE, HoverPoint));
				return;
			}
			Director->ShowToast(HoverAimError.IsEmpty() ? FString(TEXT("Can't aim that card there (right click to cancel)"))
				: FString::Printf(TEXT("%s (right click to cancel)"), *HoverAimError));
			return;
		}
		else if (Target && CardUnitTargets.Contains(Target->Id))
		{
			Submit(FSimCommand::MakePlayCard(UnitId, SelectedCard, Target->Id));
			return;
		}
		Director->ShowToast(TEXT("Not a valid target for that card (right click to cancel)"));
		return;
	}

	if (Target && AttackTargets.Contains(Target->Id))
	{
		Submit(FSimCommand::MakeAttack(UnitId, Target->Id));
		return;
	}
	if (!Target && PathPreview.Num() > 0)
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
	if (IsPickingDiscards())
	{
		if (DiscardMarks.Contains(HandIndex))
		{
			DiscardMarks.Remove(HandIndex);
			return;
		}
		const int32 MaxDiscards = AdvMaxDiscards(SelectedBasicAction);
		if (MaxDiscards != INDEX_NONE && DiscardMarks.Num() >= MaxDiscards)
		{
			Director->ShowToast(FString::Printf(TEXT("At most %d discards"), MaxDiscards));
			return;
		}
		DiscardMarks.Add(HandIndex);
		return;
	}
	const FName CardId = Unit->Hand[HandIndex];
	const FSimCardDef* Card = Director->GetContent().FindCard(CardId);
	if (!Card)
	{
		return;
	}
	bAimingFuryThrow = false;
	SelectedBasicAction = NAME_None;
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
	PickedIds.Reset();
	PickedPoint = FSimPos::Unset();
}

void AAdvCombatPlayerController::Submit(const FSimCommand& InCommand)
{
	AAdvCombatDirector* Director = GetDirector();
	FSimCommand Command = InCommand;
	// Overchannel / Righteous Smite: the sim spends it only if the path bonus triggers.
	const bool bEmpowers = Command.Type == ESimCommandType::Attack || Command.Type == ESimCommandType::PlayCard;
	if (bEmpowers)
	{
		Command.Empower = Empower;
	}
	FString Error;
	if (!Director->SubmitPlayerCommand(Command, Error))
	{
		Director->ShowToast(Error);
		return;
	}
	if (bEmpowers)
	{
		Empower = 0;
	}
	if (Command.Type == ESimCommandType::PlayCard)
	{
		SelectedCard = NAME_None;
	}
	if (Command.Type == ESimCommandType::BasicAction)
	{
		SelectedBasicAction = NAME_None;
		DiscardMarks.Reset();
	}
	if (Command.Type == ESimCommandType::FuryAction)
	{
		bAimingFuryThrow = false;
	}
	if (Command.Type == ESimCommandType::Face)
	{
		bAimingFace = false;
	}
}

void AAdvCombatPlayerController::ToggleAimFace()
{
	AAdvCombatDirector* Director = GetDirector();
	const FSimUnit* Unit = Director->GetState().FindUnit(Director->GetControlledUnitId());
	if (!Unit || !Director->IsPlayerTurn())
	{
		return;
	}
	if (bAimingFace)
	{
		bAimingFace = false;
		return;
	}
	if (Unit->Budget.MoveLeft < SimFormulas::FaceMoveCost)
	{
		Director->ShowToast(FString::Printf(TEXT("Turning costs %s of movement, and there isn't enough left"), *SimGeo::Metres(SimFormulas::FaceMoveCost)));
		return;
	}
	ClearSelection();
	bAimingFace = true;
	Director->ShowToast(FString::Printf(TEXT("Click anywhere to face that way (%s of movement)"), *SimGeo::Metres(SimFormulas::FaceMoveCost)));
}

void AAdvCombatPlayerController::ToggleControlMode()
{
	// Three modes in turn: you command every hero, you play one hero with AI companions, the AI plays the whole party.
	AAdvCombatDirector* Director = GetDirector();
	ClearSelection();
	Empower = 0;
	Director->SetControlMode((Director->GetControlMode() + 1) % 3);
	Director->ShowToast(Director->ControlModeText());
}

// ---- Console commands (Sam, 2026-11-29: attrition in play mode, reset from the console) ----

void AAdvCombatPlayerController::AdvReset()
{
	if (AAdvCombatDirector* Director = GetDirector())
	{
		ClearSelection();
		Empower = 0;
		Director->NewParty();
		Director->Restart(true);
		Director->ShowToast(TEXT("Fresh party, day 1"));
	}
}

void AAdvCombatPlayerController::AdvShortRest()
{
	if (AAdvCombatDirector* Director = GetDirector())
	{
		FString Message;
		Director->ShortRest(Message);
		Director->ShowToast(Message, 4.f);
	}
}

void AAdvCombatPlayerController::AdvLongRest()
{
	if (AAdvCombatDirector* Director = GetDirector())
	{
		FString Message;
		Director->LongRest(Message);
		Director->ShowToast(Message, 4.f);
	}
}

void AAdvCombatPlayerController::AdvParty()
{
	if (AAdvCombatDirector* Director = GetDirector())
	{
		const TArray<FString> Lines = Director->PartyReport();
		for (const FString& Line : Lines)
		{
			ClientMessage(Line);
			UE_LOG(LogTemp, Display, TEXT("%s"), *Line);
		}
		Director->ShowToast(FString::Join(Lines, TEXT("   ")), 8.f);
	}
}

void AAdvCombatPlayerController::AdvControl(const FString& Mode)
{
	if (AAdvCombatDirector* Director = GetDirector())
	{
		ClearSelection();
		Empower = 0;
		const int32 Index = Mode.Equals(TEXT("solo"), ESearchCase::IgnoreCase) || Mode.Equals(TEXT("one"), ESearchCase::IgnoreCase) ? 1
			: (Mode.Equals(TEXT("ai"), ESearchCase::IgnoreCase) || Mode.Equals(TEXT("auto"), ESearchCase::IgnoreCase) ? 2 : 0);
		Director->SetControlMode(Index);
		Director->ShowToast(Director->ControlModeText());
	}
}

void AAdvCombatPlayerController::AdvAttrition(int32 bOn)
{
	if (AAdvCombatDirector* Director = GetDirector())
	{
		Director->bAttrition = bOn != 0;
		if (!Director->bAttrition)
		{
			Director->NewParty();
		}
		Director->ShowToast(Director->bAttrition ? TEXT("Attrition on from the next fight: the party keeps its wounds")
			: TEXT("Attrition off: every fight starts fresh"), 4.f);
	}
}

void AAdvCombatPlayerController::AdvTuned(int32 bOn)
{
	if (AAdvCombatDirector* Director = GetDirector())
	{
		Director->bTunedEncounters = bOn != 0;
		Director->ShowToast(Director->bTunedEncounters ? TEXT("Next fight is tuned as the balance sim fights it (party size, sites.json)")
			: TEXT("Next fight is the scenario as written"), 4.f);
	}
}

void AAdvCombatPlayerController::AdvTerrain(const FString& Kind)
{
	AAdvCombatDirector* Director = GetDirector();
	if (!Director)
	{
		return;
	}
	ESimTerrainKind Parsed = ESimTerrainKind::Wilds;
	const bool bOff = Kind.IsEmpty() || Kind.Equals(TEXT("off"), ESearchCase::IgnoreCase);
	if (!bOff && !SimTerrainGen::ParseKind(Kind, Parsed))
	{
		Director->ShowToast(TEXT("AdvTerrain wilds | cave | ruin | off"), 4.f);
		return;
	}
	Director->Terrain = bOff ? FString() : FString(SimTerrainGen::KindName(Parsed));
	ClearSelection();
	Empower = 0;
	Director->Restart(false);
	Director->ShowToast(bOff ? FString(TEXT("Scenario maps")) : FString::Printf(TEXT("Fighting on generated %s"), SimTerrainGen::KindName(Parsed)), 4.f);
}

void AAdvCombatPlayerController::AdvTraces(int32 Mode)
{
	if (AAdvCombatDirector* Director = GetDirector())
	{
		const EAdvTraceMode Parsed = Mode <= 0 ? EAdvTraceMode::Off : (Mode == 1 ? EAdvTraceMode::Fade : EAdvTraceMode::Hold);
		Director->SetTraceMode(Parsed);
		Director->ShowToast(Parsed == EAdvTraceMode::Off ? TEXT("Traces off")
			: (Parsed == EAdvTraceMode::Fade ? TEXT("Traces fade after a moment") : TEXT("Traces stay on screen (AdvTracesClear wipes them)")), 3.f);
	}
}

void AAdvCombatPlayerController::AdvTracesClear()
{
	if (AAdvCombatDirector* Director = GetDirector())
	{
		Director->ClearTraces();
	}
}

const FSimCastPreview& AAdvCombatPlayerController::GetAimPreview(const FSimState& State, const FSimContent& Content, const FSimUnit& Unit,
	const FSimCardDef* Card, const FSimUnit* Target, const FSimPos& Aim)
{
	// The board fingerprint, plus the question, plus the event count (statuses and the like change accuracy).
	uint32 Key = AdvPathMapKey(State, Unit);
	Key = HashCombineFast(Key, GetTypeHash(Card ? Card->Id : NAME_None));
	Key = HashCombineFast(Key, GetTypeHash(Target ? Target->Id : INDEX_NONE));
	Key = HashCombineFast(Key, GetTypeHash(FMath::RoundToInt(Aim.X * 20.0)));
	Key = HashCombineFast(Key, GetTypeHash(FMath::RoundToInt(Aim.Y * 20.0)));
	if (const AAdvCombatDirector* Director = GetDirector())
	{
		Key = HashCombineFast(Key, GetTypeHash(Director->GetLog().Num()));
	}
	if (bHasAimPreview && Key == AimPreviewKey)
	{
		return AimPreview;
	}
	if (Card)
	{
		// A card aimed at a unit is cast at that unit (Seek finds it; a bolt is aimed at where it stands).
		SimDelivery::Preview(State, Content, Unit, *Card, Aim, SimFormulas::UIPreviewCasts, AimPreview, Target ? Target->Id : INDEX_NONE);
	}
	else if (Target)
	{
		SimDelivery::PreviewAttack(State, Content, Unit, *Target, SimFormulas::UIPreviewCasts, AimPreview);
	}
	else
	{
		AimPreview = FSimCastPreview();
	}
	AimPreviewKey = Key;
	bHasAimPreview = true;
	return AimPreview;
}

void AAdvCombatPlayerController::ClearSelection()
{
	SelectedCard = NAME_None;
	PickedIds.Reset();
	PickedPoint = FSimPos::Unset();
	SelectedBasicAction = NAME_None;
	DiscardMarks.Reset();
	bAimingFuryThrow = false;
	bAimingFace = false;
}

bool AAdvCombatPlayerController::IsPickingDiscards() const
{
	return !SelectedBasicAction.IsNone() && AdvMaxDiscards(SelectedBasicAction) != 0;
}

void AAdvCombatPlayerController::UseBasicAction(int32 Index)
{
	AAdvCombatDirector* Director = GetDirector();
	const int32 UnitId = Director->GetControlledUnitId();
	const FSimUnit* Unit = Director->GetState().FindUnit(UnitId);
	if (!Unit || !Director->IsPlayerTurn() || !Unit->BasicActions.IsValidIndex(Index))
	{
		return;
	}
	const FName ActionId = Unit->BasicActions[Index];
	const FSimCardDef* Action = Director->GetContent().FindCard(ActionId);
	if (!Action)
	{
		return;
	}

	// Second press: Tempt Fate goes with what's marked; anything else is put away.
	if (SelectedBasicAction == ActionId)
	{
		if (Action->Target == ESimCardTarget::Self && IsPickingDiscards())
		{
			if (DiscardMarks.Num() == 0)
			{
				Director->ShowToast(FString::Printf(TEXT("%s: click the cards to discard first"), *Action->Name));
				return;
			}
			FSimCommand Command = FSimCommand::MakeBasicAction(UnitId, ActionId, UnitId);
			for (const int32 HandIndex : DiscardMarks)
			{
				if (Unit->Hand.IsValidIndex(HandIndex))
				{
					Command.Discards.Add(Unit->Hand[HandIndex]);
				}
			}
			Submit(Command);
			return;
		}
		ClearSelection();
		return;
	}

	FString Error;
	if (!SimCards::CanUseBasicAction(Director->GetState(), Director->GetContent(), *Unit, *Action, Error))
	{
		Director->ShowToast(FString::Printf(TEXT("%s: %s"), *Action->Name, *Error));
		return;
	}
	ClearSelection();
	if (Action->Target == ESimCardTarget::Self && AdvMaxDiscards(ActionId) == 0)
	{
		Submit(FSimCommand::MakeBasicAction(UnitId, ActionId, UnitId));
		return;
	}
	SelectedBasicAction = ActionId;
	if (AdvMaxDiscards(ActionId) != 0)
	{
		Director->ShowToast(Action->Target == ESimCardTarget::Self
			? FString::Printf(TEXT("%s: click cards to discard, then press it again"), *Action->Name)
			: FString::Printf(TEXT("%s: click cards to discard into it (optional), then click a target"), *Action->Name));
	}
}

void AAdvCombatPlayerController::AdjustEmpower(int32 Delta)
{
	AAdvCombatDirector* Director = GetDirector();
	const FSimUnit* Unit = Director->GetState().FindUnit(Director->GetControlledUnitId());
	if (!Unit || !Director->IsPlayerTurn())
	{
		return;
	}
	const int32 Max = AdvEmpowerMax(*Unit);
	if (Max <= 0)
	{
		Director->ShowToast(Unit->Path == ESimPath::Overchannel || Unit->Path == ESimPath::RighteousSmite
			? TEXT("Nothing to empower with right now") : TEXT("Only the Evoker and the Zealot empower"));
		Empower = 0;
		return;
	}
	Empower = FMath::Clamp(Empower + Delta, 0, Max);
}

void AAdvCombatPlayerController::UseFuryAction(int32 UnitId)
{
	AAdvCombatDirector* Director = GetDirector();
	const FSimUnit* Unit = Director->GetState().FindUnit(UnitId);
	if (!Unit || !Director->IsPlayerTurn())
	{
		return;
	}
	if (AdvFuryAimCard(Unit->Path).IsNone())
	{
		Submit(FSimCommand::MakeFuryAction(UnitId));
		return;
	}
	if (bAimingFuryThrow)
	{
		bAimingFuryThrow = false;
		return;
	}
	FString Error;
	if (!SimCombat::CanUseFuryAction(*Unit, Error))
	{
		Director->ShowToast(FString::Printf(TEXT("%s: %s"),
			Unit->Path == ESimPath::BattleCommand ? TEXT("Stand Fast") : TEXT("Taunting Throw"), *Error));
		return;
	}
	ClearSelection();
	bAimingFuryThrow = true;
}

// ---- World map (world map step 3) ----

void AAdvCombatPlayerController::OpenWorldMap()
{
	UGameViewportClient* Viewport = GetWorld() ? GetWorld()->GetGameViewport() : nullptr;
	AAdvCombatDirector* Director = GetDirector();
	if (WorldMap.IsValid() || !Viewport || !Director)
	{
		return;
	}
	Director->GetWorldCampaign(true);
	ClearSelection();

	SAssignNew(WorldMap, SAdvWorldMap)
		.Director(Director)
		.OnClose(FSimpleDelegate::CreateUObject(this, &AAdvCombatPlayerController::CloseWorldMap));
	WorldMapHost = WorldMap;
	Viewport->AddViewportWidgetContent(WorldMapHost.ToSharedRef(), 90);

	ApplyWorldInputMode(WorldMap->IsZoneMode());
}

void AAdvCombatPlayerController::ApplyWorldInputMode(bool bZone)
{
	bZoneInput = bZone;
	if (bZone)
	{
		// The zone takes clicks and keys; the panel's buttons still work.
		FInputModeGameAndUI InputMode;
		InputMode.SetHideCursorDuringCapture(false);
		InputMode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
		SetInputMode(InputMode);
		if (FSlateApplication::IsInitialized())
		{
			FSlateApplication::Get().SetAllUserFocusToGameViewport();
		}
		AAdvCombatDirector* Director = GetDirector();
		AAdvZoneView* View = Director ? Director->ShowCurrentZone() : nullptr;
		AAdvCameraPawn* CameraPawn = GetCameraPawn();
		if (View && CameraPawn)
		{
			CameraPawn->FocusOn(View->GetPartyLocation(), true);
		}
	}
	else if (WorldMap.IsValid())
	{
		FInputModeUIOnly InputMode;
		InputMode.SetWidgetToFocus(WorldMap);
		InputMode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
		SetInputMode(InputMode);
	}
	bShowMouseCursor = true;
}

void AAdvCombatPlayerController::HandleZoneInput(float DeltaTime)
{
	AAdvCombatDirector* Director = GetDirector();
	AAdvZoneView* View = Director ? Director->ShowCurrentZone() : nullptr;
	FSimWorldCampaign* Campaign = Director ? Director->GetWorldCampaign(false) : nullptr;
	const FSimZoneLayout* Layout = Campaign ? Campaign->CurrentLayout() : nullptr;
	if (!View || !Campaign || !Layout)
	{
		return;
	}
	if (WasInputKeyJustPressed(EKeys::O) || WasInputKeyJustPressed(EKeys::Escape))
	{
		CloseWorldMap();
		return;
	}
	if (WasInputKeyJustPressed(EKeys::V))
	{
		View->ToggleRoofs();
	}
	if (WasInputKeyJustPressed(EKeys::SpaceBar) || WasInputKeyJustPressed(EKeys::RightMouseButton))
	{
		View->StopWalking();
	}
	UpdateCamera(DeltaTime);
	AAdvCameraPawn* CameraPawn = GetCameraPawn();
	bool bInstant = false;
	if (View->ConsumeFocus(bInstant) && CameraPawn)
	{
		// A new zone, or up or down a level.
		CameraPawn->FocusOn(View->GetPartyLocation(), bInstant);
	}
	else if (CameraPawn && View->IsWalking())
	{
		CameraPawn->FocusOn(View->GetPartyLocation());
	}

	// The point under the mouse on the party's level (metres, gridless), its cell, and who or what is there.
	FVector Origin;
	FVector Direction;
	FIntVector Cell;
	FSimPos MousePoint = FSimPos::Unset();
	bool bHasCell = false;
	if (DeprojectMousePositionToWorld(Origin, Direction) && Direction.Z < -0.01f)
	{
		const FVector Point = Origin + Direction * ((View->GetViewZ() - Origin.Z) / Direction.Z);
		bHasCell = View->WorldToCell(Point, View->GetViewLevel(), Cell) && View->WorldToPoint(Point, MousePoint);
	}
	int32 NpcAtCell = INDEX_NONE;
	FSimPos NpcPoint = FSimPos::Unset();
	// A link the party can take: clicking it goes through to its other end.
	FIntVector LinkTo = FIntVector::NoneValue;
	FString Label;
	FString Note;
	if (bHasCell)
	{
		// Someone under the mouse: the nearest person standing within a body's reach of the point (not whoever's cell it is).
		double NearestNpc = SimZoneLayout::WalkerRadius + 0.35;
		for (const FSimZoneNpcPlacement& Placement : Layout->Npcs)
		{
			const FSimPos At = Campaign->NpcPos(Placement.Key);
			if (Placement.Cell.Z == Cell.Z && MousePoint.IsSet() && At.IsSet() && Campaign->Npcs.IsValidIndex(Placement.Key)
				&& SimGeo::Distance(At, MousePoint) < NearestNpc)
			{
				NearestNpc = SimGeo::Distance(At, MousePoint);
				NpcAtCell = Placement.Key;
				NpcPoint = At;
				const FSimNpc& Npc = Campaign->Npcs[NpcAtCell];
				Label = FString::Printf(TEXT("%s, %s (talk)"), *Npc.Name, *Npc.Role);
			}
		}
		const int32 EntryIndex = Layout->EntryAt(Cell);
		const int32 LinkIndex = Layout->LinkAtCell(Cell);
		const FSimArea* Area = Campaign->CurrentArea();
		const int32 Place = Layout->LocationAt(Cell);
		if (Label.IsEmpty() && EntryIndex != INDEX_NONE && (!Layout->Entries[EntryIndex].bHidden || Campaign->Knowledge.IsKnown(Layout->Entries[EntryIndex].To)))
		{
			Label = Campaign->DescribeWay(Layout->Entries[EntryIndex]);
		}
		// (A threshold is only a doorstep onto the street: walked over, never taken.)
		else if (Label.IsEmpty() && Layout->Links.IsValidIndex(LinkIndex) && Layout->Links[LinkIndex].IsUsable() && Layout->Links[LinkIndex].Kind != ESimZoneLinkKind::Threshold)
		{
			const FSimZoneLink& Link = Layout->Links[LinkIndex];
			const FIntVector Other = Link.OtherEnd(Cell);
			if (Link.Kind == ESimZoneLinkKind::SecretDoor)
			{
				Label = TEXT("secret door");
			}
			else if (Other != FIntVector::NoneValue)
			{
				LinkTo = Other;
				Label = FString::Printf(TEXT("%s %s (click to take it)"), SimZoneEnums::ToString(Link.Kind), Other.Z > Cell.Z ? TEXT("up") : TEXT("down"));
			}
		}
		// Only a note by the point, not a cell to outline (a click there walks to that very point, gridless): the place the
		// ground belongs to, or on open ground in a town or city, which quarter it is.
		else if (Label.IsEmpty() && Area && Area->Locations.IsValidIndex(Place))
		{
			Note = Area->Locations[Place].Name;
		}
		const int32 Quarter = MousePoint.IsSet() && Cell.Z == 0 ? Layout->QuarterOf(MousePoint) : INDEX_NONE;
		if (Label.IsEmpty() && Note.IsEmpty() && Layout->Quarters.IsValidIndex(Quarter))
		{
			Note = Layout->Quarters[Quarter].Name;
		}
	}
	View->SetHover(bHasCell, Cell, Label, MousePoint, Note, NpcPoint);

	if (bHasCell && WasInputKeyJustPressed(EKeys::LeftMouseButton))
	{
		// A link: through to its other end. Someone: up to them. Anywhere else: that very point (or the nearest spot to stand).
		FString Message;
		const bool bWalking = LinkTo != FIntVector::NoneValue ? Director->WorldWalkTo(LinkTo, INDEX_NONE, Message)
			: Director->WorldWalkTo(MousePoint, Cell.Z, NpcAtCell, Message);
		if (!bWalking && !Message.IsEmpty())
		{
			Director->ShowToast(Message, 2.f);
		}
	}
}

void AAdvCombatPlayerController::CloseWorldMap()
{
	if (!WorldMap.IsValid())
	{
		return;
	}
	if (UGameViewportClient* Viewport = GetWorld() ? GetWorld()->GetGameViewport() : nullptr)
	{
		Viewport->RemoveViewportWidgetContent(WorldMapHost.ToSharedRef());
	}
	WorldMap.Reset();
	WorldMapHost.Reset();
	bZoneInput = false;
	bCameraPlaced = false; // back over the board
	if (AAdvCombatDirector* Director = GetDirector())
	{
		if (AAdvZoneView* View = Director->GetZoneView(false))
		{
			View->StopWalking();
		}
	}
	ApplyGameInputMode();
	if (FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().SetAllUserFocusToGameViewport();
	}
}

void AAdvCombatPlayerController::AdvWorld()
{
	OpenWorldMap();
}

void AAdvCombatPlayerController::AdvWorldNew(int32 NewSeed)
{
	if (AAdvCombatDirector* Director = GetDirector())
	{
		const bool bWasOpen = IsWorldMapOpen();
		CloseWorldMap();
		Director->StartWorldCampaign(NewSeed);
		if (bWasOpen)
		{
			OpenWorldMap();
		}
	}
}

void AAdvCombatPlayerController::AdvSaga(int32 NewSeed)
{
	if (AAdvCombatDirector* Director = GetDirector())
	{
		const bool bWasOpen = IsWorldMapOpen();
		CloseWorldMap();
		if (Director->StartStoryCampaign(true, NewSeed))
		{
			AdvSagaInfo();
		}
		if (bWasOpen)
		{
			OpenWorldMap();
		}
	}
}

void AAdvCombatPlayerController::AdvSagaInfo()
{
	if (const AAdvCombatDirector* Director = GetDirector())
	{
		for (const FString& Line : Director->SagaSummary())
		{
			ClientMessage(Line);
			UE_LOG(LogTemp, Display, TEXT("%s"), *Line);
		}
	}
}

void AAdvCombatPlayerController::AdvPartyLevel(int32 Level)
{
	if (AAdvCombatDirector* Director = GetDirector())
	{
		FString Message;
		Director->SetWorldPartyLevel(Level, Message);
		ClientMessage(Message);
		UE_LOG(LogTemp, Display, TEXT("%s"), *Message);
	}
}

void AAdvCombatPlayerController::AdvDanger()
{
	if (const AAdvCombatDirector* Director = GetDirector())
	{
		for (const FString& Line : Director->DangerSummary())
		{
			ClientMessage(Line);
			UE_LOG(LogTemp, Display, TEXT("%s"), *Line);
		}
	}
}

void AAdvCombatPlayerController::AdvMissingFolk(int32 NewSeed)
{
	if (AAdvCombatDirector* Director = GetDirector())
	{
		const bool bWasOpen = IsWorldMapOpen();
		CloseWorldMap();
		Director->StartStoryCampaign(false, NewSeed);
		if (bWasOpen)
		{
			OpenWorldMap();
		}
	}
}

void AAdvCombatPlayerController::AdvWorldReveal()
{
	AAdvCombatDirector* Director = GetDirector();
	if (FSimWorldCampaign* Campaign = Director ? Director->GetWorldCampaign(true) : nullptr)
	{
		Campaign->RevealAll();
	}
}

void AAdvCombatPlayerController::AdvWorldSkip()
{
	AAdvCombatDirector* Director = GetDirector();
	if (FSimWorldCampaign* Campaign = Director ? Director->GetWorldCampaign(false) : nullptr)
	{
		Campaign->SkipPendingFight();
	}
}

void AAdvCombatPlayerController::AdvWorldSpeed(float HoursPerSecond)
{
	SAdvWorldMap::HoursPerSecond = FMath::Clamp(HoursPerSecond, 0.1f, 50.f);
}

void AAdvCombatPlayerController::AdvWorldLog()
{
	AAdvCombatDirector* Director = GetDirector();
	const FSimWorldCampaign* Campaign = Director ? Director->GetWorldCampaign(false) : nullptr;
	if (!Campaign)
	{
		ClientMessage(TEXT("No world yet: AdvWorld or O starts one"));
		return;
	}
	for (const FSimWorldLogEntry& Entry : Campaign->Log)
	{
		const FString Line = FString::Printf(TEXT("Day %d %05.2f  %s%s"), Entry.Day, Entry.Hour, Entry.bHidden ? TEXT("(hidden) ") : TEXT(""), *Entry.Text);
		ClientMessage(Line);
		UE_LOG(LogTemp, Display, TEXT("%s"), *Line);
	}
}

namespace
{
	/** "auto" names the autosave slot; empty, the player's own. */
	FString AdvSaveSlotFor(const FString& Slot)
	{
		const FString Trimmed = Slot.TrimStartAndEnd();
		if (Trimmed.IsEmpty())
		{
			return UAdvCampaignSaveGame::ManualSlot;
		}
		return Trimmed.Equals(TEXT("auto"), ESearchCase::IgnoreCase) ? FString(UAdvCampaignSaveGame::AutoSlot) : Trimmed;
	}
}

void AAdvCombatPlayerController::AdvSave(const FString& Slot)
{
	AAdvCombatDirector* Director = GetDirector();
	FString Message = TEXT("No director");
	if (Director)
	{
		Director->SaveWorldCampaign(AdvSaveSlotFor(Slot), Message);
		Director->ShowToast(Message, 3.f);
	}
	ClientMessage(Message);
}

void AAdvCombatPlayerController::AdvLoad(const FString& Slot)
{
	AAdvCombatDirector* Director = GetDirector();
	FString Message = TEXT("No director");
	if (Director)
	{
		const bool bWasOpen = IsWorldMapOpen();
		CloseWorldMap();
		const bool bLoaded = Director->LoadWorldCampaign(AdvSaveSlotFor(Slot), Message);
		if (bLoaded || bWasOpen)
		{
			OpenWorldMap();
		}
		if (!bLoaded)
		{
			Director->ShowToast(Message, 5.f);
		}
	}
	ClientMessage(Message);
}

void AAdvCombatPlayerController::AdvEpilogue(const FString& Choice)
{
	AAdvCombatDirector* Director = GetDirector();
	FString Message = TEXT("No director");
	if (Director)
	{
		const bool bContinue = Choice.Equals(TEXT("continue"), ESearchCase::IgnoreCase);
		if (!bContinue && !Choice.Equals(TEXT("end"), ESearchCase::IgnoreCase))
		{
			Message = TEXT("AdvEpilogue end | continue");
		}
		else
		{
			Director->ChooseAfterEpilogue(bContinue, Message);
		}
		Director->ShowToast(Message, 4.f);
	}
	ClientMessage(Message);
}

void AAdvCombatPlayerController::AdvProfile()
{
	const UAdvProfileSaveGame* ProfileSave = UAdvProfileSaveGame::LoadOrCreate();
	const FSimProfile Profile = ProfileSave ? ProfileSave->GetProfile() : FSimProfile();
	TArray<FString> Lines;
	Lines.Add(FString::Printf(TEXT("Profile: %d campaigns, %d kept parties, %d legacy items, %d unlocks"), Profile.History.Num(), Profile.Parties.Num(), Profile.Legacy.Num(), Profile.Unlocks.Num()));
	for (const FSimCampaignRecord& Record : Profile.History)
	{
		int32 Fallen = 0;
		for (const FSimHeroRecord& Hero : Record.Heroes)
		{
			Fallen += Hero.bDied ? 1 : 0;
		}
		Lines.Add(FString::Printf(TEXT("  %s  %s, %d days, %d zones, %d heroes (%d fell)"), *Record.Id, SimSave::ToString(Record.Outcome), Record.Days,
			Record.ZonesVisited, Record.Heroes.Num(), Fallen));
	}
	for (const FSimLegacyItem& Item : Profile.Legacy)
	{
		Lines.Add(FString::Printf(TEXT("  Legacy: %s (%s), carried by %s, generation %d"), Item.Name.IsEmpty() ? *Item.ItemId.ToString() : *Item.Name,
			*Item.ItemId.ToString(), *Item.Bearer, Item.Generation));
	}
	for (const FSimSavedParty& Kept : Profile.Parties)
	{
		Lines.Add(FString::Printf(TEXT("  Party %s: %s, level %d, %d of %d standing, %d campaign%s (last %s)%s"), *Kept.Id, *Kept.Name, Kept.Level,
			Kept.Party.CountLiving(), Kept.Party.Heroes.Num(), Kept.Campaigns.Num(), Kept.Campaigns.Num() == 1 ? TEXT("") : TEXT("s"),
			SimSave::ToString(Kept.LastOutcome), Kept.CanReuse() ? TEXT("") : TEXT(", none left to field")));
	}
	for (const FString& Line : Lines)
	{
		ClientMessage(Line);
		UE_LOG(LogTemp, Display, TEXT("%s"), *Line);
	}
}

void AAdvCombatPlayerController::AdvHeroTrait(const FString& Hero, const FString& Axis, int32 Value)
{
	AAdvCombatDirector* Director = GetDirector();
	FString Message = TEXT("No director");
	if (Director)
	{
		Director->SetHeroTrait(Hero, FName(*Axis), Value, Message);
	}
	ClientMessage(Message);
}

void AAdvCombatPlayerController::AdvEndCampaign()
{
	AAdvCombatDirector* Director = GetDirector();
	FString Message = TEXT("No director");
	if (Director)
	{
		Director->EndWorldCampaign(Message);
	}
	ClientMessage(Message);
}

void AAdvCombatPlayerController::AdvHeroBackground(const FString& Hero, const FString& Background)
{
	AAdvCombatDirector* Director = GetDirector();
	FString Message = TEXT("No director");
	if (Director)
	{
		Director->SetHeroBackground(Hero, Background.IsEmpty() ? NAME_None : FName(*Background), Message);
	}
	ClientMessage(Message);
}
