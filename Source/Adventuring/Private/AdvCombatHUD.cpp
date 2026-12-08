// Adventuring - greybox combat presentation.

#include "AdvCombatHUD.h"

#include "AdvCombatDirector.h"
#include "AdvCombatPlayerController.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "SimCardDefs.h"
#include "SimCardGen.h"
#include "SimCards.h"
#include "SimCombat.h"
#include "SimDelivery.h"
#include "SimFormulas.h"
#include "SimGeo.h"
#include "SimState.h"
#include "SimTypes.h"

namespace
{
	const FLinearColor AdvHudPanel(0.02f, 0.02f, 0.03f, 0.78f);
	const FLinearColor AdvHudBorder(0.35f, 0.35f, 0.4f, 1.f);
	const FLinearColor AdvHudParty(0.55f, 0.75f, 1.f);
	const FLinearColor AdvHudEnemy(1.f, 0.6f, 0.5f);
	const FLinearColor AdvHudDim(0.55f, 0.55f, 0.55f);
	const FLinearColor AdvHudGold(1.f, 0.85f, 0.2f);

	FString AdvReactionLabel(ESimReaction Reaction)
	{
		switch (Reaction)
		{
		case ESimReaction::OpportunityAttack:  return TEXT("Opportunity attack");
		case ESimReaction::Dodge:              return TEXT("Dodge (cut the damage by proficiency + Agility + 1)");
		case ESimReaction::Parry:              return TEXT("Parry (reduce the damage)");
		case ESimReaction::ProtectiveInstinct: return TEXT("Protective Instinct (contest it, take the blow, counter)");
		case ESimReaction::Intercept:          return TEXT("Intercept (card: take the hit instead)");
		case ESimReaction::BodyBlock:          return TEXT("Body Block (card: step into the line and take it)");
		case ESimReaction::Overwatch:          return TEXT("Overwatch (card: shoot it)");
		case ESimReaction::Shield:             return TEXT("Shield (Mana: a ward that cuts every hit until your next turn)");
		case ESimReaction::ShieldOfFaith:      return TEXT("Shield of Faith (reduce the damage)");
		case ESimReaction::WardingPrayer:     return TEXT("Warding Prayer (heal them now)");
		case ESimReaction::Forewarn:            return TEXT("Forewarn (spend an omen to push this blow off)");
		default:                               return SimEnums::ToString(Reaction);
		}
	}

	FString AdvUnitName(const FSimState& State, int32 UnitId)
	{
		const FSimUnit* Unit = State.FindUnit(UnitId);
		return Unit ? Unit->Name : FString(TEXT("?"));
	}
}

// ---------------------------------------------------------------------------------------------
// Drawing helpers

void AAdvCombatHUD::Box(float X, float Y, float W, float H, const FLinearColor& Fill, const FLinearColor& Border)
{
	DrawRect(Fill, X, Y, W, H);
	if (Border.A > 0.f)
	{
		const float T = FMath::Max(1.f, UIScale);
		DrawRect(Border, X, Y, W, T);
		DrawRect(Border, X, Y + H - T, W, T);
		DrawRect(Border, X, Y, T, H);
		DrawRect(Border, X + W - T, Y, T, H);
	}
}

void AAdvCombatHUD::Text(const FString& InText, float X, float Y, const FLinearColor& Color, UFont* Font, float Scale)
{
	DrawText(InText, Color, X, Y, Font ? Font : GEngine->GetMediumFont(), Scale * UIScale);
}

FVector2D AAdvCombatHUD::Measure(const FString& InText, UFont* Font, float Scale)
{
	float W = 0.f;
	float H = 0.f;
	GetTextSize(InText, W, H, Font ? Font : GEngine->GetMediumFont(), Scale * UIScale);
	return FVector2D(W, H);
}

void AAdvCombatHUD::Wrap(const FString& InText, float MaxWidth, UFont* Font, float Scale, TArray<FString>& OutLines)
{
	OutLines.Reset();
	TArray<FString> Paragraphs;
	InText.ParseIntoArray(Paragraphs, TEXT("\n"), false);
	for (const FString& Paragraph : Paragraphs)
	{
		TArray<FString> Words;
		Paragraph.ParseIntoArrayWS(Words);
		FString Line;
		for (const FString& Word : Words)
		{
			const FString Candidate = Line.IsEmpty() ? Word : Line + TEXT(" ") + Word;
			if (!Line.IsEmpty() && Measure(Candidate, Font, Scale).X > MaxWidth)
			{
				OutLines.Add(Line);
				Line = Word;
			}
			else
			{
				Line = Candidate;
			}
		}
		OutLines.Add(Line);
	}
}

void AAdvCombatHUD::AddButton(float X, float Y, float W, float H, EAdvHudAction Action, int32 Index)
{
	FAdvHudButton Added;
	Added.Min = FVector2D(X, Y);
	Added.Max = FVector2D(X + W, Y + H);
	Added.Action = Action;
	Added.Index = Index;
	Buttons.Add(Added);
}

