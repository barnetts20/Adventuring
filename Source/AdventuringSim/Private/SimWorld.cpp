// Adventuring - headless rules core.

#include "SimWorld.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
	using FWorldJsonArray = TArray<TSharedPtr<FJsonValue>>;

	constexpr uint64 WorldLayoutStream = 301;
	/** Zone sizes. */
	constexpr uint64 WorldSizeStream = 307;
	/** Cities' districts. */
	constexpr uint64 WorldDistrictStream = 311;
	constexpr int32 RandomScale = 1000000;

	double WorldRandom01(FSimRng& Rng)
	{
		return static_cast<double>(Rng.RangeInclusive(0, RandomScale)) / RandomScale;
	}

	double WorldDistSq(const FSimWorldPoint& A, const FSimWorldPoint& B)
	{
		return FMath::Square(A.X - B.X) + FMath::Square(A.Y - B.Y);
	}

	FString WorldJsonString(const FJsonObject& Obj, const TCHAR* Field)
	{
		FString Out;
		Obj.TryGetStringField(Field, Out);
		return Out;
	}

	TArray<FString> WorldJsonStrings(const FJsonObject& Obj, const TCHAR* Field)
	{
		TArray<FString> Out;
		const FWorldJsonArray* Values = nullptr;
		if (Obj.TryGetArrayField(Field, Values))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				if (Value.IsValid())
				{
					Out.Add(Value->AsString());
				}
			}
		}
		return Out;
	}

	int32 WorldDigits(const FString& Text)
	{
		int32 Value = 0;
		for (int32 Index = 0; Index < Text.Len(); ++Index)
		{
			const TCHAR Char = Text[Index];
			if (Char < TEXT('0') || Char > TEXT('9'))
			{
				return -1;
			}
			Value = Value * 10 + (Char - TEXT('0'));
		}
		return Text.Len() > 0 ? Value : -1;
	}

	/** Zones joined over the given routes (skipping Skip), from Start. */
	TArray<bool> WorldReach(int32 ZoneCount, const TArray<FSimWorldRoute>& Routes, int32 Start, int32 Skip, bool bSecretToo)
	{
		TArray<bool> Seen;
		Seen.Init(false, ZoneCount);
		if (!Seen.IsValidIndex(Start))
		{
			return Seen;
		}
		TArray<int32> Open = { Start };
		Seen[Start] = true;
		while (Open.Num() > 0)
		{
			const int32 Zone = Open.Pop();
			for (int32 Index = 0; Index < Routes.Num(); ++Index)
			{
				const FSimWorldRoute& Route = Routes[Index];
				if (Index == Skip || !Route.Touches(Zone) || (!bSecretToo && Route.Kind == ESimRouteKind::Secret))
				{
					continue;
				}
				const int32 Other = Route.Other(Zone);
				if (!Seen[Other])
				{
					Seen[Other] = true;
					Open.Add(Other);
				}
			}
		}
		return Seen;
	}

	template <typename T>
	void WorldShuffle(TArray<T>& Items, FSimRng& Rng)
	{
		for (int32 Index = Items.Num() - 1; Index > 0; --Index)
		{
			const int32 Other = Rng.RangeInclusive(0, Index);
			if (Other != Index)
			{
				Items.Swap(Index, Other);
			}
		}
	}

	/** A route's drawing: two bends pushed sideways a little, so roads don't look ruled. */
	void WorldBendRoute(FSimWorldRoute& Route, const FSimWorldPoint& A, const FSimWorldPoint& B, FSimRng& Rng)
	{
		Route.Points.Reset();
		Route.Points.Add(A);
		const double DX = B.X - A.X;
		const double DY = B.Y - A.Y;
		const double Length = FMath::Sqrt(DX * DX + DY * DY);
		if (Route.Kind != ESimRouteKind::Secret && Length > 1.0)
		{
			const double PX = -DY / Length;
			const double PY = DX / Length;
			for (const double T : { 1.0 / 3.0, 2.0 / 3.0 })
			{
				const double Offset = (WorldRandom01(Rng) - 0.5) * 0.18 * Length;
				FSimWorldPoint Bend;
				Bend.X = A.X + DX * T + PX * Offset;
				Bend.Y = A.Y + DY * T + PY * Offset;
				Route.Points.Add(Bend);
			}
		}
		Route.Points.Add(B);
	}

	const TCHAR* WorldKindColor(FName Kind)
	{
		const FString Text = Kind.ToString();
		if (Text == TEXT("city")) { return TEXT("#5a3d8a"); }
		if (Text == TEXT("town")) { return TEXT("#2f5d9a"); }
		if (Text == TEXT("village")) { return TEXT("#4f86c6"); }
		if (Text == TEXT("camp")) { return TEXT("#c27c2c"); }
		if (Text == TEXT("cemetery")) { return TEXT("#6b6b6b"); }
		if (Text == TEXT("ruins")) { return TEXT("#8a5a44"); }
		if (Text == TEXT("wilds")) { return TEXT("#3f7a3a"); }
		if (Text == TEXT("cave")) { return TEXT("#4a4a3a"); }
		if (Text == TEXT("tower")) { return TEXT("#7a2f2f"); }
		if (Text == TEXT("shrine")) { return TEXT("#c9a227"); }
		if (Text == TEXT("dungeon")) { return TEXT("#8a1f1f"); }
		return TEXT("#555555");
	}

	FString WorldXml(const FString& Text)
	{
		return Text.Replace(TEXT("&"), TEXT("&amp;")).Replace(TEXT("<"), TEXT("&lt;")).Replace(TEXT(">"), TEXT("&gt;")).Replace(TEXT("'"), TEXT("&apos;"));
	}
}

FName SimWorld::PickHostile(const FSimWorldRules& Rules, int32 Danger, FSimRng& Rng)
{
	for (int32 Tier = Danger; Tier >= 1; --Tier)
	{
		const TArray<FName>* Pool = Rules.Hostile.Find(Tier);
		if (Pool && Pool->Num() > 0)
		{
			return (*Pool)[Rng.RangeInclusive(0, Pool->Num() - 1)];
		}
	}
	return NAME_None;
}

namespace SimWorldEnums
{
	const TCHAR* ToString(ESimRouteKind Kind)
	{
		switch (Kind)
		{
		case ESimRouteKind::Road: return TEXT("road");
		case ESimRouteKind::Trail: return TEXT("trail");
		case ESimRouteKind::Wild: return TEXT("wild");
		case ESimRouteKind::Secret: return TEXT("secret");
		case ESimRouteKind::Gate: return TEXT("gate");
		default: return TEXT("?");
		}
	}

	const TCHAR* ToString(ESimZoneSize Size)
	{
		switch (Size)
		{
		case ESimZoneSize::Small: return TEXT("small");
		case ESimZoneSize::Medium: return TEXT("medium");
		case ESimZoneSize::Large: return TEXT("large");
		case ESimZoneSize::Huge: return TEXT("huge");
		case ESimZoneSize::Vast: return TEXT("vast");
		default: return TEXT("?");
		}
	}

	bool ParseSize(const FString& Text, ESimZoneSize& Out)
	{
		for (int32 Index = 0; Index < static_cast<int32>(ESimZoneSize::Count); ++Index)
		{
			if (Text == ToString(static_cast<ESimZoneSize>(Index)))
			{
				Out = static_cast<ESimZoneSize>(Index);
				return true;
			}
		}
		return false;
	}

	const TCHAR* ToString(ESimZoneKnowledge Knowledge)
	{
		switch (Knowledge)
		{
		case ESimZoneKnowledge::Hidden: return TEXT("hidden");
		case ESimZoneKnowledge::Seen: return TEXT("seen");
		case ESimZoneKnowledge::Visited: return TEXT("visited");
		default: return TEXT("?");
		}
	}
}

