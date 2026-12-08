// Adventuring - editor-only harness for the campaign generator.

#include "CampaignGenCommandlet.h"
#include "AdventuringHarnessLog.h"
#include "Algo/Count.h"
#include "HAL/FileManager.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "SimArea.h"
#include "SimCampaign.h"
#include "SimChecks.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimNpc.h"
#include "SimSaga.h"
#include "SimStory.h"
#include "SimWorld.h"
#include "SimWorldCampaign.h"

namespace
{
	/** Shannon entropy of a count table, normalised to 0..1 by the number of distinct values seen (1 when all are equally common). */
	template <typename KeyType>
	double GenEntropy(const TMap<KeyType, int32>& Counts, int32& OutDistinct)
	{
		int32 Total = 0;
		for (const TPair<KeyType, int32>& Each : Counts)
		{
			Total += Each.Value;
		}
		OutDistinct = Counts.Num();
		if (Total == 0 || Counts.Num() < 2)
		{
			return 0.0;
		}
		double H = 0.0;
		for (const TPair<KeyType, int32>& Each : Counts)
		{
			const double P = static_cast<double>(Each.Value) / Total;
			H -= P > 0.0 ? P * FMath::Log2(P) : 0.0;
		}
		return H / FMath::Log2(static_cast<double>(Counts.Num()));
	}

	double GenPercentile(TArray<double> Values, double P)
	{
		if (Values.Num() == 0)
		{
			return 0.0;
		}
		Values.Sort();
		return Values[FMath::Clamp(FMath::FloorToInt(P * (Values.Num() - 1) + 0.5), 0, Values.Num() - 1)];
	}

	const TCHAR* GenToneBand(int32 Value)
	{
		return Value <= -2 ? TEXT("low") : Value >= 2 ? TEXT("high") : TEXT("mid");
	}
}

UCampaignGenCommandlet::UCampaignGenCommandlet()
{
	IsClient = false;
	IsServer = false;
	IsEditor = true;
	LogToConsole = true;
	ShowErrorCount = true;
}