void AAdvCombatHUD::Button(const FString& Label, float X, float Y, float W, float H, EAdvHudAction Action, int32 Index, bool bEnabled, bool bHighlighted)
{
	Box(X, Y, W, H, bEnabled ? FLinearColor(0.08f, 0.12f, 0.2f, 0.92f) : FLinearColor(0.06f, 0.06f, 0.06f, 0.8f),
		bHighlighted ? AdvHudGold : AdvHudBorder);
	const FVector2D Size = Measure(Label);
	Text(Label, X + (W - Size.X) * 0.5f, Y + (H - Size.Y) * 0.5f, bEnabled ? FLinearColor::White : AdvHudDim);
	if (bEnabled)
	{
		AddButton(X, Y, W, H, Action, Index);
	}
}

bool AAdvCombatHUD::HitTest(const FVector2D& ScreenPosition, FAdvHudButton& OutButton) const
{
	// Last drawn wins: buttons drawn on top come later.
	for (int32 Index = Buttons.Num() - 1; Index >= 0; --Index)
	{
		const FAdvHudButton& Candidate = Buttons[Index];
		if (ScreenPosition.X >= Candidate.Min.X && ScreenPosition.X <= Candidate.Max.X && ScreenPosition.Y >= Candidate.Min.Y && ScreenPosition.Y <= Candidate.Max.Y)
		{
			OutButton = Candidate;
			return true;
		}
	}
	return false;
}

void AAdvCombatHUD::DrawCenteredBanner(const FString& InText, const FLinearColor& Color, float Y)
{
	UFont* Font = GEngine->GetLargeFont();
	const FVector2D Size = Measure(InText, Font, 1.f);
	const float X = (Canvas->ClipX - Size.X) * 0.5f;
	Box(X - 16.f * UIScale, Y - 8.f * UIScale, Size.X + 32.f * UIScale, Size.Y + 16.f * UIScale, AdvHudPanel, AdvHudBorder);
	Text(InText, X, Y, Color, Font, 1.f);
}

// ---------------------------------------------------------------------------------------------

void AAdvCombatHUD::DrawHUD()
{
	Super::DrawHUD();
	Buttons.Reset();
	if (!Canvas)
	{
		return;
	}
	UIScale = FMath::Max(0.75f, Canvas->ClipY / 1080.f);

	AAdvCombatDirector* Director = AAdvCombatDirector::Find(GetWorld());
	const AAdvCombatPlayerController* Controller = Cast<AAdvCombatPlayerController>(GetOwningPlayerController());
	if (!Director || !Controller)
	{
		return;
	}
	if (Controller->IsWorldMapOpen())
	{
		// The world screen has its own panel; over a walkable zone only the step messages show here.
		if (Director->GetToastTimeLeft() > 0.f && !Director->GetToast().IsEmpty())
		{
			DrawCenteredBanner(Director->GetToast(), AdvHudGold, Canvas->ClipY * 0.12f);
		}
		return;
	}
	if (!Director->IsReady())
	{
		DrawCenteredBanner(TEXT("Combat failed to start: see the output log (LogAdvCombat)"), AdvHudEnemy, 80.f * UIScale);
		return;
	}

	const FSimState& State = Director->GetState();
	DrawFloatingTexts(*Director);

	float Y = 16.f * UIScale;
	DrawTurnOrder(*Director, Y);

	const int32 Controlled = Director->GetControlledUnitId();
	TArray<int32> Active;
	SimCombat::GetActiveUnits(State, Active);
	const int32 PanelUnit = Controlled != INDEX_NONE ? Controlled : (Active.Num() > 0 ? Active[0] : INDEX_NONE);
	if (PanelUnit != INDEX_NONE)
	{
		DrawUnitPanel(*Director, PanelUnit, 16.f * UIScale, Y + 12.f * UIScale);
	}

	if (Controlled != INDEX_NONE && !Director->HasPendingDecision())
	{
		DrawHand(*Director, *Controller, Controlled);
		DrawActionButtons(*Director, Controlled);
	}
	else if (!State.bCombatOver && Active.Num() > 0 && !Director->HasPendingDecision())
	{
		DrawCenteredBanner(FString::Printf(TEXT("%s's turn"), *AdvUnitName(State, Active[0])),
			Director->IsAutoParty() ? AdvHudParty : AdvHudEnemy, 16.f * UIScale);
		DrawActionButtons(*Director, INDEX_NONE);
	}

	DrawLog(*Director);
	DrawHoverInfo(*Controller);
	DrawHelp(*Controller);

	if (Director->HasPendingDecision())
	{
		DrawDecision(*Director);
	}

	if (Director->GetToastTimeLeft() > 0.f && !Director->GetToast().IsEmpty())
	{
		DrawCenteredBanner(Director->GetToast(), AdvHudGold, Canvas->ClipY * 0.22f);
	}
	if (State.bCombatOver)
	{
		const float W = 220.f * UIScale;
		const bool bCarry = Director->HasParty() && !Director->GetParty().IsWiped();
		Button(Director->IsWorldFight() ? TEXT("Back to the map (O)") : (bCarry ? TEXT("Next fight (R)") : TEXT("New fight (R)")), (Canvas->ClipX - W) * 0.5f, Canvas->ClipY * 0.22f + 70.f * UIScale, W, 40.f * UIScale,
			EAdvHudAction::Restart, INDEX_NONE, true);
		// The post-fight recovery phase: what the prayers healed, who got up, who died, and the party as it stands.
		const TArray<FString>& Recovery = Director->GetRecoveryLines();
		if (Recovery.Num() > 0)
		{
			UFont* Font = GEngine->GetSmallFont();
			const float Line = 18.f * UIScale;
			const float PanelW = 560.f * UIScale;
			const float PanelX = (Canvas->ClipX - PanelW) * 0.5f;
			const float PanelY = Canvas->ClipY * 0.22f + 120.f * UIScale;
			Box(PanelX, PanelY, PanelW, Recovery.Num() * Line + 12.f * UIScale, AdvHudPanel, AdvHudBorder);
			float RowY = PanelY + 6.f * UIScale;
			for (int32 Index = 0; Index < Recovery.Num(); ++Index)
			{
				Text(Recovery[Index], PanelX + 10.f * UIScale, RowY, Index == 0 ? AdvHudGold : FLinearColor(0.85f, 0.85f, 0.85f), Font, 1.2f);
				RowY += Line;
			}
		}
	}
}