// ---------------------------------------------------------------------------------------------
// Rules

const FSimZoneKindDef* FSimWorldRules::FindKind(FName Id) const
{
	return Kinds.FindByPredicate([Id](const FSimZoneKindDef& Kind) { return Kind.Id == Id; });
}

bool FSimWorldRules::LoadFromString(const FString& JsonText, FSimWorldRules& Out, TArray<FString>& OutErrors)
{
	const int32 StartErrors = OutErrors.Num();
	Out = FSimWorldRules();
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonText);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		OutErrors.Add(TEXT("world.json: not valid JSON"));
		return false;
	}
	Root->TryGetNumberField(TEXT("zones"), Out.Zones);
	Root->TryGetNumberField(TEXT("secrets"), Out.Secrets);
	Root->TryGetNumberField(TEXT("width"), Out.Width);
	Root->TryGetNumberField(TEXT("height"), Out.Height);
	Root->TryGetNumberField(TEXT("minSpacing"), Out.MinSpacing);
	Root->TryGetNumberField(TEXT("prunePercent"), Out.PrunePercent);
	Root->TryGetNumberField(TEXT("hoursPerDay"), Out.HoursPerDay);
	Root->TryGetNumberField(TEXT("dayStartHour"), Out.DayStartHour);
	Root->TryGetNumberField(TEXT("campAmbushPercent"), Out.CampAmbushPercent);
	Root->TryGetNumberField(TEXT("rumorPercent"), Out.RumorPercent);

	const TSharedPtr<FJsonObject>* Routes = nullptr;
	if (Root->TryGetObjectField(TEXT("routes"), Routes))
	{
		for (int32 Kind = 0; Kind < static_cast<int32>(ESimRouteKind::Count); ++Kind)
		{
			const TSharedPtr<FJsonObject>* RouteObj = nullptr;
			if ((*Routes)->TryGetObjectField(SimWorldEnums::ToString(static_cast<ESimRouteKind>(Kind)), RouteObj))
			{
				FSimRouteKindDef& Def = Out.Routes[Kind];
				(*RouteObj)->TryGetNumberField(TEXT("speed"), Def.Speed);
				(*RouteObj)->TryGetNumberField(TEXT("encounterPerHour"), Def.EncounterPerHour);
				(*RouteObj)->TryGetNumberField(TEXT("hostilePercent"), Def.HostilePercent);
				if (Def.Speed <= 0.0)
				{
					OutErrors.Add(FString::Printf(TEXT("world.json: route '%s' needs a speed above 0"), SimWorldEnums::ToString(static_cast<ESimRouteKind>(Kind))));
				}
			}
		}
	}
	const FWorldJsonArray* Danger = nullptr;
	if (Root->TryGetArrayField(TEXT("dangerByHops"), Danger))
	{
		Out.DangerByHops.Reset();
		for (const TSharedPtr<FJsonValue>& Value : *Danger)
		{
			Out.DangerByHops.Add(Value.IsValid() ? FMath::Max(1, FMath::RoundToInt(Value->AsNumber())) : 1);
		}
	}
	const FWorldJsonArray* Levels = nullptr;
	if (Root->TryGetArrayField(TEXT("levelByDanger"), Levels))
	{
		Out.LevelByDanger.Reset();
		for (const TSharedPtr<FJsonValue>& Value : *Levels)
		{
			Out.LevelByDanger.Add(Value.IsValid() ? FMath::Max(1, FMath::RoundToInt(Value->AsNumber())) : 1);
		}
	}
	const TSharedPtr<FJsonObject>* PartyDanger = nullptr;
	if (Root->TryGetObjectField(TEXT("dangerByPartyLevel"), PartyDanger))
	{
		Out.DangerByPartyLevel.Reset();
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*PartyDanger)->Values)
		{
			const int32 Level = WorldDigits(Pair.Key);
			if (Level < 1 || !Pair.Value.IsValid())
			{
				OutErrors.Add(FString::Printf(TEXT("world.json: dangerByPartyLevel key '%s' is not a level from 1"), *Pair.Key));
				continue;
			}
			Out.DangerByPartyLevel.Add(Level, FMath::Max(0, FMath::RoundToInt(Pair.Value->AsNumber())));
		}
	}
	Root->TryGetNumberField(TEXT("dangerFromDoom"), Out.DangerFromDoom);
	Root->TryGetNumberField(TEXT("maxDanger"), Out.MaxDanger);
	const TSharedPtr<FJsonObject>* Hostile = nullptr;
	if (Root->TryGetObjectField(TEXT("hostile"), Hostile))
	{
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*Hostile)->Values)
		{
			const int32 Tier = WorldDigits(Pair.Key);
			if (Tier < 1 || !Pair.Value.IsValid())
			{
				OutErrors.Add(FString::Printf(TEXT("world.json: hostile tier '%s' is not a number from 1"), *Pair.Key));
				continue;
			}
			TArray<FName>& Pool = Out.Hostile.FindOrAdd(Tier);
			for (const TSharedPtr<FJsonValue>& Value : Pair.Value->AsArray())
			{
				if (Value.IsValid())
				{
					Pool.Add(FName(*Value->AsString()));
				}
			}
		}
	}
	Out.Friendly = WorldJsonStrings(*Root, TEXT("friendly"));
	if (Out.HoursPerDay < 1 || Out.HoursPerDay > 24 || Out.DayStartHour < 0 || Out.DayStartHour + Out.HoursPerDay > 24)
	{
		OutErrors.Add(TEXT("world.json: hoursPerDay must be 1-24 and end by midnight after dayStartHour"));
	}

	const FWorldJsonArray* Kinds = nullptr;
	if (!Root->TryGetArrayField(TEXT("kinds"), Kinds))
	{
		OutErrors.Add(TEXT("world.json: no 'kinds' array"));
		return false;
	}
	for (const TSharedPtr<FJsonValue>& Value : *Kinds)
	{
		const TSharedPtr<FJsonObject> Obj = Value.IsValid() ? Value->AsObject() : nullptr;
		if (!Obj.IsValid())
		{
			continue;
		}
		FSimZoneKindDef Kind;
		const FString Id = WorldJsonString(*Obj, TEXT("id"));
		if (Id.IsEmpty())
		{
			OutErrors.Add(TEXT("world.json: a kind needs an 'id'"));
			continue;
		}
		Kind.Id = FName(*Id);
		Obj->TryGetNumberField(TEXT("weight"), Kind.Weight);
		Obj->TryGetNumberField(TEXT("max"), Kind.Max);
		Obj->TryGetBoolField(TEXT("settlement"), Kind.bSettlement);
		Obj->TryGetBoolField(TEXT("start"), Kind.bStart);
		Obj->TryGetBoolField(TEXT("secretOnly"), Kind.bSecretOnly);
		const FString Area = WorldJsonString(*Obj, TEXT("area"));
		Kind.AreaTemplate = Area.IsEmpty() ? NAME_None : FName(*Area);
		Kind.Names = WorldJsonStrings(*Obj, TEXT("names"));
		for (const FString& Host : WorldJsonStrings(*Obj, TEXT("hosts")))
		{
			Kind.Hosts.Add(FName(*Host));
		}
		const FWorldJsonArray* Features = nullptr;
		if (Obj->TryGetArrayField(TEXT("features"), Features))
		{
			for (const TSharedPtr<FJsonValue>& FeatureValue : *Features)
			{
				const TSharedPtr<FJsonObject> FeatureObj = FeatureValue.IsValid() ? FeatureValue->AsObject() : nullptr;
				if (!FeatureObj.IsValid())
				{
					continue;
				}
				FSimSecretFeature Feature;
				Feature.Text = WorldJsonString(*FeatureObj, TEXT("text"));
				const FString Location = WorldJsonString(*FeatureObj, TEXT("location"));
				Feature.Location = Location.IsEmpty() ? NAME_None : FName(*Location);
				for (const FString& Skill : WorldJsonStrings(*FeatureObj, TEXT("skills")))
				{
					Feature.Skills.Add(FName(*Skill));
				}
				if (Feature.Text.IsEmpty() || Feature.Skills.Num() == 0)
				{
					OutErrors.Add(FString::Printf(TEXT("world.json: kind '%s' has a feature without text or skills"), *Id));
					continue;
				}
				Kind.Features.Add(Feature);
			}
		}
		const TSharedPtr<FJsonObject>* Districts = nullptr;
		if (Obj->TryGetObjectField(TEXT("districts"), Districts) && Districts && Districts->IsValid())
		{
			Kind.DistrictKind = FName(*WorldJsonString(**Districts, TEXT("kind")));
			const FWorldJsonArray* Count = nullptr;
			if ((*Districts)->TryGetArrayField(TEXT("count"), Count) && Count->Num() == 2 && (*Count)[0].IsValid() && (*Count)[1].IsValid())
			{
				Kind.DistrictsMin = FMath::Max(0, FMath::RoundToInt((*Count)[0]->AsNumber()));
				Kind.DistrictsMax = FMath::Max(Kind.DistrictsMin, FMath::RoundToInt((*Count)[1]->AsNumber()));
			}
			if (Kind.DistrictKind.IsNone() || Kind.DistrictsMax <= 0)
			{
				OutErrors.Add(FString::Printf(TEXT("world.json: kind '%s' districts need a 'kind' and a 'count' [min, max]"), *Id));
			}
		}
		const TSharedPtr<FJsonObject>* Sizes = nullptr;
		if (Obj->TryGetObjectField(TEXT("sizes"), Sizes) && Sizes && Sizes->IsValid())
		{
			for (int32& Weight : Kind.SizeWeights)
			{
				Weight = 0;
			}
			int32 Total = 0;
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*Sizes)->Values)
			{
				ESimZoneSize Size = ESimZoneSize::Medium;
				double Weight = 0.0;
				if (!SimWorldEnums::ParseSize(Pair.Key, Size) || !Pair.Value.IsValid() || !Pair.Value->TryGetNumber(Weight) || Weight < 0.0)
				{
					OutErrors.Add(FString::Printf(TEXT("world.json: kind '%s' sizes are small, medium, large, huge or vast, each with a weight"), *Id));
					continue;
				}
				Kind.SizeWeights[static_cast<int32>(Size)] = FMath::RoundToInt(Weight);
				Total += FMath::RoundToInt(Weight);
			}
			if (Total <= 0)
			{
				OutErrors.Add(FString::Printf(TEXT("world.json: kind '%s' needs a size with a weight above 0"), *Id));
				Kind.SizeWeights[static_cast<int32>(ESimZoneSize::Medium)] = 1;
			}
		}
		if (Kind.Hosts.Num() > 0 && Kind.Features.Num() == 0)
		{
			OutErrors.Add(FString::Printf(TEXT("world.json: kind '%s' hosts secret zones but has no features to hide their entrances"), *Id));
		}
		Out.Kinds.Add(Kind);
	}
	for (const FSimZoneKindDef& Kind : Out.Kinds)
	{
		for (const FName Host : Kind.Hosts)
		{
			if (!Out.FindKind(Host))
			{
				OutErrors.Add(FString::Printf(TEXT("world.json: kind '%s' hosts unknown kind '%s'"), *Kind.Id.ToString(), *Host.ToString()));
			}
		}
	}
	if (!Out.Kinds.ContainsByPredicate([](const FSimZoneKindDef& Kind) { return Kind.bStart; }))
	{
		OutErrors.Add(TEXT("world.json: no kind is marked 'start'"));
	}
	return OutErrors.Num() == StartErrors;
}

