// Adventuring - headless rules core.

#include "SimBalance.h"

#include "SimContent.h"
#include "SimController.h"
#include "SimRng.h"

namespace
{
	constexpr uint64 BalanceDrawStream = 301;

	double BalanceMedian(TArray<int32> Values)
	{
		if (Values.Num() == 0)
		{
			return 0.0;
		}
		Values.Sort();
		const int32 Mid = Values.Num() / 2;
		return Values.Num() % 2 == 1 ? Values[Mid] : 0.5 * (Values[Mid - 1] + Values[Mid]);
	}

	/** Fresh single fights against a list of scenarios, cycled. Returns the win percent. */
	double BalanceFreshWins(const FSimContent& Content, const FSimSweepOptions& Options, const TArray<FName>& Party, const TArray<FName>& Scenarios,
		uint64 Seed, ISimController& PartyController, ISimController& EnemyController, TArray<FString>& OutErrors, double& OutTimeoutPercent,
		const FSimSiteTemplates* Sites)
	{
		OutTimeoutPercent = 0.0;
		int32 Timeouts = 0;
		if (Scenarios.Num() == 0 || Options.FightRuns <= 0)
		{
			return 0.0;
		}
		int32 Wins = 0;
		int32 Played = 0;
		for (int32 Run = 0; Run < Options.FightRuns; ++Run)
		{
			FSimGauntletOptions Gauntlet;
			Gauntlet.Party = Party;
			Gauntlet.Scenarios = { Scenarios[Run % Scenarios.Num()] };
			Gauntlet.Seed = Seed * 1000 + static_cast<uint64>(Run);
			Gauntlet.Rules = Options.bUseEncounterTuning && Sites ? Sites->TunedRules(Gauntlet.Scenarios[0], Options.Rules, Options.Level) : Options.Rules;
			const FSimGauntletResult Result = SimCampaign::RunGauntlet(Content, Gauntlet, PartyController, EnemyController);
			if (Result.Errors.Num() > 0)
			{
				OutErrors.Append(Result.Errors);
				return 0.0;
			}
			Wins += Result.FightsWon;
			Timeouts += Result.Fights.Num() > 0 && Result.Fights[0].Winner != ESimTeam::Party && Result.Fights[0].Winner != ESimTeam::Enemy ? 1 : 0;
			++Played;
		}
		OutTimeoutPercent = Played > 0 ? 100.0 * Timeouts / Played : 0.0;
		return Played > 0 ? 100.0 * Wins / Played : 0.0;
	}

	FString BalanceShort(FName Template)
	{
		FString Text = Template.ToString();
		int32 Underscore;
		return Text.FindChar(TEXT('_'), Underscore) ? Text.Left(Underscore) : Text;
	}

	FString BalancePartyText(const TArray<FName>& Heroes)
	{
		FString Text;
		for (int32 Index = 0; Index < Heroes.Num(); ++Index)
		{
			Text += (Index > 0 ? TEXT("+") : TEXT("")) + BalanceShort(Heroes[Index]);
		}
		return Text;
	}

	int32 BalanceRoleCount(const FSimSweepOptions& Options, const TArray<FName>& Heroes, const TCHAR* Role)
	{
		int32 Count = 0;
		for (const FName Hero : Heroes)
		{
			const FName* Tag = Options.Roles.Find(Hero);
			Count += Tag && *Tag == FName(Role) ? 1 : 0;
		}
		return Count;
	}

	/** A metric read off a party, for the tables. */
	struct FBalanceMetric
	{
		const TCHAR* Name;
		double (*Get)(const FSimSweepParty&);
	};

	const FBalanceMetric BalanceMetrics[] = {
		{ TEXT("Ordinary win %"), [](const FSimSweepParty& P) { return P.StandardWin; } },
		{ TEXT("Elite win %"), [](const FSimSweepParty& P) { return P.EliteWin; } },
		{ TEXT("Boss win %"), [](const FSimSweepParty& P) { return P.BossWin; } },
		{ TEXT("Endurance median fights"), [](const FSimSweepParty& P) { return P.EnduranceMedian; } },
		{ TEXT("Endurance clear %"), [](const FSimSweepParty& P) { return P.EnduranceClear; } },
		{ TEXT("Site clear %"), [](const FSimSweepParty& P) { return P.SiteClear; } },
		{ TEXT("Site wipe %"), [](const FSimSweepParty& P) { return P.SiteWipe; } },
		{ TEXT("Expedition survive %"), [](const FSimSweepParty& P) { return P.ExpeditionSurvive; } },
		{ TEXT("Expedition sites"), [](const FSimSweepParty& P) { return P.ExpeditionSites; } },
	};