void AAdvCombatHUD::DrawTurnOrder(const AAdvCombatDirector& Director, float& Y)
{
	const FSimState& State = Director.GetState();
	const float X = 16.f * UIScale;
	const float W = 300.f * UIScale;
	const float Line = 22.f * UIScale;
	const int32 Rows = State.InitiativeOrder.Num();
	const AAdvCombatPlayerController* Controller = Cast<AAdvCombatPlayerController>(GetOwningPlayerController());
	const bool bShowIntents = Controller && Controller->AreIntentsVisible();
	const float PanelW = bShowIntents ? W + 260.f * UIScale : W;
	Box(X, Y, PanelW, Line * (Rows + 1) + 12.f * UIScale, AdvHudPanel, AdvHudBorder);

	const FString DayText = Director.HasParty() ? FString::Printf(TEXT("    Day %d"), Director.GetParty().Day) : FString();
	Text(FString::Printf(TEXT("Round %d    %s%s"), State.Round, *Director.GetScenarioId().ToString(), *DayText), X + 8.f * UIScale, Y + 4.f * UIScale, AdvHudGold);
	float RowY = Y + 6.f * UIScale + Line;
	for (int32 Index = 0; Index < Rows; ++Index)
	{
		const FSimUnit* Unit = State.FindUnit(State.InitiativeOrder[Index]);
		if (!Unit)
		{
			continue;
		}
		const bool bInGroup = Index >= State.GroupStart && Index < State.GroupEnd;
		const bool bDone = bInGroup && Unit->Budget.bTurnEnded;
		FLinearColor Color = Unit->Team == ESimTeam::Party ? AdvHudParty : AdvHudEnemy;
		if (!Unit->IsAlive() || bDone)
		{
			Color = AdvHudDim;
		}
		if (bInGroup && !bDone && Unit->IsAlive())
		{
			Text(TEXT(">"), X + 6.f * UIScale, RowY, AdvHudGold);
		}
		Text(Unit->Name, X + 20.f * UIScale, RowY, Color, GEngine->GetSmallFont(), 1.2f);

		// HP bar.
		const float BarX = X + 190.f * UIScale;
		const float BarW = 100.f * UIScale;
		const float BarH = 10.f * UIScale;
		const float Fraction = Unit->Stats.MaxHP > 0 ? FMath::Clamp(static_cast<float>(Unit->HP) / Unit->Stats.MaxHP, 0.f, 1.f) : 0.f;
		DrawRect(FLinearColor(0.15f, 0.f, 0.f, 0.9f), BarX, RowY + 5.f * UIScale, BarW, BarH);
		DrawRect(Unit->IsBloodied() ? FLinearColor(0.9f, 0.5f, 0.1f) : FLinearColor(0.2f, 0.8f, 0.25f), BarX, RowY + 5.f * UIScale, BarW * Fraction, BarH);

		// Committed intent (debug view): "-> Brutal Swing: Guardian". Dim once it has played out.
		const FSimIntent* Intent = bShowIntents && Unit->IsAlive() ? State.FindIntent(Unit->Id) : nullptr;
		if (Intent)
		{
			const FSimCardDef* Card = Intent->IsBasicAttack() ? nullptr : Director.GetContent().FindCard(Intent->CardId);
			const FString What = Card ? Card->Name : (Intent->IsBasicAttack() ? FString(TEXT("Attack")) : Intent->CardId.ToString());
			const FSimUnit* IntentTarget = State.FindUnit(Intent->TargetId);
			const FString Label = IntentTarget
				? FString::Printf(TEXT("-> %s: %s"), *What, *IntentTarget->Name)
				: FString::Printf(TEXT("-> %s"), *What);
			Text(Label, BarX + BarW + 10.f * UIScale, RowY, Intent->IsPending() ? AdvHudGold : AdvHudDim, GEngine->GetSmallFont(), 1.1f);
		}
		RowY += Line;
	}
	Y = RowY + 6.f * UIScale;
}