bool FSimWorldRules::LoadFromDirectory(const FString& Directory, FSimWorldRules& Out, TArray<FString>& OutErrors)
{
	FString Text;
	const FString Path = FPaths::Combine(Directory, TEXT("world.json"));
	if (!FFileHelper::LoadFileToString(Text, *Path))
	{
		OutErrors.Add(FString::Printf(TEXT("world.json: could not read %s"), *Path));
		return false;
	}
	return LoadFromString(Text, Out, OutErrors);
}

// ---------------------------------------------------------------------------------------------
// The world

TArray<int32> FSimWorld::RoutesOf(int32 Zone) const
{
	TArray<int32> Out;
	for (int32 Index = 0; Index < Routes.Num(); ++Index)
	{
		if (Routes[Index].Touches(Zone))
		{
			Out.Add(Index);
		}
	}
	return Out;
}

int32 FSimWorld::FindRoute(int32 A, int32 B) const
{
	for (int32 Index = 0; Index < Routes.Num(); ++Index)
	{
		if (Routes[Index].Touches(A) && Routes[Index].Touches(B) && A != B)
		{
			return Index;
		}
	}
	return INDEX_NONE;
}

TArray<int32> FSimWorld::SecretsIn(int32 Host) const
{
	TArray<int32> Out;
	for (const FSimWorldZone& Zone : Zones)
	{
		if (Zone.bSecret && Zone.Host == Host)
		{
			Out.Add(Zone.Index);
		}
	}
	return Out;
}

