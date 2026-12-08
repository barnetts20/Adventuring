// Adventuring - headless rules core.

#include "SimCombatTypes.h"

FSimCommand FSimCommand::MakeMove(int32 ActorId, const TArray<FSimPos>& Path)
{
	FSimCommand Command;
	Command.Type = ESimCommandType::Move;
	Command.ActorId = ActorId;
	Command.Path = Path;
	return Command;
}

FSimCommand FSimCommand::MakeAttack(int32 ActorId, int32 TargetId, ESimLoadout Loadout)
{
	FSimCommand Command;
	Command.Type = ESimCommandType::Attack;
	Command.ActorId = ActorId;
	Command.TargetId = TargetId;
	Command.Loadout = Loadout;
	return Command;
}

FSimCommand FSimCommand::MakeBrace(int32 ActorId)
{
	FSimCommand Command;
	Command.Type = ESimCommandType::Brace;
	Command.ActorId = ActorId;
	return Command;
}

FSimCommand FSimCommand::MakeBasicAction(int32 ActorId, FName ActionId, int32 TargetId, FSimPos TargetPos)
{
	FSimCommand Command;
	Command.Type = ESimCommandType::BasicAction;
	Command.ActorId = ActorId;
	Command.CardId = ActionId;
	Command.TargetId = TargetId;
	Command.TargetPos = TargetPos;
	return Command;
}

FSimCommand FSimCommand::MakeFuryAction(int32 ActorId, int32 TargetId)
{
	FSimCommand Command;
	Command.Type = ESimCommandType::FuryAction;
	Command.ActorId = ActorId;
	Command.TargetId = TargetId;
	return Command;
}

FSimCommand FSimCommand::MakePlayCard(int32 ActorId, FName CardId, int32 TargetId, FSimPos TargetPos, const TArray<int32>& TargetIds)
{
	FSimCommand Command;
	Command.Type = ESimCommandType::PlayCard;
	Command.ActorId = ActorId;
	Command.CardId = CardId;
	Command.TargetId = TargetId;
	Command.TargetPos = TargetPos;
	Command.TargetIds = TargetIds;
	return Command;
}

FSimCommand FSimCommand::MakeFace(int32 ActorId, FSimPos Point)
{
	FSimCommand Command;
	Command.Type = ESimCommandType::Face;
	Command.ActorId = ActorId;
	Command.TargetPos = Point;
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
	const FString Empowered = Empower > 0 ? FString::Printf(TEXT(" (empower %d)"), Empower) : FString();
	switch (Type)
	{
	case ESimCommandType::Move:
	{
		const FSimPos End = Path.Num() > 0 ? Path.Last() : FSimPos::Unset();
		return FString::Printf(TEXT("Move #%d %d waypoints to %s"), ActorId, Path.Num(), *End.ToString());
	}
	case ESimCommandType::Attack:  return FString::Printf(TEXT("Attack #%d -> #%d%s"), ActorId, TargetId, *Empowered);
	case ESimCommandType::Brace:   return FString::Printf(TEXT("Brace #%d"), ActorId);
	case ESimCommandType::PlayCard:
		return TargetId != INDEX_NONE
			? FString::Printf(TEXT("PlayCard #%d %s -> #%d%s"), ActorId, *CardId.ToString(), TargetId, *Empowered)
			: FString::Printf(TEXT("PlayCard #%d %s -> %s%s"), ActorId, *CardId.ToString(), *TargetPos.ToString(), *Empowered);
	case ESimCommandType::EndTurn: return FString::Printf(TEXT("EndTurn #%d"), ActorId);
	case ESimCommandType::BasicAction:
		return TargetId != INDEX_NONE
			? FString::Printf(TEXT("BasicAction #%d %s -> #%d"), ActorId, *CardId.ToString(), TargetId)
			: FString::Printf(TEXT("BasicAction #%d %s"), ActorId, *CardId.ToString());
	case ESimCommandType::FuryAction: return TargetId != INDEX_NONE ? FString::Printf(TEXT("FuryAction #%d -> #%d"), ActorId, TargetId) : FString::Printf(TEXT("FuryAction #%d"), ActorId);
	case ESimCommandType::Face:    return FString::Printf(TEXT("Face #%d toward %s"), ActorId, *TargetPos.ToString());
	default:                       return TEXT("Unknown command");
	}
}