void AAdvCombatHUD::DrawUnitPanel(const AAdvCombatDirector& Director, int32 UnitId, float X, float Y)
{
	const FSimUnit* Unit = Director.GetState().FindUnit(UnitId);
	if (!Unit)
	{
		return;
	}
	TArray<FString> Lines;
	Lines.Add(FString::Printf(TEXT("%s  (level %d)"), *Unit->Name, Unit->Level));
	Lines.Add(FString::Printf(TEXT("HP %d / %d    Guard %d    Armor %d    Evasion %d (slips %s)"), Unit->HP, Unit->Stats.MaxHP, Unit->Guard,
		Unit->Stats.Armor, Unit->GetEvasion(), *SimGeo::Metres(SimDelivery::JinkMetres(*Unit))));
	if (!Unit->Resource.IsNone())
	{
		Lines.Add(FString::Printf(TEXT("%s %d / %d    Move %.1f / %.1f m"), *Unit->Resource.ToString(), Unit->ResourceCurrent, Unit->ResourceMax, Unit->Budget.MoveLeft, Unit->Stats.Speed));
	}
	else
	{
		Lines.Add(FString::Printf(TEXT("Move %.1f / %.1f m"), Unit->Budget.MoveLeft, Unit->Stats.Speed));
	}
	auto Slot = [](const TCHAR* Name, bool bUsed) { return FString::Printf(TEXT("%s %s"), Name, bUsed ? TEXT("used") : TEXT("ready")); };
	Lines.Add(Slot(TEXT("Quick"), Unit->Budget.bQuickUsed) + TEXT("   ") + Slot(TEXT("Primary"), Unit->Budget.bPrimaryUsed) + TEXT("   ")
		+ Slot(TEXT("Bonus"), Unit->Budget.bBonusUsed) + TEXT("   ") + Slot(TEXT("Reaction"), Unit->Budget.bReactionUsed));
	Lines.Add(FString::Printf(TEXT("Deck %d   Discard %d"), Unit->DrawPile.Num(), Unit->DiscardPile.Num()));
	for (const FSimStatusInstance& Status : Unit->Statuses)
	{
		Lines.Add(FString::Printf(TEXT("  %s (%d)"), SimEnums::ToString(Status.Status), Status.Duration));
	}

	UFont* Font = GEngine->GetSmallFont();
	const float Line = 18.f * UIScale;
	const float W = 420.f * UIScale;
	Box(X, Y, W, Line * Lines.Num() + 12.f * UIScale, AdvHudPanel, AdvHudBorder);
	float RowY = Y + 6.f * UIScale;
	for (int32 Index = 0; Index < Lines.Num(); ++Index)
	{
		Text(Lines[Index], X + 8.f * UIScale, RowY, Index == 0 ? (Unit->Team == ESimTeam::Party ? AdvHudParty : AdvHudEnemy) : FLinearColor::White, Font, 1.2f);
		RowY += Line;
	}
}