namespace SimWorld
{
	bool Generate(const FSimWorldRules& Rules, uint64 Seed, FSimWorld& OutWorld, TArray<FString>& OutErrors)
	{
		OutWorld = FSimWorld();
		OutWorld.Seed = Seed;
		FSimRng Rng(Seed, WorldLayoutStream);

		// 1. Zones scattered with a minimum spacing (dart throwing).
		const double Margin = 60.0;
		TArray<FSimWorldPoint> Points;
		const double MinSq = FMath::Square(Rules.MinSpacing);
		for (int32 Try = 0; Try < Rules.Zones * 300 && Points.Num() < Rules.Zones; ++Try)
		{
			FSimWorldPoint Point;
			Point.X = Margin + WorldRandom01(Rng) * (Rules.Width - 2.0 * Margin);
			Point.Y = Margin + WorldRandom01(Rng) * (Rules.Height - 2.0 * Margin);
			if (!Points.ContainsByPredicate([&](const FSimWorldPoint& Other) { return WorldDistSq(Point, Other) < MinSq; }))
			{
				Points.Add(Point);
			}
		}
		if (Points.Num() < 4 || Points.Num() * 2 < Rules.Zones)
		{
			OutErrors.Add(FString::Printf(TEXT("World: placed only %d of %d zones; lower minSpacing or enlarge the map"), Points.Num(), Rules.Zones));
			return false;
		}
		const int32 Count = Points.Num();

		// 2. Candidate routes: the Gabriel graph (no other zone inside the circle on a route's span), planar and connected.
		TArray<FSimWorldRoute> Candidates;
		for (int32 A = 0; A < Count; ++A)
		{
			for (int32 B = A + 1; B < Count; ++B)
			{
				FSimWorldPoint Mid;
				Mid.X = (Points[A].X + Points[B].X) * 0.5;
				Mid.Y = (Points[A].Y + Points[B].Y) * 0.5;
				const double RadiusSq = WorldDistSq(Points[A], Points[B]) * 0.25;
				bool bClear = true;
				for (int32 C = 0; C < Count && bClear; ++C)
				{
					bClear = C == A || C == B || WorldDistSq(Points[C], Mid) >= RadiusSq - 1e-6;
				}
				if (bClear)
				{
					FSimWorldRoute Route;
					Route.A = A;
					Route.B = B;
					Route.Length = FMath::Sqrt(WorldDistSq(Points[A], Points[B]));
					Candidates.Add(Route);
				}
			}
		}

		// 3. Thin the web: drop some routes where both ends keep 2 others and the map stays connected.
		TArray<int32> Order;
		for (int32 Index = 0; Index < Candidates.Num(); ++Index)
		{
			Order.Add(Index);
		}
		WorldShuffle(Order, Rng);
		TArray<int32> Degree;
		Degree.Init(0, Count);
		for (const FSimWorldRoute& Route : Candidates)
		{
			Degree[Route.A]++;
			Degree[Route.B]++;
		}
		TArray<bool> Dropped;
		Dropped.Init(false, Candidates.Num());
		for (const int32 Index : Order)
		{
			const FSimWorldRoute& Route = Candidates[Index];
			if (Rng.RangeInclusive(1, 100) > Rules.PrunePercent || Degree[Route.A] <= 2 || Degree[Route.B] <= 2)
			{
				continue;
			}
			TArray<FSimWorldRoute> Kept;
			for (int32 Other = 0; Other < Candidates.Num(); ++Other)
			{
				if (!Dropped[Other] && Other != Index)
				{
					Kept.Add(Candidates[Other]);
				}
			}
			const TArray<bool> Reach = WorldReach(Count, Kept, 0, INDEX_NONE, true);
			if (!Reach.Contains(false))
			{
				Dropped[Index] = true;
				Degree[Route.A]--;
				Degree[Route.B]--;
			}
		}

		// 4. The start is the westernmost zone; danger grows with hops from it.
		int32 Start = 0;
		for (int32 Index = 1; Index < Count; ++Index)
		{
			if (Points[Index].X < Points[Start].X)
			{
				Start = Index;
			}
		}
		OutWorld.Start = Start;
		for (int32 Index = 0; Index < Candidates.Num(); ++Index)
		{
			if (!Dropped[Index])
			{
				OutWorld.Routes.Add(Candidates[Index]);
			}
		}
		TArray<int32> Hops;
		Hops.Init(-1, Count);
		Hops[Start] = 0;
		TArray<int32> Frontier = { Start };
		for (int32 Cursor = 0; Cursor < Frontier.Num(); ++Cursor)
		{
			const int32 Zone = Frontier[Cursor];
			for (const FSimWorldRoute& Route : OutWorld.Routes)
			{
				if (Route.Touches(Zone) && Hops[Route.Other(Zone)] < 0)
				{
					Hops[Route.Other(Zone)] = Hops[Zone] + 1;
					Frontier.Add(Route.Other(Zone));
				}
			}
		}

		// 5. Kinds (weighted, capped), names, seeds.
		TMap<FName, int32> KindCount;
		TMap<FName, TArray<FString>> NamesLeft;
		for (const FSimZoneKindDef& Kind : Rules.Kinds)
		{
			NamesLeft.Add(Kind.Id, Kind.Names);
		}
		const auto PickKind = [&](bool bStartZone) -> const FSimZoneKindDef*
		{
			int32 Total = 0;
			for (const FSimZoneKindDef& Kind : Rules.Kinds)
			{
				const int32* Used = KindCount.Find(Kind.Id);
				const bool bOpen = !Kind.bSecretOnly && (!bStartZone || Kind.bStart) && (Kind.Max <= 0 || !Used || *Used < Kind.Max);
				Total += bOpen ? FMath::Max(0, Kind.Weight) : 0;
			}
			if (Total <= 0)
			{
				return nullptr;
			}
			int32 Roll = Rng.RangeInclusive(1, Total);
			for (const FSimZoneKindDef& Kind : Rules.Kinds)
			{
				const int32* Used = KindCount.Find(Kind.Id);
				const bool bOpen = !Kind.bSecretOnly && (!bStartZone || Kind.bStart) && (Kind.Max <= 0 || !Used || *Used < Kind.Max);
				Roll -= bOpen ? FMath::Max(0, Kind.Weight) : 0;
				if (bOpen && Roll <= 0)
				{
					return &Kind;
				}
			}
			return nullptr;
		};
		const auto TakeName = [&](const FSimZoneKindDef& Kind, int32 Number) -> FString
		{
			TArray<FString>& Left = NamesLeft.FindOrAdd(Kind.Id);
			if (Left.Num() == 0)
			{
				return FString::Printf(TEXT("%s %d"), *Kind.Id.ToString(), Number);
			}
			const int32 Pick = Rng.RangeInclusive(0, Left.Num() - 1);
			const FString Name = Left[Pick];
			Left.RemoveAt(Pick);
			return Name;
		};
		const auto MakeZone = [&](int32 Index, const FSimZoneKindDef& Kind, const FSimWorldPoint& Position, int32 Danger)
		{
			FSimWorldZone Zone;
			Zone.Index = Index;
			Zone.Kind = Kind.Id;
			Zone.Name = TakeName(Kind, Index + 1);
			Zone.Position = Position;
			Zone.Danger = Danger;
			Zone.Seed = Seed * 7919 + static_cast<uint64>(Index) * 104729 + 17;
			Zone.AreaTemplate = Kind.AreaTemplate;
			Zone.bSettlement = Kind.bSettlement;
			KindCount.FindOrAdd(Kind.Id)++;
			return Zone;
		};
		// The start first, so it always gets a start kind.
		OutWorld.Zones.SetNum(Count);
		for (int32 Pass = 0; Pass < 2; ++Pass)
		{
			for (int32 Index = 0; Index < Count; ++Index)
			{
				if ((Pass == 0) != (Index == Start))
				{
					continue;
				}
				const FSimZoneKindDef* Kind = PickKind(Index == Start);
				if (!Kind)
				{
					OutErrors.Add(TEXT("World: the kinds' caps leave no kind for a zone; raise some 'max' values"));
					return false;
				}
				const int32 HopCount = FMath::Max(0, Hops[Index]);
				const int32 Danger = Rules.DangerByHops.Num() > 0 ? Rules.DangerByHops[FMath::Min(HopCount, Rules.DangerByHops.Num() - 1)] : 1;
				OutWorld.Zones[Index] = MakeZone(Index, *Kind, Points[Index], Danger);
			}
		}

		// 6. Route kinds by what they join: roads between settlements, trails off them, wild crossings elsewhere.
		const auto IsCivil = [&](int32 Zone)
		{
			const FString Kind = OutWorld.Zones[Zone].Kind.ToString();
			return OutWorld.Zones[Zone].bSettlement || Kind == TEXT("camp") || Kind == TEXT("shrine");
		};
		for (FSimWorldRoute& Route : OutWorld.Routes)
		{
			const bool bA = IsCivil(Route.A);
			const bool bB = IsCivil(Route.B);
			const int32 Danger = FMath::Max(OutWorld.Zones[Route.A].Danger, OutWorld.Zones[Route.B].Danger);
			Route.Kind = bA && bB ? ESimRouteKind::Road : ((bA || bB || Danger <= 1) ? ESimRouteKind::Trail : ESimRouteKind::Wild);
			Route.Hours = Route.Length / FMath::Max(1.0, Rules.Routes[static_cast<int32>(Route.Kind)].Speed);
			WorldBendRoute(Route, Points[Route.A], Points[Route.B], Rng);
		}

		// 7. Secret zones behind hidden entrances in host zones' areas.
		TArray<int32> Hosts;
		for (const FSimWorldZone& Zone : OutWorld.Zones)
		{
			const FSimZoneKindDef* Kind = Rules.FindKind(Zone.Kind);
			if (Kind && Kind->Hosts.Num() > 0 && Kind->Features.Num() > 0)
			{
				Hosts.Add(Zone.Index);
			}
		}
		WorldShuffle(Hosts, Rng);
		int32 Placed = 0;
		for (int32 HostSlot = 0; Placed < Rules.Secrets && HostSlot < Hosts.Num(); ++HostSlot)
		{
			const FSimWorldZone Host = OutWorld.Zones[Hosts[HostSlot]];
			const FSimZoneKindDef* HostKind = Rules.FindKind(Host.Kind);
			// Kinds this host can hide that are still under their cap.
			TArray<const FSimZoneKindDef*> Open;
			for (const FName Id : HostKind->Hosts)
			{
				const FSimZoneKindDef* Candidate = Rules.FindKind(Id);
				const int32* Used = Candidate ? KindCount.Find(Id) : nullptr;
				if (Candidate && (Candidate->Max <= 0 || !Used || *Used < Candidate->Max))
				{
					Open.Add(Candidate);
				}
			}
			if (Open.Num() == 0)
			{
				continue;
			}
			const FSimZoneKindDef* Kind = Open[Rng.RangeInclusive(0, Open.Num() - 1)];
			Placed++;
			// Beside the host, on the side with the most room.
			FSimWorldPoint Best = Host.Position;
			double BestRoom = -1.0;
			const double Offsets[8][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 }, { 0.7, 0.7 }, { -0.7, 0.7 }, { 0.7, -0.7 }, { -0.7, -0.7 } };
			for (const auto& Offset : Offsets)
			{
				FSimWorldPoint Spot;
				Spot.X = FMath::Clamp(Host.Position.X + Offset[0] * 62.0, 10.0, Rules.Width - 10.0);
				Spot.Y = FMath::Clamp(Host.Position.Y + Offset[1] * 62.0, 10.0, Rules.Height - 10.0);
				double Room = 1e18;
				for (const FSimWorldZone& Other : OutWorld.Zones)
				{
					if (Other.Index != Host.Index)
					{
						Room = FMath::Min(Room, WorldDistSq(Spot, Other.Position));
					}
				}
				if (Room > BestRoom)
				{
					BestRoom = Room;
					Best = Spot;
				}
			}
			const int32 Index = OutWorld.Zones.Num();
			FSimWorldZone Zone = MakeZone(Index, *Kind, Best, FMath::Min(Host.Danger + 1, 3));
			Zone.bSecret = true;
			Zone.Host = Host.Index;
			Zone.Entrance = HostKind->Features[Rng.RangeInclusive(0, HostKind->Features.Num() - 1)];
			Zone.EntranceDC = 12 + 2 * Host.Danger;
			OutWorld.Zones.Add(Zone);
			FSimWorldRoute Route;
			Route.A = Host.Index;
			Route.B = Index;
			Route.Kind = ESimRouteKind::Secret;
			Route.Length = FMath::Sqrt(WorldDistSq(Host.Position, Best));
			Route.Hours = Route.Length / FMath::Max(1.0, Rules.Routes[static_cast<int32>(ESimRouteKind::Secret)].Speed);
			WorldBendRoute(Route, Host.Position, Best, Rng);
			OutWorld.Routes.Add(Route);
		}
		// Cities' districts, on their own stream: each round its city, away from the city's roads, through a gate.
		FSimRng DistrictRng(Seed, WorldDistrictStream);
		const int32 Before = OutWorld.Zones.Num();
		for (int32 CityIndex = 0; CityIndex < Before; ++CityIndex)
		{
			const FSimWorldZone City = OutWorld.Zones[CityIndex];
			const FSimZoneKindDef* CityKind = Rules.FindKind(City.Kind);
			const FSimZoneKindDef* DistrictKind = CityKind ? Rules.FindKind(CityKind->DistrictKind) : nullptr;
			if (City.bSecret || !DistrictKind || CityKind->DistrictsMax <= 0)
			{
				continue;
			}
			OutWorld.Zones[CityIndex].City = CityIndex;
			TArray<double> Taken;
			for (const int32 RouteIndex : OutWorld.RoutesOf(CityIndex))
			{
				const FSimWorldPoint& Other = OutWorld.Zones[OutWorld.Routes[RouteIndex].Other(CityIndex)].Position;
				Taken.Add(FMath::Atan2(Other.Y - City.Position.Y, Other.X - City.Position.X));
			}
			TArray<FString> Names = DistrictKind->Names;
			const int32 DistrictCount = DistrictRng.RangeInclusive(CityKind->DistrictsMin, CityKind->DistrictsMax);
			for (int32 District = 0; District < DistrictCount; ++District)
			{
				// The way round the city furthest from its roads and the districts so far.
				double BestAngle = 0.0;
				double BestGap = -1.0;
				for (int32 Step = 0; Step < 24; ++Step)
				{
					const double Angle = Step * UE_DOUBLE_PI / 12.0 + DistrictRng.RangeInclusive(-50, 50) / 1000.0;
					double Gap = UE_DOUBLE_PI;
					for (const double Other : Taken)
					{
						const double Diff = FMath::Abs(FMath::Fmod(Angle - Other + 3.0 * UE_DOUBLE_PI, 2.0 * UE_DOUBLE_PI) - UE_DOUBLE_PI);
						Gap = FMath::Min(Gap, Diff);
					}
					if (Gap > BestGap)
					{
						BestGap = Gap;
						BestAngle = Angle;
					}
				}
				Taken.Add(BestAngle);
				const double Reach = Rules.MinSpacing * 0.45;
				FSimWorldZone Zone;
				Zone.Index = OutWorld.Zones.Num();
				Zone.Kind = DistrictKind->Id;
				FString Part = FString::Printf(TEXT("district %d"), District + 1);
				if (Names.Num() > 0)
				{
					const int32 Pick = DistrictRng.RangeInclusive(0, Names.Num() - 1);
					Part = Names[Pick];
					Names.RemoveAt(Pick);
				}
				Zone.Name = FString::Printf(TEXT("%s, %s"), *Part, *City.Name);
				Zone.Position.X = FMath::Clamp(City.Position.X + FMath::Cos(BestAngle) * Reach, 0.0, Rules.Width);
				Zone.Position.Y = FMath::Clamp(City.Position.Y + FMath::Sin(BestAngle) * Reach, 0.0, Rules.Height);
				Zone.Danger = City.Danger;
				Zone.Seed = Seed * 7919 + static_cast<uint64>(Zone.Index) * 104729 + 17;
				Zone.AreaTemplate = DistrictKind->AreaTemplate;
				Zone.bSettlement = DistrictKind->bSettlement;
				Zone.City = CityIndex;
				OutWorld.Zones.Add(Zone);
				FSimWorldRoute Route;
				Route.A = CityIndex;
				Route.B = Zone.Index;
				Route.Kind = ESimRouteKind::Gate;
				Route.Length = FMath::Sqrt(WorldDistSq(City.Position, Zone.Position));
				Route.Hours = Route.Length / FMath::Max(1.0, Rules.Routes[static_cast<int32>(ESimRouteKind::Gate)].Speed);
				Route.Points = { City.Position, Zone.Position };
				OutWorld.Routes.Add(Route);
			}
		}
		// Sizes, on their own stream so the rest of the world comes out as it always did.
		FSimRng SizeRng(Seed, WorldSizeStream);
		for (FSimWorldZone& Zone : OutWorld.Zones)
		{
			const FSimZoneKindDef* Kind = Rules.FindKind(Zone.Kind);
			int32 Total = 0;
			for (int32 Index = 0; Kind && Index < static_cast<int32>(ESimZoneSize::Count); ++Index)
			{
				Total += Kind->SizeWeights[Index];
			}
			if (!Kind || Total <= 0)
			{
				continue;
			}
			int32 Roll = SizeRng.RangeInclusive(1, Total);
			for (int32 Index = 0; Index < static_cast<int32>(ESimZoneSize::Count); ++Index)
			{
				Roll -= Kind->SizeWeights[Index];
				if (Roll <= 0)
				{
					Zone.Size = static_cast<ESimZoneSize>(Index);
					break;
				}
			}
		}
		return Validate(OutWorld, OutErrors);
	}

	bool Validate(const FSimWorld& World, TArray<FString>& OutErrors)
	{
		const int32 StartErrors = OutErrors.Num();
		if (!World.Zones.IsValidIndex(World.Start) || World.Zones[World.Start].bSecret)
		{
			OutErrors.Add(TEXT("World: the start isn't a surface zone"));
			return false;
		}
		const TArray<bool> Reach = WorldReach(World.Zones.Num(), World.Routes, World.Start, INDEX_NONE, false);
		for (const FSimWorldZone& Zone : World.Zones)
		{
			if (!Zone.bSecret && !Reach[Zone.Index])
			{
				OutErrors.Add(FString::Printf(TEXT("World: %s can't be reached from the start"), *Zone.Name));
			}
			if (Zone.bSecret)
			{
				int32 Links = 0;
				for (const FSimWorldRoute& Route : World.Routes)
				{
					if (Route.Touches(Zone.Index))
					{
						Links += Route.Kind == ESimRouteKind::Secret && Route.Other(Zone.Index) == Zone.Host ? 1 : 100;
					}
				}
				if (!World.Zones.IsValidIndex(Zone.Host) || World.Zones[Zone.Host].bSecret || Links != 1)
				{
					OutErrors.Add(FString::Printf(TEXT("World: secret zone %s needs exactly one secret route, to a surface host"), *Zone.Name));
				}
			}
		}
		return OutErrors.Num() == StartErrors;
	}

	// ---- What the party knows ----

	FSimWorldKnowledge StartKnowledge(const FSimWorld& World)
	{
		FSimWorldKnowledge Knowledge;
		Knowledge.Zones.Init(ESimZoneKnowledge::Hidden, World.Zones.Num());
		Knowledge.Routes.Init(false, World.Routes.Num());
		Visit(World, Knowledge, World.Start);
		return Knowledge;
	}

	void Visit(const FSimWorld& World, FSimWorldKnowledge& Knowledge, int32 Zone)
	{
		if (!Knowledge.Zones.IsValidIndex(Zone))
		{
			return;
		}
		Knowledge.Zones[Zone] = ESimZoneKnowledge::Visited;
		for (const int32 RouteIndex : World.RoutesOf(Zone))
		{
			const FSimWorldRoute& Route = World.Routes[RouteIndex];
			const int32 Other = Route.Other(Zone);
			// A secret entrance stays off the map until it's found in the area.
			if (Route.Kind == ESimRouteKind::Secret && !Knowledge.IsKnown(Other) && World.Zones[Other].bSecret)
			{
				continue;
			}
			Knowledge.Routes[RouteIndex] = true;
			if (Knowledge.Zones[Other] == ESimZoneKnowledge::Hidden)
			{
				Knowledge.Zones[Other] = ESimZoneKnowledge::Seen;
			}
		}
	}

	bool Discover(const FSimWorld& World, FSimWorldKnowledge& Knowledge, int32 SecretZone)
	{
		if (!World.Zones.IsValidIndex(SecretZone) || !World.Zones[SecretZone].bSecret)
		{
			return false;
		}
		if (Knowledge.Zones[SecretZone] == ESimZoneKnowledge::Hidden)
		{
			Knowledge.Zones[SecretZone] = ESimZoneKnowledge::Seen;
		}
		const int32 Route = World.FindRoute(SecretZone, World.Zones[SecretZone].Host);
		if (Knowledge.Routes.IsValidIndex(Route))
		{
			Knowledge.Routes[Route] = true;
		}
		return true;
	}

	bool Reveal(const FSimWorld& World, FSimWorldKnowledge& Knowledge, int32 Zone)
	{
		if (!World.Zones.IsValidIndex(Zone) || World.Zones[Zone].bSecret || Knowledge.IsKnown(Zone))
		{
			return false;
		}
		int32 Best = INDEX_NONE;
		for (const int32 RouteIndex : World.RoutesOf(Zone))
		{
			const int32 Other = World.Routes[RouteIndex].Other(Zone);
			if (Knowledge.IsKnown(Other) && (Best == INDEX_NONE || (Knowledge.IsVisited(Other) && !Knowledge.IsVisited(World.Routes[Best].Other(Zone)))))
			{
				Best = RouteIndex;
			}
		}
		if (Best == INDEX_NONE)
		{
			return false;
		}
		Knowledge.Zones[Zone] = ESimZoneKnowledge::Seen;
		Knowledge.Routes[Best] = true;
		return true;
	}

	int32 RevealRumor(const FSimWorld& World, FSimWorldKnowledge& Knowledge, FSimRng& Rng)
	{
		TArray<int32> Candidates;
		for (const FSimWorldZone& Zone : World.Zones)
		{
			if (Zone.bSecret || Knowledge.IsKnown(Zone.Index))
			{
				continue;
			}
			for (const int32 Next : World.RoutesOf(Zone.Index))
			{
				if (Knowledge.IsKnown(World.Routes[Next].Other(Zone.Index)))
				{
					Candidates.Add(Zone.Index);
					break;
				}
			}
		}
		if (Candidates.Num() == 0)
		{
			return INDEX_NONE;
		}
		const int32 Pick = Candidates[Rng.RangeInclusive(0, Candidates.Num() - 1)];
		return Reveal(World, Knowledge, Pick) ? Pick : INDEX_NONE;
	}

	TArray<int32> FindPath(const FSimWorld& World, const FSimWorldKnowledge& Knowledge, int32 From, int32 To)
	{
		TArray<int32> Path;
		if (!Knowledge.IsVisited(From) || !Knowledge.IsKnown(To))
		{
			return Path;
		}
		const int32 Count = World.Zones.Num();
		TArray<double> Best;
		Best.Init(1e18, Count);
		TArray<int32> Prev;
		Prev.Init(INDEX_NONE, Count);
		TArray<bool> Done;
		Done.Init(false, Count);
		Best[From] = 0.0;
		for (int32 Step = 0; Step < Count; ++Step)
		{
			int32 Zone = INDEX_NONE;
			for (int32 Index = 0; Index < Count; ++Index)
			{
				if (!Done[Index] && Best[Index] < 1e17 && (Zone == INDEX_NONE || Best[Index] < Best[Zone]))
				{
					Zone = Index;
				}
			}
			if (Zone == INDEX_NONE || Zone == To)
			{
				break;
			}
			Done[Zone] = true;
			for (const int32 RouteIndex : World.RoutesOf(Zone))
			{
				if (!Knowledge.IsRouteKnown(RouteIndex))
				{
					continue;
				}
				const FSimWorldRoute& Route = World.Routes[RouteIndex];
				const int32 Other = Route.Other(Zone);
				if (Knowledge.IsKnown(Other) && Best[Zone] + Route.Hours < Best[Other])
				{
					Best[Other] = Best[Zone] + Route.Hours;
					Prev[Other] = Zone;
				}
			}
		}
		if (Best[To] >= 1e17)
		{
			return Path;
		}
		for (int32 Zone = To; Zone != INDEX_NONE; Zone = Prev[Zone])
		{
			Path.Insert(Zone, 0);
		}
		return Path;
	}

	// ---- Travel ----

	FSimTravelPlan PlanTravel(const FSimWorld& World, const FSimWorldKnowledge& Knowledge, int32 From, int32 To)
	{
		FSimTravelPlan Plan;
		Plan.Path = FindPath(World, Knowledge, From, To);
		if (Plan.Path.Num() == 0)
		{
			Plan.Error = !Knowledge.IsVisited(From) ? TEXT("Travel starts from a visited zone")
				: (!Knowledge.IsKnown(To) ? TEXT("That zone isn't on the party's map") : TEXT("No known route leads there"));
		}
		return Plan;
	}

	FSimTravelResult ContinueTravel(const FSimWorldRules& Rules, const FSimWorld& World, FSimWorldKnowledge& Knowledge,
		FSimWorldClock& Clock, FSimTravelPlan& Plan, FSimRng& Rng, bool bStopAtHostile, int32 DangerBonus)
	{
		FSimTravelResult Result;
		if (Plan.Path.Num() == 0)
		{
			Result.Error = Plan.Error.IsEmpty() ? FString(TEXT("No trip planned")) : Plan.Error;
			return Result;
		}
		const double DayEnd = static_cast<double>(Rules.DayStartHour + Rules.HoursPerDay);
		const auto AddEvent = [&](ESimTravelEventKind Kind, int32 From, int32 Route, double Along) -> FSimTravelEvent&
		{
			FSimTravelEvent Event;
			Event.Kind = Kind;
			Event.Day = Clock.Day;
			Event.Hour = Clock.Hour;
			Event.From = From;
			Event.Route = Route;
			Event.Along = Along;
			return Result.Events.Add_GetRef(Event);
		};
		if (Plan.Leg == 0 && Plan.LegHoursDone <= 0.0)
		{
			AddEvent(ESimTravelEventKind::Depart, Plan.Path[0], World.FindRoute(Plan.Path[0], Plan.Path.Num() > 1 ? Plan.Path[1] : Plan.Path[0]), 0.0);
		}
		while (!Plan.IsDone())
		{
			const int32 From = Plan.Path[Plan.Leg];
			const int32 To = Plan.Path[Plan.Leg + 1];
			const int32 RouteIndex = World.FindRoute(From, To);
			if (RouteIndex == INDEX_NONE)
			{
				Result.Error = TEXT("The plan's path has no route between two of its zones");
				return Result;
			}
			const FSimWorldRoute& Route = World.Routes[RouteIndex];
			const FSimRouteKindDef& Def = Rules.Routes[static_cast<int32>(Route.Kind)];
			// The more dangerous end of the leg, with the campaign's progress on top.
			const int32 Danger = FMath::Clamp(FMath::Max(World.Zones[From].Danger, World.Zones[To].Danger) + DangerBonus, 1, FMath::Max(1, Rules.MaxDanger));
			while (Plan.LegHoursDone < Route.Hours - 1e-9)
			{
				const double Along = Route.Hours > 0.0 ? Plan.LegHoursDone / Route.Hours : 1.0;
				if (Clock.Hour >= DayEnd - 1e-9 || Clock.Hour < Rules.DayStartHour - 1e-9)
				{
					// Night falls: camp on the road (a long rest), maybe ambushed.
					AddEvent(ESimTravelEventKind::Camp, From, RouteIndex, Along);
					Result.Camps++;
					const bool bAmbush = Rng.RangeInclusive(1, 100) <= Rules.CampAmbushPercent;
					Clock.Day += Clock.Hour >= Rules.DayStartHour ? 1 : 0;
					Clock.Hour = Rules.DayStartHour;
					if (bAmbush)
					{
						FSimTravelEvent& Ambush = AddEvent(ESimTravelEventKind::CampAmbush, From, RouteIndex, Along);
						Ambush.Scenario = SimWorld::PickHostile(Rules, Danger, Rng);
						Result.Hostile++;
						if (bStopAtHostile)
						{
							Result.bStoppedForFight = true;
							return Result;
						}
					}
					continue;
				}
				const double Step = FMath::Min3(1.0, Route.Hours - Plan.LegHoursDone, DayEnd - Clock.Hour);
				Plan.LegHoursDone += Step;
				Clock.Hour += Step;
				Result.Hours += Step;
				const int32 Chance = FMath::RoundToInt(Def.EncounterPerHour * 100.0 * Step);
				if (Chance > 0 && Rng.RangeInclusive(1, 10000) <= Chance)
				{
					const double Here = Route.Hours > 0.0 ? Plan.LegHoursDone / Route.Hours : 1.0;
					if (Rng.RangeInclusive(1, 100) <= Def.HostilePercent)
					{
						FSimTravelEvent& Fight = AddEvent(ESimTravelEventKind::Hostile, From, RouteIndex, Here);
						Fight.Scenario = SimWorld::PickHostile(Rules, Danger, Rng);
						Result.Hostile++;
						if (bStopAtHostile)
						{
							Result.bStoppedForFight = true;
							return Result;
						}
					}
					else
					{
						FSimTravelEvent& Meet = AddEvent(ESimTravelEventKind::Friendly, From, RouteIndex, Here);
						Meet.Text = Rules.Friendly.Num() > 0 ? Rules.Friendly[Rng.RangeInclusive(0, Rules.Friendly.Num() - 1)] : FString(TEXT("travellers"));
						Result.Friendly++;
						if (Rng.RangeInclusive(1, 100) <= Rules.RumorPercent)
						{
							Meet.RevealedZone = RevealRumor(World, Knowledge, Rng);
						}
					}
				}
			}
			Visit(World, Knowledge, To);
			AddEvent(ESimTravelEventKind::Arrive, To, RouteIndex, 1.0);
			Plan.Leg++;
			Plan.LegHoursDone = 0.0;
		}
		Result.bArrived = true;
		return Result;
	}

	FSimTravelResult Travel(const FSimWorldRules& Rules, const FSimWorld& World, FSimWorldKnowledge& Knowledge,
		FSimWorldClock& Clock, int32 From, int32 To, FSimRng& Rng, int32 DangerBonus)
	{
		FSimTravelPlan Plan = PlanTravel(World, Knowledge, From, To);
		return ContinueTravel(Rules, World, Knowledge, Clock, Plan, Rng, false, DangerBonus);
	}

	// ---- Output ----

	FString Describe(const FSimWorld& World, const FSimWorldKnowledge* Knowledge)
	{
		FString Text = FString::Printf(TEXT("World seed %llu: %d zones, %d routes. Start: %s.\n\n"), World.Seed, World.Zones.Num(),
			World.Routes.Num(), *World.Zones[World.Start].Name);
		Text += TEXT("| # | Zone | Kind | Danger | Area | Party map | Routes |\n| --- | --- | --- | --- | --- | --- | --- |\n");
		for (const FSimWorldZone& Zone : World.Zones)
		{
			FString Links;
			for (const int32 RouteIndex : World.RoutesOf(Zone.Index))
			{
				const FSimWorldRoute& Route = World.Routes[RouteIndex];
				Links += FString::Printf(TEXT("%s%s %.1fh to %s%s"), Links.IsEmpty() ? TEXT("") : TEXT("; "), SimWorldEnums::ToString(Route.Kind),
					Route.Hours, *World.Zones[Route.Other(Zone.Index)].Name, Knowledge && !Knowledge->IsRouteKnown(RouteIndex) ? TEXT(" (unknown)") : TEXT(""));
			}
			const FString Secret = Zone.bSecret
				? FString::Printf(TEXT(" (secret: entrance %s in %s, %s DC %d)"), *Zone.Entrance.Text, *World.Zones[Zone.Host].Name,
					Zone.Entrance.Skills.Num() > 0 ? *Zone.Entrance.Skills[0].ToString() : TEXT("?"), Zone.EntranceDC)
				: FString();
			Text += FString::Printf(TEXT("| %d | %s%s | %s | %d | %s | %s | %s |\n"), Zone.Index, *Zone.Name, *Secret, *Zone.Kind.ToString(), Zone.Danger,
				Zone.AreaTemplate.IsNone() ? TEXT("(not yet)") : *Zone.AreaTemplate.ToString(),
				Knowledge ? SimWorldEnums::ToString(Knowledge->Zones[Zone.Index]) : TEXT("-"), *Links);
		}
		return Text;
	}

	FString ToSvg(const FSimWorld& World, const FSimWorldKnowledge* Knowledge, const TArray<int32>& Path)
	{
		double Width = 0.0;
		double Height = 0.0;
		for (const FSimWorldZone& Zone : World.Zones)
		{
			Width = FMath::Max(Width, Zone.Position.X + 60.0);
			Height = FMath::Max(Height, Zone.Position.Y + 60.0);
		}
		Width = FMath::Max(Width, 1000.0);
		Height = FMath::Max(Height, 700.0);
		FString Svg = FString::Printf(TEXT("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 %.0f %.0f' width='%.0f' height='%.0f' font-family='Georgia, serif'>\n"),
			Width, Height + 40.0, Width, Height + 40.0);
		Svg += FString::Printf(TEXT("<rect width='%.0f' height='%.0f' fill='#efe4c8'/>\n"), Width, Height + 40.0);
		const auto PointsText = [](const FSimWorldRoute& Route)
		{
			FString Out;
			for (const FSimWorldPoint& Point : Route.Points)
			{
				Out += FString::Printf(TEXT("%.1f,%.1f "), Point.X, Point.Y);
			}
			return Out;
		};
		for (int32 Index = 0; Index < World.Routes.Num(); ++Index)
		{
			const FSimWorldRoute& Route = World.Routes[Index];
			if (Knowledge && !Knowledge->IsRouteKnown(Index))
			{
				continue;
			}
			const TCHAR* Style = TEXT("stroke='#7a5230' stroke-width='4'");
			switch (Route.Kind)
			{
			case ESimRouteKind::Trail: Style = TEXT("stroke='#8a7a5a' stroke-width='2.5' stroke-dasharray='9,5'"); break;
			case ESimRouteKind::Wild: Style = TEXT("stroke='#6b8e5a' stroke-width='2' stroke-dasharray='2,6'"); break;
			case ESimRouteKind::Secret: Style = TEXT("stroke='#a02020' stroke-width='2' stroke-dasharray='4,4'"); break;
			default: break;
			}
			Svg += FString::Printf(TEXT("<polyline points='%s' fill='none' stroke-linecap='round' %s/>\n"), *PointsText(Route), Style);
		}
		for (int32 Step = 0; Step + 1 < Path.Num(); ++Step)
		{
			const int32 RouteIndex = World.FindRoute(Path[Step], Path[Step + 1]);
			if (RouteIndex != INDEX_NONE)
			{
				Svg += FString::Printf(TEXT("<polyline points='%s' fill='none' stroke='#e0a800' stroke-width='7' stroke-opacity='0.75' stroke-linecap='round'/>\n"),
					*PointsText(World.Routes[RouteIndex]));
			}
		}
		for (const FSimWorldZone& Zone : World.Zones)
		{
			const ESimZoneKnowledge Known = Knowledge ? Knowledge->Zones[Zone.Index] : ESimZoneKnowledge::Visited;
			if (Known == ESimZoneKnowledge::Hidden)
			{
				continue;
			}
			const bool bSeen = Known == ESimZoneKnowledge::Seen;
			const double Radius = Zone.bSettlement ? 15.0 : 11.0;
			Svg += FString::Printf(TEXT("<circle cx='%.1f' cy='%.1f' r='%.0f' fill='%s' fill-opacity='%s' stroke='%s' stroke-width='%s'/>\n"),
				Zone.Position.X, Zone.Position.Y, Radius, WorldKindColor(Zone.Kind), bSeen ? TEXT("0.35") : TEXT("1"),
				Zone.Index == World.Start ? TEXT("#e0a800") : TEXT("#2a2a2a"), Zone.Index == World.Start ? TEXT("4") : TEXT("1.5"));
			if (bSeen)
			{
				Svg += FString::Printf(TEXT("<text x='%.1f' y='%.1f' font-size='13' text-anchor='middle' fill='#2a2a2a'>?</text>\n"), Zone.Position.X, Zone.Position.Y + 4.5);
			}
			const FString Label = FString::Printf(TEXT("%s%s (%s%s)"), *WorldXml(Zone.Name), Zone.bSecret ? TEXT(" *") : TEXT(""), *Zone.Kind.ToString(),
				bSeen ? TEXT("") : *FString::Printf(TEXT(", danger %d"), Zone.Danger));
			// Kept inside the map; secret zones sit close to their host, so their label goes above.
			const double HalfWidth = Label.Len() * 3.4;
			const double LabelX = FMath::Clamp(Zone.Position.X, HalfWidth + 4.0, Width - HalfWidth - 4.0);
			const double LabelY = Zone.bSecret ? Zone.Position.Y - Radius - 6.0 : Zone.Position.Y + Radius + 15.0;
			Svg += FString::Printf(TEXT("<text x='%.1f' y='%.1f' font-size='13' text-anchor='middle' fill='#2a2a2a'%s>%s</text>\n"),
				LabelX, LabelY, bSeen ? TEXT(" font-style='italic' fill-opacity='0.7'") : TEXT(""), *Label);
		}
		// Legend (ASCII only: UE saves non-ANSI text as UTF-16).
		const double LY = Height + 22.0;
		Svg += FString::Printf(TEXT("<g font-size='13' fill='#2a2a2a'>"
			"<line x1='16' y1='%.0f' x2='46' y2='%.0f' stroke='#7a5230' stroke-width='4'/><text x='52' y='%.0f'>road</text>"
			"<line x1='100' y1='%.0f' x2='130' y2='%.0f' stroke='#8a7a5a' stroke-width='2.5' stroke-dasharray='9,5'/><text x='136' y='%.0f'>trail</text>"
			"<line x1='184' y1='%.0f' x2='214' y2='%.0f' stroke='#6b8e5a' stroke-width='2' stroke-dasharray='2,6' stroke-linecap='round'/><text x='220' y='%.0f'>wild crossing</text>"
			"<line x1='320' y1='%.0f' x2='350' y2='%.0f' stroke='#a02020' stroke-width='2' stroke-dasharray='4,4'/><text x='356' y='%.0f'>secret entrance (* zone)</text>"
			"<line x1='530' y1='%.0f' x2='560' y2='%.0f' stroke='#e0a800' stroke-width='7' stroke-opacity='0.75'/><text x='566' y='%.0f'>last trip</text>"
			"<circle cx='640' cy='%.0f' r='8' fill='none' stroke='#e0a800' stroke-width='4'/><text x='654' y='%.0f'>start</text>"
			"<circle cx='710' cy='%.0f' r='8' fill='#888' fill-opacity='0.35' stroke='#2a2a2a'/><text x='724' y='%.0f'>? seen, not visited</text></g>\n"),
			LY - 4, LY - 4, LY, LY - 4, LY - 4, LY, LY - 4, LY - 4, LY, LY - 4, LY - 4, LY, LY - 4, LY - 4, LY, LY - 4, LY, LY - 4, LY);
		Svg += TEXT("</svg>\n");
		return Svg;
	}
}