	FString BalanceRow(const TCHAR* Label, const TArray<const FSimSweepParty*>& Parties)
	{
		FString Row = FString::Printf(TEXT("| %s | %d |"), Label, Parties.Num());
		for (const FBalanceMetric& Metric : BalanceMetrics)
		{
			double Sum = 0.0;
			for (const FSimSweepParty* Party : Parties)
			{
				Sum += Metric.Get(*Party);
			}
			Row += Parties.Num() > 0 ? FString::Printf(TEXT(" %.1f |"), Sum / Parties.Num()) : FString(TEXT(" - |"));
		}
		return Row + TEXT("\n");
	}

	FString BalanceHeader(const TCHAR* First)
	{
		FString Header = FString::Printf(TEXT("| %s | Parties |"), First);
		FString Rule = TEXT("| --- | --- |");
		for (const FBalanceMetric& Metric : BalanceMetrics)
		{
			Header += FString::Printf(TEXT(" %s |"), Metric.Name);
			Rule += TEXT(" --- |");
		}
		return Header + TEXT("\n") + Rule + TEXT("\n");
	}
}

namespace SimBalance
{
	TMap<FName, FName> DefaultRoles()
	{
		TMap<FName, FName> Roles;
		Roles.Add(FName(TEXT("guardian_warrior")), FName(TEXT("Tank")));
		Roles.Add(FName(TEXT("warlord_warrior")), FName(TEXT("Tank")));
		Roles.Add(FName(TEXT("mender_cleric")), FName(TEXT("Healer")));
		Roles.Add(FName(TEXT("oracle_cleric")), FName(TEXT("Healer")));
		Roles.Add(FName(TEXT("zealot_cleric")), FName(TEXT("Hybrid")));
		Roles.Add(FName(TEXT("godtouched_sorcerer")), FName(TEXT("Hybrid")));
		Roles.Add(FName(TEXT("enchanter_magus")), FName(TEXT("Support")));
		Roles.Add(FName(TEXT("trickster_rogue")), FName(TEXT("Support")));
		return Roles;
	}

	TArray<TArray<FName>> DrawParties(const FSimSweepOptions& Options)
	{
		TArray<TArray<FName>> Parties;
		FSimRng Rng(Options.Seed, BalanceDrawStream);
		for (const int32 Size : Options.Sizes)
		{
			if (Size <= 0 || Size > Options.Pool.Num())
			{
				continue;
			}
			TSet<FString> Seen;
			int32 Tries = 0;
			int32 Drawn = 0;
			while (Drawn < Options.PartiesPerSize && Tries++ < Options.PartiesPerSize * 50)
			{
				TArray<FName> Pool = Options.Pool;
				TArray<FName> Party;
				for (int32 Pick = 0; Pick < Size; ++Pick)
				{
					const int32 Index = Rng.RangeInclusive(0, Pool.Num() - 1);
					Party.Add(Pool[Index]);
					Pool.RemoveAt(Index);
				}
				TArray<FName> Key = Party;
				Key.Sort([](const FName& A, const FName& B) { return A.LexicalLess(B); });
				const FString KeyText = BalancePartyText(Key);
				if (Seen.Contains(KeyText))
				{
					continue;
				}
				Seen.Add(KeyText);
				Parties.Add(Party);
				++Drawn;
			}
		}
		return Parties;
	}