void AAdvCombatHUD::DrawHand(const AAdvCombatDirector& Director, const AAdvCombatPlayerController& Controller, int32 UnitId)
{
	const FSimState& State = Director.GetState();
	const FSimContent& Content = Director.GetContent();
	const FSimUnit* Unit = State.FindUnit(UnitId);
	if (!Unit || Unit->Hand.Num() == 0)
	{
		return;
	}

	const float CardW = 190.f * UIScale;
	const float CardH = 150.f * UIScale;
	const float Gap = 10.f * UIScale;
	const float TotalW = Unit->Hand.Num() * CardW + (Unit->Hand.Num() - 1) * Gap;
	float X = (Canvas->ClipX - TotalW) * 0.5f;
	const float Y = Canvas->ClipY - CardH - 16.f * UIScale;
	UFont* Small = GEngine->GetSmallFont();

	for (int32 Index = 0; Index < Unit->Hand.Num(); ++Index)
	{
		const FName CardId = Unit->Hand[Index];
		const FSimCardDef* Card = Content.FindCard(CardId);
		FString Error;
		const bool bPlayable = Card && SimCards::CanPlayNow(State, Content, *Unit, *Card, Error);
		const bool bSelected = Controller.GetSelectedCard() == CardId;
		const bool bPicking = Controller.IsPickingDiscards();
		const bool bMarked = Controller.IsMarkedForDiscard(Index);

		Box(X, Y, CardW, CardH, bPlayable ? FLinearColor(0.06f, 0.09f, 0.16f, 0.94f) : FLinearColor(0.07f, 0.07f, 0.07f, 0.88f),
			bMarked ? AdvHudEnemy : (bSelected ? AdvHudGold : AdvHudBorder));
		if (bPlayable || bPicking)
		{
			AddButton(X, Y, CardW, CardH, EAdvHudAction::Card, Index);
		}
		// Deck tier above Common (design doc, Deck system): the tier name, and a generated instance's quality roll.
		if (Card && Unit->CardTier(*Card) > 0)
		{
			FName GenBase;
			int32 GenTier = 0;
			int32 GenQuality = 0;
			int32 GenSeed = 0;
			const FString Tier = SimCardGen::ParseInstanceId(Card->Id, GenBase, GenTier, GenQuality, GenSeed)
				? FString::Printf(TEXT("%s Q%d"), SimFormulas::RarityName(Unit->CardTier(*Card)), GenQuality)
				: FString(SimFormulas::RarityName(Unit->CardTier(*Card)));
			Text(Tier.ToUpper(), X + 8.f * UIScale, Y + CardH - 48.f * UIScale, AdvHudGold, Small, 1.1f);
		}
		// Wild Surge: drawn this turn, so it hits harder if it's played now.
		if (Unit->Path == ESimPath::WildMagic && Unit->FreshDraws.Contains(CardId))
		{
			const FString Surge = FString::Printf(TEXT("SURGE +%d"), Card ? SimFormulas::WildSurgeDice(Card->Cost) : 0);
			Text(Surge, X + CardW - Measure(Surge, Small, 1.1f).X - 8.f * UIScale, Y + 28.f * UIScale, AdvHudGold, Small, 1.1f);
		}
		if (bMarked)
		{
			const FString Discard = TEXT("DISCARD");
			Text(Discard, X + (CardW - Measure(Discard).X) * 0.5f, Y + CardH - 26.f * UIScale, AdvHudEnemy);
		}

		const FLinearColor TitleColor = bPlayable ? FLinearColor::White : AdvHudDim;
		Text(FString::Printf(TEXT("%d  %s"), Index + 1, Card ? *Card->Name : *CardId.ToString()), X + 8.f * UIScale, Y + 6.f * UIScale, TitleColor);
		if (Card)
		{
			FString Frame = SimEnums::ToString(Card->Slot);
			if (Card->Cost > 0)
			{
				Frame += FString::Printf(TEXT("   %d %s"), Card->Cost, *Card->Resource.ToString());
			}
			Text(Frame, X + 8.f * UIScale, Y + 28.f * UIScale, bPlayable ? AdvHudGold : AdvHudDim, Small, 1.1f);

			// The card's text, then one line per rarity tier in its tier's colour (stacked rarity, SimCardGen).
			TArray<FString> Lines;
			TArray<FLinearColor> Colors;
			const FLinearColor Plain = bPlayable ? FLinearColor(0.85f, 0.85f, 0.85f) : AdvHudDim;
			Wrap(Card->Text, CardW - 16.f * UIScale, Small, 1.1f, Lines);
			Colors.Init(Plain, Lines.Num());
			for (const FSimCardTierLine& TierLine : Card->TierLines)
			{
				static const FLinearColor TierColors[] = { FLinearColor(0.35f, 0.85f, 0.4f), FLinearColor(0.4f, 0.65f, 1.f), FLinearColor(1.f, 0.6f, 0.18f) };
				TArray<FString> Wrapped;
				Wrap(TierLine.Text, CardW - 16.f * UIScale, Small, 1.1f, Wrapped);
				Lines.Append(Wrapped);
				for (int32 Each = 0; Each < Wrapped.Num(); ++Each)
				{
					Colors.Add(bPlayable ? TierColors[FMath::Clamp(TierLine.Tier, 1, 3) - 1] : AdvHudDim);
				}
			}
			float LineY = Y + 48.f * UIScale;
			for (int32 LineIndex = 0; LineIndex < Lines.Num(); ++LineIndex)
			{
				if (LineY > Y + CardH - 18.f * UIScale)
				{
					break;
				}
				Text(Lines[LineIndex], X + 8.f * UIScale, LineY, Colors[LineIndex], Small, 1.1f);
				LineY += 15.f * UIScale;
			}
		}
		X += CardW + Gap;
	}
}