int32 UCampaignGenCommandlet::Main(const FString& Params)
{
	int32 Count = 200;
	uint64 FirstSeed = 1;
	int32 Days = 80;
	FString SpineText;
	const bool bValidateOnly = FParse::Param(*Params, TEXT("Validate"));
	const bool bLedger = FParse::Param(*Params, TEXT("Ledger"));
	const bool bNoHooks = FParse::Param(*Params, TEXT("NoHooks"));
	FParse::Value(*Params, TEXT("Count="), Count);
	FParse::Value(*Params, TEXT("Seed="), FirstSeed);
	FParse::Value(*Params, TEXT("Days="), Days);
	FParse::Value(*Params, TEXT("Spine="), SpineText);
	Count = FMath::Max(1, Count);

	// Load everything a campaign needs, and a party for the pacing sim (one hero of each class).
	TArray<FString> Errors;
	const FString Dir = FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData"));
	FSimContent Content;
	FSimUtilityContent Utility;
	FSimWorldRules WorldRules;
	FSimAreaRules AreaRules;
	FSimNpcRules NpcRules;
	FSimSagaLibrary Library;
	FSimContentLoader::LoadFromDirectory(Dir, Content, Errors);
	FSimUtilityContent::LoadFromDirectory(Dir, Utility, Errors);
	FSimWorldRules::LoadFromDirectory(Dir, WorldRules, Errors);
	FSimAreaRules::LoadFromDirectory(Dir, AreaRules, Errors);
	FSimNpcRules::LoadFromDirectory(Dir, NpcRules, Errors);
	FSimSagaLibrary::LoadFromDirectory(Dir, Library, Errors);
	// -Extra=<file>: a draft library file to check alongside SimData (content writers validate before moving it into SimData/Tropes).
	FString Extra;
	if (FParse::Value(*Params, TEXT("Extra="), Extra) && !Extra.IsEmpty())
	{
		FString ExtraJson;
		if (FFileHelper::LoadFileToString(ExtraJson, *Extra))
		{
			FSimSagaLibrary::LoadFromString(ExtraJson, Library, Errors, FPaths::GetCleanFilename(Extra));
		}
		else
		{
			Errors.Add(FString::Printf(TEXT("Could not read %s"), *Extra));
		}
	}
	if (Errors.Num() == 0)
	{
		Library.Validate(NpcRules, WorldRules, Errors);
	}
	FSimCampaignRules PartyRules;
	FSimPartyState Party;
	TArray<FSimHeroSheet> Sheets;
	const TArray<FName> Lineup = { FName(TEXT("guardian_warrior")), FName(TEXT("mender_cleric")), FName(TEXT("assassin_rogue")), FName(TEXT("evoker_magus")) };
	SimCampaign::CreateParty(Content, Lineup, 1, 1, 0, PartyRules, Party, Errors);
	SimChecks::GiveUtilityDecks(Content, Utility, Party, PartyRules);
	SimChecks::BuildSheets(Content, Utility, Party, 1, Sheets, Errors);
	if (Errors.Num() > 0)
	{
		for (const FString& Error : Errors)
		{
			UE_LOG(LogAdventuringHarness, Error, TEXT("%s"), *Error);
		}
		UE_LOG(LogAdventuringHarness, Error, TEXT("CampaignGen: %d library errors"), Errors.Num());
		return 1;
	}
	if (bValidateOnly)
	{
		UE_LOG(LogAdventuringHarness, Display, TEXT("CampaignGen: the library is valid: %d spines, %d tropes, %d situations, %d hooks"), Library.Spines.Num(),
			Library.Tropes.Num() - Library.NumSituations() - Library.NumHooks(), Library.NumSituations(), Library.NumHooks());
		return 0;
	}
	const FSimPartySenses Senses = SimArea::Senses(Utility, Sheets, Party);

	FSimSagaOptions Options;
	Options.Spine = SpineText.IsEmpty() ? NAME_None : FName(*SpineText);
	// -Ledger: one player's campaigns in a row, each generated against the ledger of the ones before.
	FSimSagaLedger Ledger;

	struct FGenRun
	{
		uint64 Seed = 0;
		bool bGenerated = false;
		TArray<FString> Errors;
		FSimSagaBible Bible;
		FSimSagaFeatures Features;
		FSimSagaPace Pace;
	};
	TArray<FGenRun> Runs;
	Runs.SetNum(Count);
	const double Started = FPlatformTime::Seconds();
	for (int32 Index = 0; Index < Count; ++Index)
	{
		FGenRun& Run = Runs[Index];
		Run.Seed = FirstSeed + Index;
		Options.Ledger = bLedger ? &Ledger : nullptr;
		// A party of four with different backgrounds, from the seed, for the personal hooks (-NoHooks: none).
		Options.Heroes.Reset();
		if (!bNoHooks)
		{
			struct FBackground { const TCHAR* Id; TArray<FName> Tags; };
			// The hero workstream's backgrounds and their hook tags (2026-12-05).
			static const TArray<FBackground> Backgrounds = {
				{ TEXT("soldier"), { TEXT("law"), TEXT("war") } }, { TEXT("acolyte"), { TEXT("faith"), TEXT("cult") } },
				{ TEXT("outlaw"), { TEXT("outlaw"), TEXT("law") } }, { TEXT("guild_child"), { TEXT("trade") } }, { TEXT("scholar"), { TEXT("lore") } },
				{ TEXT("hedge_witch"), { TEXT("wilds"), TEXT("faith") } }, { TEXT("courtier"), { TEXT("court"), TEXT("law") } }, { TEXT("hunter"), { TEXT("wilds") } } };
			FSimRng PartyRng(Run.Seed, 7300);
			TArray<int32> Order;
			for (int32 Each = 0; Each < Backgrounds.Num(); ++Each)
			{
				Order.Add(Each);
			}
			for (int32 Each = 0; Each < 4; ++Each)
			{
				const int32 Pick = PartyRng.RangeInclusive(Each, Order.Num() - 1);
				Order.Swap(Each, Pick);
				const FBackground& Background = Backgrounds[Order[Each]];
				Options.Heroes.Add({ FName(*FString::Printf(TEXT("hero_%d"), Each + 1)), FString::Printf(TEXT("Hero %d"), Each + 1), FName(Background.Id), Background.Tags });
			}
		}
		if (!SimSaga::Generate(Library, WorldRules, NpcRules, Run.Seed, Options, Run.Bible, Run.Errors))
		{
			continue;
		}
		Run.bGenerated = true;
		if (bLedger)
		{
			Ledger.Add(Run.Bible);
		}
		FSimNpcRules Applied;
		FSimStoryRules Story;
		SimSaga::Apply(Run.Bible, NpcRules, Applied, Story);
		SimSaga::Check(Run.Bible, Library, Applied, WorldRules, Run.Errors);
		SimSaga::CheckInWorld(Run.Bible, WorldRules, AreaRules, Applied, Story, Run.Errors);
		Run.Features = SimSaga::Features(Run.Bible, Library);

		// Pacing: an idle party (rests where it stands, ignores every front) until the primary doom or Days.
		FSimWorldCampaign Campaign;
		Campaign.StoryRules = Story;
		TArray<FString> StartErrors;
		if (Campaign.Start(WorldRules, AreaRules, Applied, Run.Seed, StartErrors))
		{
			Campaign.SetSenses(Senses);
			FSimPartyState PaceParty = Party;
			Run.Pace = SimSaga::Pace(Campaign, PaceParty, PartyRules, ESimSagaPolicy::Idle, Days, Run.Seed);
		}
		else
		{
			Run.Errors.Append(StartErrors);
		}
	}
	const double Elapsed = FPlatformTime::Seconds() - Started;

	// Validity.
	int32 Valid = 0;
	TArray<FString> Invalid;
	TMap<FString, int32> ErrorKinds;
	for (const FGenRun& Run : Runs)
	{
		if (Run.bGenerated && Run.Errors.Num() == 0)
		{
			++Valid;
			continue;
		}
		if (Invalid.Num() < 20)
		{
			Invalid.Add(FString::Printf(TEXT("seed %llu: %s"), Run.Seed, *FString::Join(Run.Errors, TEXT("; "))));
		}
		for (const FString& Error : Run.Errors)
		{
			FString Kind = Error;
			int32 Colon;
			if (Kind.FindLastChar(TEXT(':'), Colon))
			{
				Kind = Kind.Mid(Colon + 1).TrimStartAndEnd();
			}
			ErrorKinds.FindOrAdd(Kind.Left(80))++;
		}
	}

	// Distances: all pairs among generated bibles.
	TArray<int32> Made;
	for (int32 Index = 0; Index < Runs.Num(); ++Index)
	{
		if (Runs[Index].bGenerated)
		{
			Made.Add(Index);
		}
	}
	TArray<double> Distances;
	TArray<double> Nearest;
	int32 NearPairs = 0;
	int32 Identical = 0;
	TPair<int32, int32> Closest(INDEX_NONE, INDEX_NONE);
	double ClosestDistance = 2.0;
	const double NearThreshold = 0.2;
	Nearest.Init(2.0, Made.Num());
	for (int32 A = 0; A < Made.Num(); ++A)
	{
		for (int32 B = A + 1; B < Made.Num(); ++B)
		{
			const double D = SimSaga::Distance(Runs[Made[A]].Features, Runs[Made[B]].Features);
			Distances.Add(D);
			NearPairs += D < NearThreshold ? 1 : 0;
			Identical += D <= 0.0 ? 1 : 0;
			Nearest[A] = FMath::Min(Nearest[A], D);
			Nearest[B] = FMath::Min(Nearest[B], D);
			if (D < ClosestDistance)
			{
				ClosestDistance = D;
				Closest = TPair<int32, int32>(Made[A], Made[B]);
			}
		}
	}
	int32 WithNearTwin = 0;
	for (const double D : Nearest)
	{
		WithNearTwin += D < NearThreshold ? 1 : 0;
	}

	// Spread per dimension, coverage, the spine x tone grid, pacing.
	TMap<FName, int32> SpineCounts;
	TMap<FName, int32> PrimaryCounts;
	TMap<FName, int32> FamilyCounts;
	TMap<FName, int32> VillainCounts;
	TMap<FName, int32> TwistCounts;
	TMap<FName, int32> ScaleCounts;
	TMap<int32, int32> GrimCounts;
	TMap<int32, int32> WeirdCounts;
	TMap<int32, int32> FrontCounts;
	TMap<int32, int32> QuestCounts;
	TMap<FName, int32> TropeCounts;
	TMap<FName, int32> VariationCounts;
	TMap<FString, int32> Grid;
	TMap<FName, TArray<double>> DoomDaysBySpine;
	TArray<double> DoomDays;
	TArray<double> FirstPortentDays;
	TArray<double> DangerAdded;
	TArray<double> ClueRedundancy;
	TArray<double> FightShare;
	int32 NoDoom = 0;
	int32 SecondaryDooms = 0;
	int32 Secondaries = 0;
	for (const int32 Index : Made)
	{
		const FGenRun& Run = Runs[Index];
		const FSimSagaFeatures& F = Run.Features;
		SpineCounts.FindOrAdd(F.Spine)++;
		PrimaryCounts.FindOrAdd(F.Primary)++;
		FamilyCounts.FindOrAdd(F.PrimaryFamily)++;
		VillainCounts.FindOrAdd(F.VillainArchetype)++;
		TwistCounts.FindOrAdd(F.Twist)++;
		ScaleCounts.FindOrAdd(F.Scale)++;
		GrimCounts.FindOrAdd(F.Grim)++;
		WeirdCounts.FindOrAdd(F.Weird)++;
		FrontCounts.FindOrAdd(F.Fronts)++;
		QuestCounts.FindOrAdd(F.Quests)++;
		ClueRedundancy.Add(F.ClueRedundancy);
		FightShare.Add(F.FightShare);
		for (const FName& Trope : F.Tropes)
		{
			TropeCounts.FindOrAdd(Trope)++;
		}
		for (const FSimSagaPick& Pick : Run.Bible.Picks)
		{
			if (!Pick.Variation.IsNone())
			{
				VariationCounts.FindOrAdd(FName(*FString::Printf(TEXT("%s/%s"), *Pick.Trope.ToString(), *Pick.Variation.ToString())))++;
			}
		}
		Grid.FindOrAdd(FString::Printf(TEXT("%s|%s|%s"), *F.Spine.ToString(), GenToneBand(F.Grim), GenToneBand(F.Weird)))++;
		bool bPrimaryDoom = false;
		for (const FSimSagaClockPace& Clock : Run.Pace.Clocks)
		{
			if (Clock.bPrimary)
			{
				if (Clock.DoomDay > 0)
				{
					DoomDays.Add(Clock.DoomDay);
					DoomDaysBySpine.FindOrAdd(F.Spine).Add(Clock.DoomDay);
					bPrimaryDoom = true;
				}
				if (Clock.PortentDays.Num() > 0 && Clock.PortentDays[0] > 0)
				{
					FirstPortentDays.Add(Clock.PortentDays[0]);
				}
			}
			else
			{
				++Secondaries;
				SecondaryDooms += Clock.DoomDay > 0 ? 1 : 0;
			}
		}
		NoDoom += bPrimaryDoom ? 0 : 1;
		DangerAdded.Add(Run.Pace.DangerAdded);
	}

	// Write the report.
	FString R;
	R += TEXT("# Campaign generator: diversity report\n\n");
	R += FString::Printf(TEXT("%d campaigns from seeds %llu-%llu%s, %.1f s (%.0f ms each, including the pacing sim). Library: %d tropes, %d spines.\n\n"), Count, FirstSeed,
		FirstSeed + Count - 1, SpineText.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(", spine forced to %s"), *SpineText), Elapsed, 1000.0 * Elapsed / Count,
		Library.Tropes.Num(), Library.Spines.Num());

	// The targets (coordinator brief, 2026-12-05).
	TArray<FString> NeverLead;
	for (const FSimTropeDef& Trope : Library.Tropes)
	{
		if (!Trope.bSituation && !Trope.bHook && PrimaryCounts.FindRef(Trope.Id) == 0)
		{
			NeverLead.Add(Trope.Id.ToString());
		}
	}
	FName TopVillain;
	int32 TopVillainCount = 0;
	for (const TPair<FName, int32>& Each : VillainCounts)
	{
		if (Each.Value > TopVillainCount)
		{
			TopVillain = Each.Key;
			TopVillainCount = Each.Value;
		}
	}
	const double NearShare = Distances.Num() ? 100.0 * NearPairs / Distances.Num() : 0.0;
	const double TwinShare = Made.Num() ? 100.0 * WithNearTwin / Made.Num() : 0.0;
	const double VillainShare = Made.Num() ? 100.0 * TopVillainCount / Made.Num() : 0.0;
	const double MedianDistance = GenPercentile(Distances, 0.5);
	int32 TargetsMet = 0;
	FString Targets = TEXT("| Target | Value | Met |\n|---|---|---|\n");
	const auto Target = [&Targets, &TargetsMet](const FString& Label, const FString& Value, bool bMet)
	{
		Targets += FString::Printf(TEXT("| %s | %s | %s |\n"), *Label, *Value, bMet ? TEXT("yes") : TEXT("**no**"));
		TargetsMet += bMet ? 1 : 0;
	};
	Target(TEXT("100% valid"), FString::Printf(TEXT("%d / %d"), Valid, Count), Valid == Count);
	Target(TEXT("No pairs that differ only in names"), FString::FromInt(Identical), Identical == 0);
	Target(TEXT("Near-duplicate pairs well under 0.5%"), FString::Printf(TEXT("%.2f%%"), NearShare), NearShare < 0.25);
	Target(TEXT("Under 10% of campaigns with a near twin"), FString::Printf(TEXT("%.1f%%"), TwinShare), TwinShare < 10.0);
	Target(TEXT("Every trope leads some campaigns"), NeverLead.Num() ? FString::Printf(TEXT("never: %s"), *FString::Join(NeverLead, TEXT(", "))) : TEXT("all"), NeverLead.Num() == 0);
	Target(TEXT("No villain type above about 25%"), FString::Printf(TEXT("%s %.1f%%"), *TopVillain.ToString(), VillainShare), VillainShare <= 25.0);
	Target(TEXT("Every story shape used"), FString::Printf(TEXT("%d / %d"), SpineCounts.Num(), Library.Spines.Num()), SpineCounts.Num() == Library.Spines.Num());
	Target(TEXT("Median pair distance at least 0.7"), FString::Printf(TEXT("%.3f"), MedianDistance), MedianDistance >= 0.7);
	R += FString::Printf(TEXT("Library: %d tropes, %d situations, %d spines.%s\n\n## Targets: %d of 8 met\n\n"), Library.Tropes.Num() - Library.NumSituations(),
		Library.NumSituations(), Library.Spines.Num(), bLedger ? TEXT(" Generated in a row against the novelty ledger (-Ledger).") : TEXT(" Independent seeds (no ledger)."), TargetsMet);
	R += Targets + TEXT("\n");
	if (bLedger)
	{
		int32 SpineRepeats = 0;
		int32 PrimaryRepeats = 0;
		TArray<double> Consecutive;
		for (int32 Index = 1; Index < Made.Num(); ++Index)
		{
			const FGenRun& A = Runs[Made[Index - 1]];
			const FGenRun& B = Runs[Made[Index]];
			SpineRepeats += A.Features.Spine == B.Features.Spine ? 1 : 0;
			PrimaryRepeats += A.Features.Primary == B.Features.Primary ? 1 : 0;
			Consecutive.Add(SimSaga::Distance(A.Features, B.Features));
		}
		R += FString::Printf(TEXT("Back to back: the same spine %d times, the same primary %d times; median distance between consecutive campaigns %.3f (min %.3f).\n\n"),
			SpineRepeats, PrimaryRepeats, GenPercentile(Consecutive, 0.5), GenPercentile(Consecutive, 0.0));
	}

	R += TEXT("## Validity\n\n");
	R += FString::Printf(TEXT("**%d / %d valid** (generated, and passed SimSaga::Check and CheckInWorld: story validation with the Three Clue Rule as an error, 2+ ways to end each quest with one not a fight, every clock can be set back, every clock's faction exists, no NPC cast twice, every clock binds in play, every made NPC placed where cast, every quest can be offered).\n\n"),
		Valid, Count);
	if (ErrorKinds.Num() > 0)
	{
		ErrorKinds.ValueSort([](int32 A, int32 B) { return A > B; });
		R += TEXT("| Error | Count |\n|---|---|\n");
		for (const TPair<FString, int32>& Each : ErrorKinds)
		{
			R += FString::Printf(TEXT("| %s | %d |\n"), *Each.Key, Each.Value);
		}
		R += TEXT("\nFirst failures:\n\n");
		for (const FString& Each : Invalid)
		{
			R += TEXT("- ") + Each + TEXT("\n");
		}
		R += TEXT("\n");
	}

	R += TEXT("## Sameness\n\n");
	R += FString::Printf(TEXT("Distance is 0 (the same) to 1: half Jaccard over the trope/variation/twist signature, half the mean of normalised feature differences (SimSaga::Distance).\n\n"));
	R += FString::Printf(TEXT("| Measure | Value |\n|---|---|\n| Pairs | %d |\n| Median distance | %.3f |\n| 10th percentile | %.3f |\n| Near-duplicate pairs (< %.1f) | %d (%.2f%%) |\n| Campaigns with a near twin | %d (%.1f%%) |\n| Identical pairs | %d |\n| Median distance to nearest | %.3f |\n\n"),
		Distances.Num(), GenPercentile(Distances, 0.5), GenPercentile(Distances, 0.1), NearThreshold, NearPairs, Distances.Num() ? 100.0 * NearPairs / Distances.Num() : 0.0,
		WithNearTwin, Made.Num() ? 100.0 * WithNearTwin / Made.Num() : 0.0, Identical, GenPercentile(Nearest, 0.5));
	if (Closest.Key != INDEX_NONE)
	{
		const FGenRun& A = Runs[Closest.Key];
		const FGenRun& B = Runs[Closest.Value];
		R += FString::Printf(TEXT("Closest pair (%.3f): seed %llu and seed %llu.\n\n- %s\n- %s\n\n"), ClosestDistance, A.Seed, B.Seed, *A.Bible.Premise, *B.Bible.Premise);
	}

	R += TEXT("## Spread per dimension\n\nEntropy is normalised to the values seen (1.0: all equally common).\n\n| Dimension | Distinct | Entropy | Counts |\n|---|---|---|---|\n");
	const auto NameRow = [&R](const TCHAR* Label, const TMap<FName, int32>& Counts)
	{
		int32 Distinct = 0;
		const double H = GenEntropy(Counts, Distinct);
		TArray<TPair<FName, int32>> Sorted = Counts.Array();
		Sorted.Sort([](const TPair<FName, int32>& A, const TPair<FName, int32>& B) { return A.Value > B.Value; });
		FString Text;
		for (const TPair<FName, int32>& Each : Sorted)
		{
			Text += FString::Printf(TEXT("%s%s %d"), Text.IsEmpty() ? TEXT("") : TEXT(", "), Each.Key.IsNone() ? TEXT("(none)") : *Each.Key.ToString(), Each.Value);
		}
		R += FString::Printf(TEXT("| %s | %d | %.2f | %s |\n"), Label, Distinct, H, *Text);
	};
	const auto IntRow = [&R](const TCHAR* Label, TMap<int32, int32> Counts)
	{
		int32 Distinct = 0;
		const double H = GenEntropy(Counts, Distinct);
		Counts.KeySort([](int32 A, int32 B) { return A < B; });
		FString Text;
		for (const TPair<int32, int32>& Each : Counts)
		{
			Text += FString::Printf(TEXT("%s%d: %d"), Text.IsEmpty() ? TEXT("") : TEXT(", "), Each.Key, Each.Value);
		}
		R += FString::Printf(TEXT("| %s | %d | %.2f | %s |\n"), Label, Distinct, H, *Text);
	};
	NameRow(TEXT("Spine"), SpineCounts);
	NameRow(TEXT("Primary front"), PrimaryCounts);
	NameRow(TEXT("Primary family"), FamilyCounts);
	NameRow(TEXT("Villain archetype"), VillainCounts);
	NameRow(TEXT("Twist"), TwistCounts);
	NameRow(TEXT("Scale"), ScaleCounts);
	IntRow(TEXT("Grim (-3 hopeful .. +3 grim)"), GrimCounts);
	IntRow(TEXT("Weird (-3 mundane .. +3 weird)"), WeirdCounts);
	IntRow(TEXT("Fronts"), FrontCounts);
	IntRow(TEXT("Quests"), QuestCounts);
	R += FString::Printf(TEXT("\nClues per conclusion: median %.1f (min %.1f). Share of resolutions that are fights: median %.2f (max %.2f).\n\n"), GenPercentile(ClueRedundancy, 0.5),
		GenPercentile(ClueRedundancy, 0.0), GenPercentile(FightShare, 0.5), GenPercentile(FightShare, 1.0));

	R += TEXT("## Trope coverage\n\n| Trope | Campaigns | As primary | Variations used |\n|---|---|---|---|\n");
	TArray<FString> Dead;
	for (const FSimTropeDef& Trope : Library.Tropes)
	{
		FString Variations;
		for (const FSimTropeVariation& Variation : Trope.Variations)
		{
			Variations += FString::Printf(TEXT("%s%s %d"), Variations.IsEmpty() ? TEXT("") : TEXT(", "), *Variation.Id.ToString(),
				VariationCounts.FindRef(FName(*FString::Printf(TEXT("%s/%s"), *Trope.Id.ToString(), *Variation.Id.ToString()))));
		}
		const int32 Used = TropeCounts.FindRef(Trope.Id);
		R += FString::Printf(TEXT("| %s | %d | %d | %s |\n"), *Trope.Id.ToString(), Used, PrimaryCounts.FindRef(Trope.Id), Variations.IsEmpty() ? TEXT("-") : *Variations);
		if (Used == 0)
		{
			Dead.Add(Trope.Id.ToString());
		}
	}
	R += FString::Printf(TEXT("\nCoverage: %d / %d tropes used. Dead tropes: %s.\n\n"), Library.Tropes.Num() - Dead.Num(), Library.Tropes.Num(),
		Dead.Num() ? *FString::Join(Dead, TEXT(", ")) : TEXT("none"));

	R += TEXT("## Spine x tone\n\nCampaigns per spine by grim band (low <= -2, high >= 2), split by weird band (low/mid/high).\n\n| Spine | grim low | grim mid | grim high |\n|---|---|---|---|\n");
	for (const FSimSpineDef& Spine : Library.Spines)
	{
		R += TEXT("| ") + Spine.Id.ToString();
		for (const TCHAR* GrimBand : { TEXT("low"), TEXT("mid"), TEXT("high") })
		{
			R += TEXT(" | ");
			for (const TCHAR* WeirdBand : { TEXT("low"), TEXT("mid"), TEXT("high") })
			{
				R += FString::Printf(TEXT("%s%d"), FCString::Strcmp(WeirdBand, TEXT("low")) == 0 ? TEXT("") : TEXT("/"),
					Grid.FindRef(FString::Printf(TEXT("%s|%s|%s"), *Spine.Id.ToString(), GrimBand, WeirdBand)));
			}
		}
		R += TEXT(" |\n");
	}

	R += FString::Printf(TEXT("\n## Clock pacing (idle party, up to %d days)\n\nThe worst case: the party rests every night where it stands and does nothing about any front. Pacing numbers are placeholders until tuning.\n\n"), Days);
	R += FString::Printf(TEXT("| Measure | Value |\n|---|---|\n| Primary doom reached | %d / %d |\n| Primary doom day: min / median / max | %.0f / %.0f / %.0f |\n| First primary portent day: median | %.0f |\n| Secondary clocks that reached their doom | %d / %d |\n| Zone danger added by the fronts: median | %.0f |\n\n"),
		DoomDays.Num(), Made.Num(), GenPercentile(DoomDays, 0.0), GenPercentile(DoomDays, 0.5), GenPercentile(DoomDays, 1.0), GenPercentile(FirstPortentDays, 0.5),
		SecondaryDooms, Secondaries, GenPercentile(DangerAdded, 0.5));
	R += TEXT("| Spine | Primary doom day: min / median / max |\n|---|---|\n");
	for (const FSimSpineDef& Spine : Library.Spines)
	{
		const TArray<double> Spread = DoomDaysBySpine.FindRef(Spine.Id);
		R += FString::Printf(TEXT("| %s | %.0f / %.0f / %.0f |\n"), *Spine.Id.ToString(), GenPercentile(Spread, 0.0), GenPercentile(Spread, 0.5), GenPercentile(Spread, 1.0));
	}

	R += TEXT("\n## Samples\n\n");
	for (int32 Sample = 0; Sample < FMath::Min(5, Made.Num()); ++Sample)
	{
		const FGenRun& Run = Runs[Made[Sample]];
		R += FString::Printf(TEXT("**Seed %llu** (%s, grim %d, weird %d): %s\n\n"), Run.Seed, *Run.Bible.Spine.ToString(), Run.Bible.Grim, Run.Bible.Weird, *Run.Bible.Premise);
		for (const FSimQuestDef& Quest : Run.Bible.Story.Quests)
		{
			R += FString::Printf(TEXT("- %s: %s\n"), *Quest.Title, *Quest.Summary);
		}
		R += TEXT("\n");
	}

	FString Jsonl;
	for (const int32 Index : Made)
	{
		FString Line = Runs[Index].Bible.ToJson();
		Line.ReplaceInline(TEXT("\r"), TEXT(""));
		Line.ReplaceInline(TEXT("\n"), TEXT(""));
		Line.ReplaceInline(TEXT("\t"), TEXT(""));
		Jsonl += Line + TEXT("\n");
	}

	const FString OutDir = FPaths::ProjectSavedDir() / TEXT("CampaignGen");
	IFileManager::Get().MakeDirectory(*OutDir, true);
	const FString Stamp = FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S"));
	const FString ReportFile = OutDir / FString::Printf(TEXT("report_%s.md"), *Stamp);
	const FString BibleFile = OutDir / FString::Printf(TEXT("bibles_%s.jsonl"), *Stamp);
	if (!FFileHelper::SaveStringToFile(R, *ReportFile, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)
		|| !FFileHelper::SaveStringToFile(Jsonl, *BibleFile, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
	{
		UE_LOG(LogAdventuringHarness, Error, TEXT("Couldn't write to %s"), *OutDir);
		return 1;
	}
	// Side situations, personal hooks and reused NPCs per campaign; and how much of the situation and hook libraries got used.
	int32 Generated = 0;
	int32 SituationPicks = 0;
	int32 HookPicks = 0;
	int32 ReusedRoles = 0;
	int32 MinSituations = MAX_int32;
	int32 MaxSituations = 0;
	TSet<FName> SituationsSeen;
	TSet<FName> HooksSeen;
	for (const FGenRun& Run : Runs)
	{
		if (!Run.bGenerated)
		{
			continue;
		}
		++Generated;
		int32 Here = 0;
		for (const FSimSagaPick& Pick : Run.Bible.Picks)
		{
			Here += Pick.Use == ESimTropeUse::Situation ? 1 : 0;
			HookPicks += Pick.Use == ESimTropeUse::Hook ? 1 : 0;
			ReusedRoles += Pick.Reused.Num();
			(Pick.Use == ESimTropeUse::Hook ? HooksSeen : SituationsSeen).Add(Pick.Trope);
		}
		SituationPicks += Here;
		MinSituations = FMath::Min(MinSituations, Here);
		MaxSituations = FMath::Max(MaxSituations, Here);
	}
	const int32 LibrarySituations = Library.NumSituations();
	const int32 SituationsUsed = Algo::CountIf(Library.Tropes, [&SituationsSeen](const FSimTropeDef& Trope) { return Trope.bSituation && SituationsSeen.Contains(Trope.Id); });
	const FString Usage = FString::Printf(TEXT("Side situations per campaign %.1f (%d-%d), library situations used %d / %d; hooks per campaign %.1f, hooks used %d / %d; NPC roles reused per campaign %.1f"),
		Generated ? static_cast<double>(SituationPicks) / Generated : 0.0, Generated ? MinSituations : 0, MaxSituations, SituationsUsed, LibrarySituations,
		Generated ? static_cast<double>(HookPicks) / Generated : 0.0, HooksSeen.Num(), Library.NumHooks(), Generated ? static_cast<double>(ReusedRoles) / Generated : 0.0);
	FFileHelper::SaveStringToFile(FString::Printf(TEXT("\n## Situations, hooks and the cast\n\n%s.\n"), *Usage), *ReportFile, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM,
		&IFileManager::Get(), FILEWRITE_Append);
	UE_LOG(LogAdventuringHarness, Display, TEXT("CampaignGen: %s"), *Usage);
	UE_LOG(LogAdventuringHarness, Display, TEXT("CampaignGen: %d of 8 targets met. %d / %d valid, median distance %.3f, near-duplicate pairs %.2f%%, near twins %.1f%%, identical %d, top villain %s %.1f%%, %d / %d tropes used. Wrote %s"),
		TargetsMet, Valid, Count, MedianDistance, NearShare, TwinShare, Identical, *TopVillain.ToString(), VillainShare, Library.Tropes.Num() - Dead.Num(), Library.Tropes.Num(), *ReportFile);
	for (const FString& Each : Invalid)
	{
		UE_LOG(LogAdventuringHarness, Warning, TEXT("%s"), *Each);
	}
	return Valid == Count ? 0 : 1;
}