	FSimSweepParty Measure(const FSimContent& Content, const FSimUtilityContent& Utility, const FSimSiteTemplates& Sites, const FSimSweepOptions& Options,
		const TArray<FName>& Party, uint64 Seed, ISimController& PartyController, ISimController& EnemyController, TArray<FString>& OutErrors)
	{
		FSimSweepParty Out;
		Out.Heroes = Party;
		Out.StandardWin = BalanceFreshWins(Content, Options, Party, Options.Standard, Seed * 10 + 1, PartyController, EnemyController, OutErrors,
			Out.StandardTimeout, &Sites);
		Out.EliteWin = BalanceFreshWins(Content, Options, Party, Options.Elite, Seed * 10 + 2, PartyController, EnemyController, OutErrors,
			Out.EliteTimeout, &Sites);
		Out.BossWin = BalanceFreshWins(Content, Options, Party, Options.Boss, Seed * 10 + 3, PartyController, EnemyController, OutErrors,
			Out.BossTimeout, &Sites);

		if (Options.EnduranceRuns > 0 && Options.Standard.Num() > 0)
		{
			TArray<int32> Won;
			int32 Cleared = 0;
			for (int32 Run = 0; Run < Options.EnduranceRuns; ++Run)
			{
				FSimGauntletOptions Gauntlet;
				Gauntlet.Party = Party;
				Gauntlet.Scenarios = { Options.Standard[Run % Options.Standard.Num()], Options.Standard[(Run + 1) % Options.Standard.Num()] };
				if (Options.Elite.Num() > 0)
				{
					Gauntlet.Scenarios.Add(Options.Elite[Run % Options.Elite.Num()]);
				}
				Gauntlet.MaxFights = Options.EnduranceFights;
				Gauntlet.CampEvery = Options.CampEvery;
				Gauntlet.RestPolicy = 1;
				Gauntlet.Supplies = 1000;
				Gauntlet.Seed = Seed * 1000 + 500 + static_cast<uint64>(Run);
				Gauntlet.Rules = Options.Rules;
				const FSimGauntletResult Result = SimCampaign::RunGauntlet(Content, Gauntlet, PartyController, EnemyController);
				if (Result.Errors.Num() > 0)
				{
					OutErrors.Append(Result.Errors);
					break;
				}
				Won.Add(Result.FightsWon);
				Cleared += Result.FightsWon >= Options.EnduranceFights ? 1 : 0;
			}
			Out.EnduranceMedian = BalanceMedian(Won);
			Out.EnduranceClear = Won.Num() > 0 ? 100.0 * Cleared / Won.Num() : 0.0;
		}

		int32 SitesPlayed = 0;
		double Clears = 0, Wipes = 0, HPEnd = 0, Deaths = 0;
		for (const FName TemplateId : Options.SiteTemplates)
		{
			const FSimSiteTemplate* Template = Sites.Find(TemplateId);
			if (!Template)
			{
				OutErrors.Add(FString::Printf(TEXT("Sweep: unknown site template '%s'"), *TemplateId.ToString()));
				continue;
			}
			for (int32 Run = 0; Run < Options.SiteRuns; ++Run)
			{
				const uint64 SiteSeed = Seed * 1000 + 800 + static_cast<uint64>(Run) * 7 + static_cast<uint64>(SitesPlayed % 7);
				FSimSite Site;
				if (!SimSite::Generate(Content, *Template, Options.Level, SiteSeed, Site, OutErrors))
				{
					continue;
				}
				FSimSiteRunOptions SiteOptions = Options.SiteOptions;
				SiteOptions.Rules = Options.Rules;
				if (Options.bUseEncounterTuning)
				{
					SiteOptions.Encounters = Sites.Encounters;
					SiteOptions.PartyScaling = Sites.ScalingFor(Options.Level);
				}
				const FSimSiteRunResult Result = SimSite::Run(Content, Utility, *Template, Site, Party, SiteOptions, SiteSeed, PartyController, EnemyController);
				if (Result.Errors.Num() > 0)
				{
					OutErrors.Append(Result.Errors);
					continue;
				}
				++SitesPlayed;
				Clears += Result.Outcome == ESimSiteOutcome::Cleared ? 1 : 0;
				Wipes += Result.Outcome == ESimSiteOutcome::Wiped ? 1 : 0;
				HPEnd += Result.Outcome == ESimSiteOutcome::Wiped ? 0 : Result.HPEndPercent;
				Deaths += Result.Deaths;
			}
		}
		if (Options.ExpeditionRuns > 0 && Options.SiteTemplates.Num() > 0)
		{
			FSimExpeditionOptions Expedition;
			Expedition.Templates = Options.SiteTemplates;
			Expedition.Level = Options.Level;
			Expedition.Sites = Options.ExpeditionSites;
			Expedition.MaxDays = Options.ExpeditionDays;
			Expedition.bRecruitAtCamp = Options.bExpeditionRecruit;
			Expedition.Run = Options.SiteOptions;
			Expedition.Run.Rules = Options.Rules;
			if (Options.bUseEncounterTuning)
			{
				Expedition.Run.Encounters = Sites.Encounters;
				Expedition.Run.PartyScaling = Sites.ScalingFor(Options.Level);
			}
			else
			{
				// A non-empty map that tunes nothing, so RunExpedition doesn't fill in the templates' tuning.
				Expedition.Run.Encounters.Add(NAME_None, FSimEncounterTuning());
			}
			int32 Played = 0;
			double Survived = 0, Cleared = 0, Lost = 0, Retreats = 0, Fought = 0, Won = 0, Avoided = 0, Rests = 0, Camps = 0, LongRests = 0, DayHeroes = 0, DayExhausted = 0, DayStruggling = 0, LowDeck = 0;
			for (int32 Run = 0; Run < Options.ExpeditionRuns; ++Run)
			{
				const FSimExpeditionResult Result = SimSite::RunExpedition(Content, Utility, Sites, Party, Expedition,
					Seed * 1000 + 900 + static_cast<uint64>(Run), PartyController, EnemyController);
				if (Result.Errors.Num() > 0)
				{
					OutErrors.Append(Result.Errors);
					break;
				}
				++Played;
				Survived += Result.bSurvived ? 1 : 0;
				Cleared += Result.SitesCleared;
				Lost += Result.DeathsOutsideWipe;
				Retreats += Result.Retreats;
				Fought += Result.Fights;
				Won += Result.FightsWon;
				Avoided += Result.Avoided;
				Rests += Result.ShortRests;
				Camps += Result.SiteCamps;
				LongRests += Result.LongRests;
				DayHeroes += Result.DayEndHeroes;
				DayExhausted += Result.DayEndExhaustedPercent;
				DayStruggling += Result.DayEndStruggling;
				LowDeck += Result.FightsLowDeck;
			}
			if (Played > 0)
			{
				Out.ExpeditionSurvive = 100.0 * Survived / Played;
				Out.ExpeditionSites = Cleared / Played;
				Out.ExpeditionLost = Lost / Played;
				Out.ExpeditionRetreats = Retreats / Played;
				Out.ExpeditionFights = Fought / Played;
				Out.ExpeditionAvoided = Avoided / Played;
				Out.ExpeditionFightWin = Fought > 0 ? 100.0 * Won / Fought : 0.0;
				Out.ExpeditionShortRests = Rests / Played;
				Out.ExpeditionCamps = Camps / Played;
				Out.ExpeditionLongRests = LongRests / Played;
				Out.DayEndExhausted = DayHeroes > 0 ? DayExhausted / DayHeroes : 0.0;
				Out.DayEndStruggling = DayHeroes > 0 ? 100.0 * DayStruggling / DayHeroes : 0.0;
				Out.FightsLowDeck = Fought > 0 ? 100.0 * LowDeck / Fought : 0.0;
			}
		}
		if (SitesPlayed > 0)
		{
			Out.SiteClear = 100.0 * Clears / SitesPlayed;
			Out.SiteWipe = 100.0 * Wipes / SitesPlayed;
			Out.SiteHPEnd = SitesPlayed - Wipes > 0 ? HPEnd / (SitesPlayed - Wipes) : 0.0;
			Out.SiteDeaths = Deaths / SitesPlayed;
		}
		return Out;
	}