void AAdvCombatHUD::DrawActionButtons(const AAdvCombatDirector& Director, int32 UnitId)
{
	const FSimUnit* Unit = Director.GetState().FindUnit(UnitId);
	const float W = 170.f * UIScale;
	const float H = 38.f * UIScale;
	const float X = Canvas->ClipX - W - 16.f * UIScale;
	float Y = Canvas->ClipY - 6.f * (H + 8.f * UIScale) - 8.f * UIScale;
	const bool bCanAct = Unit && Director.IsPlayerTurn();
	const AAdvCombatPlayerController* PC = Cast<AAdvCombatPlayerController>(GetOwningPlayerController());

	// Above the fixed buttons: the class basic actions (Z X C V), then the empower control for the Evoker and Zealot.
	const int32 NumBasic = Unit ? FMath::Min(Unit->BasicActions.Num(), 4) : 0;
	const bool bEmpowerPath = Unit && (Unit->Path == ESimPath::Overchannel || Unit->Path == ESimPath::RighteousSmite);
	float TopY = Y - NumBasic * (H + 8.f * UIScale) - (bEmpowerPath ? H + 8.f * UIScale : 0.f);
	static const TCHAR* const BasicKeys[4] = { TEXT("Z"), TEXT("X"), TEXT("C"), TEXT("V") };
	for (int32 Index = 0; Index < NumBasic; ++Index)
	{
		const FSimCardDef* Action = Director.GetContent().FindCard(Unit->BasicActions[Index]);
		FString Error;
		const bool bUsable = bCanAct && Action && SimCards::CanUseBasicAction(Director.GetState(), Director.GetContent(), *Unit, *Action, Error);
		const bool bSelected = PC && Action && PC->GetSelectedBasicAction() == Action->Id;
		FString Label = Action ? Action->Name : Unit->BasicActions[Index].ToString();
		if (Action && Action->Cost > 0)
		{
			Label += FString::Printf(TEXT(" %d"), Action->Cost);
		}
		if (bSelected && PC->IsPickingDiscards())
		{
			Label += FString::Printf(TEXT(" [%d]"), PC->GetDiscardCount());
		}
		Button(FString::Printf(TEXT("%s (%s)"), *Label, BasicKeys[Index]), X, TopY, W, H, EAdvHudAction::BasicAction, Index, bUsable || bSelected, bSelected);
		TopY += H + 8.f * UIScale;
	}
	if (bEmpowerPath)
	{
		const float Small = H;
		const bool bOver = Unit->Path == ESimPath::Overchannel;
		const int32 Amount = PC ? PC->GetEmpower() : 0;
		Button(TEXT("-"), X, TopY, Small, H, EAdvHudAction::EmpowerDown, INDEX_NONE, bCanAct && Amount > 0);
		Button(TEXT("+"), X + W - Small, TopY, Small, H, EAdvHudAction::EmpowerUp, INDEX_NONE, bCanAct && !Unit->Budget.bPathBonusUsed);
		const FString Label = FString::Printf(TEXT("%s +%d [ ]"), bOver ? TEXT("Mana") : TEXT("Faith"), Amount);
		const FVector2D Size = Measure(Label, GEngine->GetSmallFont(), 1.2f);
		Box(X + Small + 4.f * UIScale, TopY, W - 2.f * Small - 8.f * UIScale, H, AdvHudPanel, Amount > 0 ? AdvHudGold : AdvHudBorder);
		Text(Label, X + (W - Size.X) * 0.5f, TopY + (H - Size.Y) * 0.5f, Amount > 0 ? AdvHudGold : FLinearColor::White, GEngine->GetSmallFont(), 1.2f);
	}

	{
		const FSimUnit* Hero = Director.GetState().FindUnit(Director.GetHeroUnitId());
		const FString Mode = Director.IsSoloHero()
			? FString::Printf(TEXT("Play: %s + AI (M)"), Hero ? *Hero->Name : TEXT("-"))
			: FString(TEXT("Play: all heroes (M)"));
		Button(Mode, X, Y, W, H, EAdvHudAction::ControlMode, INDEX_NONE, true, Director.IsSoloHero());
	}
	Y += H + 8.f * UIScale;
	Button(Director.IsAutoParty() ? TEXT("Autopilot: ON (P)") : TEXT("Autopilot: off (P)"), X, Y, W, H, EAdvHudAction::AutoParty, INDEX_NONE, true, Director.IsAutoParty());
	Y += H + 8.f * UIScale;
	Button(TEXT("Brace (B)"), X, Y, W, H, EAdvHudAction::Brace, INDEX_NONE, bCanAct && !Unit->Budget.bQuickUsed);
	Y += H + 8.f * UIScale;
	{
		const TCHAR* FuryLabel = TEXT("Fury action (G)");
		if (Unit && Unit->Path == ESimPath::RecklessImpulse)
		{
			FuryLabel = Unit->Budget.bFuryStrikeReady ? TEXT("Fury Strike armed") : TEXT("Fury Strike (G)");
		}
		else if (Unit && Unit->Path == ESimPath::ProtectiveInstinct)
		{
			const AAdvCombatPlayerController* AimController = Cast<AAdvCombatPlayerController>(GetOwningPlayerController());
			FuryLabel = (AimController && AimController->IsAimingFuryThrow()) ? TEXT("Throw: click an enemy") : TEXT("Taunting Throw (G)");
		}
		else if (Unit && Unit->Path == ESimPath::BattleCommand)
		{
			const AAdvCombatPlayerController* AimController = Cast<AAdvCombatPlayerController>(GetOwningPlayerController());
			FuryLabel = (AimController && AimController->IsAimingFuryThrow()) ? TEXT("Stand Fast: click an ally") : TEXT("Stand Fast (G)");
		}
		FString FuryError;
		Button(FuryLabel, X, Y, W, H, EAdvHudAction::FuryAction, INDEX_NONE, bCanAct && SimCombat::CanUseFuryAction(*Unit, FuryError));
	}
	Y += H + 8.f * UIScale;
	Button(PC && PC->IsAimingFace() ? FString(TEXT("Turn: click a direction")) : FString::Printf(TEXT("Turn, %s (T)"), *SimGeo::Metres(SimFormulas::FaceMoveCost)), X, Y, W, H, EAdvHudAction::Face, INDEX_NONE,
		bCanAct && Unit->Budget.MoveLeft >= SimFormulas::FaceMoveCost, PC && PC->IsAimingFace());
	Y += H + 8.f * UIScale;
	Button(TEXT("End turn (Space)"), X, Y, W, H, EAdvHudAction::EndTurn, INDEX_NONE, bCanAct);
}

