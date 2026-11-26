// Adventuring - headless rules core.

#include "SimCombatTypes.h"

FSimCommand FSimCommand::MakeMove(int32 ActorId, const TArray<FIntPoint>& Path)
{
	FSimCommand Command;
	Command.Type = ESimCommandType::Move;
	Command.ActorId = ActorId;
	Command.Path = Path;
	return Command;
}

FSimCommand FSimCommand::MakeAttack(int32 ActorId, int32 TargetId)
{
	FSimCommand Command;
	Command.Type = ESimCommandType::Attack;
	Command.ActorId = ActorId;
	Command.TargetId = TargetId;
	return Command;
}

FSimCommand FSimCommand::MakeBrace(int32 ActorId)
{
	FSimCommand Command;
	Command.Type = ESimCommandType::Brace;
	Command.ActorId = ActorId;
	return Command;
}

FSimCommand FSimCommand::MakePlayCard(int32 ActorId, FName CardId, int32 TargetId, FIntPoint TargetTile)
{
	FSimCommand Command;
	Command.Type = ESimCommandType::PlayCard;
	Command.ActorId = ActorId;
	Command.CardId = CardId;
	Command.TargetId = TargetId;
	Command.TargetTile = TargetTile;
	return Command;
}

FSimCommand FSimCommand::MakeEndTurn(int32 ActorId)
{
	FSimCommand Command;
	Command.Type = ESimCommandType::EndTurn;
	Command.ActorId = ActorId;
	return Command;
}

FString FSimCommand::ToString() const
{
	switch (Type)
	{
	case ESimCommandType::Move:
	{
		const FIntPoint End = Path.Num() > 0 ? Path.Last() : FIntPoint(-1, -1);
		return FString::Printf(TEXT("Move #%d %d tiles to (%d, %d)"), ActorId, Path.Num(), End.X, End.Y);
	}
	case ESimCommandType::Attack:  return FString::Printf(TEXT("Attack #%d -> #%d"), ActorId, TargetId);
	case ESimCommandType::Brace:   return FString::Printf(TEXT("Brace #%d"), ActorId);
	case ESimCommandType::PlayCard:
		return TargetId != INDEX_NONE
			? FString::Printf(TEXT("PlayCard #%d %s -> #%d"), ActorId, *CardId.ToString(), TargetId)
			: FString::Printf(TEXT("PlayCard #%d %s -> (%d, %d)"), ActorId, *CardId.ToString(), TargetTile.X, TargetTile.Y);
	case ESimCommandType::EndTurn: return FString::Printf(TEXT("EndTurn #%d"), ActorId);
	default:                       return TEXT("Unknown command");
	}
}