	FString ToCsv(const FSimSweepOptions& Options, const TArray<FSimSweepParty>& Parties)
	{
		FString Csv = TEXT("Level,Size,Party,Tanks,Healers,Hybrids,Supports,Warriors,Clerics,Rogues,Magi,Sorcerers,StandardWin,EliteWin,BossWin,EnduranceMedian,EnduranceClear,SiteClear,SiteWipe,SiteHPEnd,SiteDeaths,ExpeditionSurvive,ExpeditionSites,ExpeditionLost,ExpeditionRetreats,StandardTimeout,EliteTimeout,BossTimeout,ExpeditionFights,ExpeditionAvoided,ExpeditionFightWin,ExpeditionShortRests,ExpeditionCamps,ExpeditionLongRests,DayEndExhausted,DayEndStruggling,FightsLowDeck\n");
		for (const FSimSweepParty& Party : Parties)
		{
			int32 Classes[5] = {};
			const TCHAR* const ClassNames[] = { TEXT("warrior"), TEXT("cleric"), TEXT("rogue"), TEXT("magus"), TEXT("sorcerer") };
			for (const FName Hero : Party.Heroes)
			{
				const FString Text = Hero.ToString();
				for (int32 Index = 0; Index < 5; ++Index)
				{
					Classes[Index] += Text.EndsWith(FString(TEXT("_")) + ClassNames[Index]) ? 1 : 0;
				}
			}
			Csv += FString::Printf(TEXT("%d,%d,%s,%d,%d,%d,%d,%d,%d,%d,%d,%d,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.2f,%.1f,%.2f,%.2f,%.2f,%.1f,%.1f,%.1f,%.1f,%.1f,%.2f,%.1f,%.2f,%.2f,%.1f,%.1f,%.1f\n"), Options.Level, Party.Heroes.Num(),
				*BalancePartyText(Party.Heroes), BalanceRoleCount(Options, Party.Heroes, TEXT("Tank")), BalanceRoleCount(Options, Party.Heroes, TEXT("Healer")),
				BalanceRoleCount(Options, Party.Heroes, TEXT("Hybrid")), BalanceRoleCount(Options, Party.Heroes, TEXT("Support")),
				Classes[0], Classes[1], Classes[2], Classes[3], Classes[4], Party.StandardWin, Party.EliteWin, Party.BossWin,
				Party.EnduranceMedian, Party.EnduranceClear, Party.SiteClear, Party.SiteWipe, Party.SiteHPEnd, Party.SiteDeaths,
				Party.ExpeditionSurvive, Party.ExpeditionSites, Party.ExpeditionLost, Party.ExpeditionRetreats,
				Party.StandardTimeout, Party.EliteTimeout, Party.BossTimeout,
				Party.ExpeditionFights, Party.ExpeditionAvoided, Party.ExpeditionFightWin, Party.ExpeditionShortRests, Party.ExpeditionCamps, Party.ExpeditionLongRests,
				Party.DayEndExhausted, Party.DayEndStruggling, Party.FightsLowDeck);
		}
		return Csv;
	}