void AAdvCombatHUD::DrawDecision(const AAdvCombatDirector& Director)
{
	const FSimState& State = Director.GetState();
	const FSimDecision& Decision = Director.GetPendingDecision();
	const FString Reactor = AdvUnitName(State, Decision.ReactorId);
	const FString Trigger = AdvUnitName(State, Decision.TriggerId);
	FString Title;
	switch (Decision.Window)
	{
	case ESimReactionWindow::AttackDeclared:
		Title = FString::Printf(TEXT("%s attacks %s"), *Trigger, *AdvUnitName(State, Decision.TargetId));
		break;
	case ESimReactionWindow::AttackHit:
		// Collision combat: the blow has already connected; the roll only decides the crit.
		Title = FString::Printf(TEXT("%s's blow lands on %s (crit roll %d)"), *Trigger, *AdvUnitName(State, Decision.TargetId), Decision.Roll);
		break;
	case ESimReactionWindow::LeavingReach:
		Title = FString::Printf(TEXT("%s is leaving %s's reach"), *Trigger, *Reactor);
		break;
	case ESimReactionWindow::EnteredRange:
		Title = FString::Printf(TEXT("%s moves into %s's range"), *Trigger, *Reactor);
		break;
	case ESimReactionWindow::AllyWounded:
		Title = FString::Printf(TEXT("%s wounds %s badly"), *Trigger, *AdvUnitName(State, Decision.TargetId));
		break;
	case ESimReactionWindow::AttackRolled:
		// Forewarn: offered before the blow is made (nothing is rolled yet).
		Title = FString::Printf(TEXT("%s is about to %s %s"), *Trigger, Decision.bMeleeAttack ? TEXT("strike") : TEXT("shoot at"),
			*AdvUnitName(State, Decision.TargetId));
		break;
	default:
		break;
	}

	const float W = 560.f * UIScale;
	const float RowH = 36.f * UIScale;
	const int32 Rows = Decision.Options.Num() + 1;
	const float H = 70.f * UIScale + Rows * (RowH + 6.f * UIScale);
	const float X = (Canvas->ClipX - W) * 0.5f;
	const float Y = Canvas->ClipY * 0.30f;
	Box(X, Y, W, H, FLinearColor(0.03f, 0.03f, 0.05f, 0.95f), AdvHudGold);
	Text(FString::Printf(TEXT("Reaction: %s"), *Reactor), X + 12.f * UIScale, Y + 8.f * UIScale, AdvHudGold);
	Text(Title, X + 12.f * UIScale, Y + 32.f * UIScale, FLinearColor::White, GEngine->GetSmallFont(), 1.2f);

	float RowY = Y + 62.f * UIScale;
	for (int32 Index = 0; Index < Decision.Options.Num(); ++Index)
	{
		const FSimReactionOption& Option = Decision.Options[Index];
		FString Label = AdvReactionLabel(Option.Reaction);
		if (Option.Reaction == ESimReaction::WardingPrayer)
		{
			Label = FString::Printf(TEXT("%s: %s"), *Label, *Option.CardId.ToString());
		}
		else if (Option.Reaction == ESimReaction::Forewarn)
		{
			// The lowest omen is spent and the blow's aim is pushed off: a swing as if the ally sidestepped, a shot veers.
			const bool bSwing = Decision.bMeleeAttack;
			Label = FString::Printf(TEXT("Forewarn: spend omen %d, the %s"), Option.Value,
				bSwing ? TEXT("swing lands as if they sidestepped 1 m") : TEXT("shot veers off its mark"));
		}
		Button(FString::Printf(TEXT("%d.  %s"), Index + 1, *Label),
			X + 12.f * UIScale, RowY, W - 24.f * UIScale, RowH, EAdvHudAction::DecisionOption, Index, true);
		RowY += RowH + 6.f * UIScale;
	}
	Button(TEXT("Pass (X)"), X + 12.f * UIScale, RowY, W - 24.f * UIScale, RowH, EAdvHudAction::DecisionPass, INDEX_NONE, true);
}

void AAdvCombatHUD::DrawLog(const AAdvCombatDirector& Director)
{
	const TArray<FString>& Log = Director.GetLog();
	UFont* Font = GEngine->GetSmallFont();
	const float W = 520.f * UIScale;
	const float Line = 16.f * UIScale;
	const int32 MaxLines = 22;
	const int32 Count = FMath::Min(MaxLines, Log.Num());
	const float X = Canvas->ClipX - W - 16.f * UIScale;
	const float Y = 16.f * UIScale;
	Box(X, Y, W, Line * Count + 12.f * UIScale, AdvHudPanel, AdvHudBorder);
	float RowY = Y + 6.f * UIScale;
	for (int32 Index = Log.Num() - Count; Index < Log.Num(); ++Index)
	{
		FString Entry = Log[Index];
		// Keep it on one line.
		while (Entry.Len() > 8 && Measure(Entry, Font, 1.1f).X > W - 16.f * UIScale)
		{
			Entry = Entry.LeftChop(4) + TEXT("..");
		}
		const bool bRound = Entry.StartsWith(TEXT("---"));
		Text(Entry, X + 8.f * UIScale, RowY, bRound ? AdvHudGold : FLinearColor(0.88f, 0.88f, 0.88f), Font, 1.1f);
		RowY += Line;
	}
}

void AAdvCombatHUD::DrawFloatingTexts(const AAdvCombatDirector& Director)
{
	UFont* Font = GEngine->GetLargeFont();
	for (const FAdvFloatingText& Entry : Director.GetFloatingTexts())
	{
		if (Entry.Age < 0.f)
		{
			continue;
		}
		const FVector Screen = Project(Entry.World + FVector(0.f, 0.f, Entry.Age * 50.f));
		if (Screen.Z <= 0.f)
		{
			continue;
		}
		FLinearColor Color = Entry.Color;
		Color.A = FMath::Clamp(1.8f - Entry.Age, 0.f, 1.f);
		const FVector2D Size = Measure(Entry.Text, Font, 0.8f);
		DrawText(Entry.Text, FLinearColor(0.f, 0.f, 0.f, Color.A), Screen.X - Size.X * 0.5f + 2.f, Screen.Y + 2.f, Font, 0.8f * UIScale);
		DrawText(Entry.Text, Color, Screen.X - Size.X * 0.5f, Screen.Y, Font, 0.8f * UIScale);
	}
}

void AAdvCombatHUD::DrawHoverInfo(const AAdvCombatPlayerController& Controller)
{
	const FString& Info = Controller.GetHoverInfo();
	if (Info.IsEmpty())
	{
		return;
	}
	float MouseX = 0.f;
	float MouseY = 0.f;
	if (!Controller.GetMousePosition(MouseX, MouseY))
	{
		return;
	}
	UFont* Font = GEngine->GetSmallFont();
	TArray<FString> Lines;
	Info.ParseIntoArray(Lines, TEXT("\n"), true);
	float W = 0.f;
	for (const FString& Line : Lines)
	{
		W = FMath::Max(W, Measure(Line, Font, 1.2f).X);
	}
	const float Line = 18.f * UIScale;
	W += 16.f * UIScale;
	const float H = Lines.Num() * Line + 10.f * UIScale;
	float X = MouseX + 20.f * UIScale;
	float Y = MouseY + 20.f * UIScale;
	X = FMath::Min(X, Canvas->ClipX - W - 4.f);
	Y = FMath::Min(Y, Canvas->ClipY - H - 4.f);
	Box(X, Y, W, H, AdvHudPanel, AdvHudBorder);
	float RowY = Y + 5.f * UIScale;
	for (const FString& Entry : Lines)
	{
		Text(Entry, X + 8.f * UIScale, RowY, FLinearColor::White, Font, 1.2f);
		RowY += Line;
	}
}

void AAdvCombatHUD::DrawHelp(const AAdvCombatPlayerController& Controller)
{
	UFont* Font = GEngine->GetSmallFont();
	const float X = 16.f * UIScale;
	if (!Controller.IsHelpVisible())
	{
		Text(TEXT("H: help"), X, Canvas->ClipY - 26.f * UIScale, AdvHudDim, Font, 1.2f);
		return;
	}
	const TCHAR* Lines[] = {
		TEXT("Left click: walk anywhere in the blue area (the cyan line is the path), attack a unit marked red; the white ring is your reach"),
		TEXT("1-9 or click: pick a card, then click its target"),
		TEXT("Right click: cancel the card or action"),
		TEXT("Z X C V: class actions (Haste, Mind Spike, Chaotic Bolt, Tempt Fate...)"),
		TEXT("Mind Spike / Tempt Fate: click cards to discard, then a target / the action again"),
		TEXT("[ ]: extra Mana (Overchannel) or Faith (Smite) on the next attack or card"),
		TEXT("B: brace    G: Fury action, 4 Fury (Fury Strike / Taunting Throw: G, then click an enemy)    Space: end turn    Tab: next party member"),
		TEXT("T: turn to face any direction (click a point), 1.5 m of movement; enemies behind you get openings"),
		TEXT("Aiming a card: the white ring is its range, orange rings its area, red marks who it would hit"),
		TEXT("Aimed spells and shots: the dots are sampled casts, the hover text gives each unit's odds (allies too)"),
		TEXT("Traces: shots, swings, blasts and chain jumps draw on the board; console AdvTraces 0|1|2 (2 holds them), AdvTracesClear"),
		TEXT("WASD: pan    Q/E: rotate    Wheel: zoom    F: find unit"),
		TEXT("M: control mode (you play all heroes / one hero with AI companions / the AI plays all)    Tab (one hero): change hero"),
		TEXT("P: autopilot    R (fight over) or F5: next fight, the party keeps its wounds    H: hide help"),
		TEXT("Console: AdvShortRest  AdvLongRest  AdvParty  AdvReset (fresh party)  AdvControl all|solo|ai  AdvAttrition 0|1  AdvTuned 0|1"),
		TEXT("I: show enemy intents (debug)"),
		TEXT("K: deck manager (decks, active deck, card pool)"),
		TEXT("O: world map (travel, areas, dungeons); AdvWorldNew <seed>"),
	};
	const float Line = 17.f * UIScale;
	const int32 Count = UE_ARRAY_COUNT(Lines);
	const float W = 400.f * UIScale;
	const float Y = Canvas->ClipY - Count * Line - 28.f * UIScale - 180.f * UIScale;
	Box(X, Y, W, Count * Line + 12.f * UIScale, AdvHudPanel, AdvHudBorder);
	float RowY = Y + 6.f * UIScale;
	for (const TCHAR* Entry : Lines)
	{
		Text(Entry, X + 8.f * UIScale, RowY, FLinearColor(0.8f, 0.8f, 0.8f), Font, 1.15f);
		RowY += Line;
	}
}