	FString Summary(const FSimSweepOptions& Options, const TArray<FSimSweepParty>& Parties)
	{
		FString Text = FString::Printf(TEXT("# Balance sweep, level %d: %d shuffled parties\n\n"), Options.Level, Parties.Num());
		Text += FString::Printf(TEXT("Each party: %d fresh fights against each of ordinary, elite and boss encounters; %d endurance runs of up to %d fights ")
			TEXT("(ordinary, ordinary, elite) with short rests when risky and a camp every %d; %d runs of each of %d site templates. Enemies scale with ")
			TEXT("party size (regulars x size / 4, elites and bosses fixed). Campaign difficulty: enemy HP %d%%, %d regular removed.\n\n"),
			Options.FightRuns, Options.EnduranceRuns, Options.EnduranceFights, Options.CampEvery, Options.SiteRuns, Options.SiteTemplates.Num(),
			Options.Rules.EnemyHPPercent, Options.Rules.EnemiesRemoved);
		FString LeaderText;
		for (int32 Size = 0; Size < Options.Rules.LeaderHPPercentBySize.Num(); ++Size)
		{
			if (Options.Rules.LeaderHPPercentBySize[Size] > 0)
			{
				LeaderText += FString::Printf(TEXT("%s%d heroes %d%%"), LeaderText.IsEmpty() ? TEXT("") : TEXT(", "), Size,
					Options.Rules.LeaderHPPercentBySize[Size]);
			}
		}
		Text += FString::Printf(TEXT("Tuning: elite HP %d%%, boss HP %d%%, elites and bosses by party size: %s; exact regular budget %s; ")
			TEXT("short rest heals %d%%, brings back 1d%d cards, %d a day.\n\n"),
			Options.Rules.EliteHPPercent, Options.Rules.BossHPPercent, LeaderText.IsEmpty() ? TEXT("none") : *LeaderText,
			Options.Rules.bExactEnemyBudget ? TEXT("on") : TEXT("off"), Options.Rules.ShortRestHealPercent,
			Options.Rules.ShortRestRestoreSides, Options.Rules.ShortRestsPerDay);
		if (Options.ExpeditionRuns > 0)
		{
			Text += FString::Printf(TEXT("Expeditions: %d per party, %d sites in a row with a camp between each, %d days allowed (a retreat or a ")
				TEXT("blocked door costs a day and the site is played again as a new layout). Boss readiness %d%%.\n\n"),
				Options.ExpeditionRuns, Options.ExpeditionSites, Options.ExpeditionDays, Options.SiteOptions.BossReadyPercent);
			Text += FString::Printf(TEXT("Dead heroes %s. Injuries: a hero dies when downed with %d already; a camp heals %d.\n\n"),
				Options.bExpeditionRecruit ? TEXT("are replaced by fresh recruits at the next camp") : TEXT("stay dead"),
				Options.Rules.InjuryLimit, Options.Rules.CampInjuriesHealed);
		}

		// By size.
		Text += TEXT("## By party size\n\n") + BalanceHeader(TEXT("Size"));
		for (const int32 Size : Options.Sizes)
		{
			TArray<const FSimSweepParty*> Group;
			for (const FSimSweepParty& Party : Parties)
			{
				if (Party.Heroes.Num() == Size)
				{
					Group.Add(&Party);
				}
			}
			Text += BalanceRow(*FString::Printf(TEXT("%d heroes"), Size), Group);
		}
		TArray<const FSimSweepParty*> All;
		for (const FSimSweepParty& Party : Parties)
		{
			All.Add(&Party);
		}
		Text += BalanceRow(TEXT("All"), All);

		// Role coverage.
		Text += TEXT("\n## Role coverage (all sizes)\n\nTank: Guardian or Warlord. Healer: Mender or Oracle. Hybrid: Zealot.\n\n") + BalanceHeader(TEXT("Coverage"));
		struct FCoverage { const TCHAR* Label; int32 Tanks; int32 Healers; };
		const FCoverage Coverages[] = { { TEXT("No tank, no healer"), 0, 0 }, { TEXT("Tank, no healer"), 1, 0 }, { TEXT("Healer, no tank"), 0, 1 },
			{ TEXT("Tank and healer"), 1, 1 }, { TEXT("Two or more tanks"), 2, -1 }, { TEXT("Two or more healers"), -1, 2 } };
		for (const FCoverage& Coverage : Coverages)
		{
			TArray<const FSimSweepParty*> Group;
			for (const FSimSweepParty& Party : Parties)
			{
				const int32 Tanks = BalanceRoleCount(Options, Party.Heroes, TEXT("Tank"));
				const int32 Healers = BalanceRoleCount(Options, Party.Heroes, TEXT("Healer"));
				const bool bTanks = Coverage.Tanks < 0 || (Coverage.Tanks >= 2 ? Tanks >= 2 : (Coverage.Tanks == 1 ? Tanks == 1 : Tanks == 0));
				const bool bHealers = Coverage.Healers < 0 || (Coverage.Healers >= 2 ? Healers >= 2 : (Coverage.Healers == 1 ? Healers == 1 : Healers == 0));
				if (bTanks && bHealers)
				{
					Group.Add(&Party);
				}
			}
			Text += BalanceRow(Coverage.Label, Group);
		}

		// Subclass presence: within each size, mean with minus mean without; then averaged over sizes.
		Text += TEXT("\n## Subclass effect\n\nFor each hero: the average, over party sizes, of (mean with that hero) minus (mean without). ")
			TEXT("Positive helps. Sorted by site clear effect.\n\n");
		Text += TEXT("| Hero | Ordinary win | Elite win | Boss win | Endurance median | Site clear | Site wipe |\n| --- | --- | --- | --- | --- | --- | --- |\n");
		TArray<TPair<FName, TArray<double>>> Effects;
		for (const FName Hero : Options.Pool)
		{
			TArray<double> Sums;
			Sums.Init(0.0, UE_ARRAY_COUNT(BalanceMetrics));
			int32 SizesUsed = 0;
			for (const int32 Size : Options.Sizes)
			{
				TArray<double> With, Without;
				With.Init(0.0, UE_ARRAY_COUNT(BalanceMetrics));
				Without.Init(0.0, UE_ARRAY_COUNT(BalanceMetrics));
				int32 NWith = 0, NWithout = 0;
				for (const FSimSweepParty& Party : Parties)
				{
					if (Party.Heroes.Num() != Size)
					{
						continue;
					}
					const bool bIn = Party.Heroes.Contains(Hero);
					for (int32 Metric = 0; Metric < UE_ARRAY_COUNT(BalanceMetrics); ++Metric)
					{
						(bIn ? With : Without)[Metric] += BalanceMetrics[Metric].Get(Party);
					}
					(bIn ? NWith : NWithout)++;
				}
				if (NWith == 0 || NWithout == 0)
				{
					continue;
				}
				++SizesUsed;
				for (int32 Metric = 0; Metric < UE_ARRAY_COUNT(BalanceMetrics); ++Metric)
				{
					Sums[Metric] += With[Metric] / NWith - Without[Metric] / NWithout;
				}
			}
			for (double& Sum : Sums)
			{
				Sum = SizesUsed > 0 ? Sum / SizesUsed : 0.0;
			}
			Effects.Add(TPair<FName, TArray<double>>(Hero, Sums));
		}
		Effects.Sort([](const TPair<FName, TArray<double>>& Lhs, const TPair<FName, TArray<double>>& Rhs) { return Lhs.Value[5] > Rhs.Value[5]; });
		for (const TPair<FName, TArray<double>>& Effect : Effects)
		{
			Text += FString::Printf(TEXT("| %s | %+.1f | %+.1f | %+.1f | %+.1f | %+.1f | %+.1f |\n"), *Effect.Key.ToString(), Effect.Value[0], Effect.Value[1],
				Effect.Value[2], Effect.Value[3], Effect.Value[5], Effect.Value[6]);
		}

		// Best and worst parties by site clear (sorted by index: the shim's sort doesn't look through pointers).
		TArray<int32> Order;
		for (int32 Index = 0; Index < Parties.Num(); ++Index)
		{
			Order.Add(Index);
		}
		Order.Sort([&Parties](int32 Lhs, int32 Rhs)
		{
			const FSimSweepParty& L = Parties[Lhs];
			const FSimSweepParty& R = Parties[Rhs];
			return L.SiteClear > R.SiteClear || (L.SiteClear == R.SiteClear && (L.BossWin > R.BossWin || (L.BossWin == R.BossWin && Lhs < Rhs)));
		});
		TArray<const FSimSweepParty*> Sorted;
		for (const int32 Index : Order)
		{
			Sorted.Add(&Parties[Index]);
		}
		auto PartyLine = [](const FSimSweepParty* Party)
		{
			return FString::Printf(TEXT("| %s | %.0f | %.0f | %.0f | %.1f | %.0f |\n"), *BalancePartyText(Party->Heroes), Party->StandardWin, Party->BossWin,
				Party->EnduranceMedian, Party->SiteClear, Party->SiteWipe);
		};
		const FString PartyHeader = TEXT("| Party | Ordinary win % | Boss win % | Endurance median | Site clear % | Site wipe % |\n| --- | --- | --- | --- | --- | --- |\n");
		Text += TEXT("\n## Ten best parties (site clear)\n\n") + PartyHeader;
		for (int32 Index = 0; Index < FMath::Min(10, Sorted.Num()); ++Index)
		{
			Text += PartyLine(Sorted[Index]);
		}
		Text += TEXT("\n## Ten worst parties (site clear)\n\n") + PartyHeader;
		for (int32 Index = FMath::Max(0, Sorted.Num() - 10); Index < Sorted.Num(); ++Index)
		{
			Text += PartyLine(Sorted[Index]);
		}
		return Text;
	}
}
