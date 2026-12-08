// Adventuring - headless rules core.

#include "SimSite.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "SimContent.h"
#include "SimController.h"
#include "SimFightRunner.h"
#include "SimState.h"

namespace
{
	const TCHAR* const SiteRoleNames[] = { TEXT("Entrance"), TEXT("Fight"), TEXT("Elite"), TEXT("Treasure"), TEXT("Trap"),
		TEXT("Event"), TEXT("Rest"), TEXT("Empty"), TEXT("Boss") };
	const TCHAR SiteRoleGlyphs[] = { TEXT('E'), TEXT('F'), TEXT('X'), TEXT('T'), TEXT('^'), TEXT('?'), TEXT('R'), TEXT('.'), TEXT('B') };
	static_assert(UE_ARRAY_COUNT(SiteRoleNames) == static_cast<int32>(ESimRoomRole::Count), "room role names");
	const TCHAR* const SiteEventNames[] = { TEXT("None"), TEXT("Captive"), TEXT("Shrine"), TEXT("Chasm"), TEXT("Tracks") };
	static_assert(UE_ARRAY_COUNT(SiteEventNames) == static_cast<int32>(ESimSiteEvent::Count), "site event names");

	using FSiteJsonArray = TArray<TSharedPtr<FJsonValue>>;

	constexpr int32 SiteMaxAttempts = 32;
	constexpr uint64 SiteGenStream = 201;
	constexpr uint64 SiteRunStream = 202;

	int32 SiteDC(int32 Base, int32 Level)
	{
		return Base + FMath::Max(0, Level - 1) / 2;
	}

	const FSimSiteLevelPool* SitePool(const FSimSiteTemplate& Template, int32 Level)
	{
		const FSimSiteLevelPool* Best = nullptr;
		int32 BestLevel = MIN_int32;
		for (const TPair<int32, FSimSiteLevelPool>& Pair : Template.Pools)
		{
			if (Pair.Key <= Level && Pair.Key > BestLevel)
			{
				Best = &Pair.Value;
				BestLevel = Pair.Key;
			}
		}
		return Best;
	}

	FName SitePick(const TArray<FName>& Options, FSimRng& Rng)
	{
		return Options.Num() == 0 ? NAME_None : Options[Rng.RangeInclusive(0, Options.Num() - 1)];
	}

	ESimRoomRole SiteRollRole(const FSimSiteTemplate& Template, FSimRng& Rng)
	{
		int32 Total = 0;
		for (const TPair<ESimRoomRole, int32>& Weight : Template.RoleWeights)
		{
			Total += FMath::Max(0, Weight.Value);
		}
		if (Total <= 0)
		{
			return ESimRoomRole::Empty;
		}
		int32 Roll = Rng.RangeInclusive(1, Total);
		for (const TPair<ESimRoomRole, int32>& Weight : Template.RoleWeights)
		{
			Roll -= FMath::Max(0, Weight.Value);
			if (Roll <= 0)
			{
				return Weight.Key;
			}
		}
		return ESimRoomRole::Empty;
	}

	bool SiteIsFight(ESimRoomRole Role)
	{
		return Role == ESimRoomRole::Fight || Role == ESimRoomRole::Elite;
	}

	/** One generation attempt. */
	void SiteBuild(const FSimSiteTemplate& Template, int32 Level, FSimRng& Rng, FSimSite& Site)
	{
		Site.Rooms.Reset();
		auto AddRoom = [&Site](int32 Parent, bool bMain, int32 Branch) -> int32
		{
			FSimSiteRoom Room;
			Room.Index = Site.Rooms.Num();
			Room.Parent = Parent;
			Room.Depth = Parent == INDEX_NONE ? 0 : Site.Rooms[Parent].Depth + 1;
			Room.bMainPath = bMain;
			Room.Branch = Branch;
			Site.Rooms.Add(Room);
			return Room.Index;
		};

		// Main path: entrance, the middle rooms, the boss.
		const int32 MainLength = Rng.RangeInclusive(Template.MainMin, FMath::Max(Template.MainMin, Template.MainMax));
		TArray<int32> Main;
		Main.Add(AddRoom(INDEX_NONE, true, INDEX_NONE));
		for (int32 Step = 0; Step < MainLength; ++Step)
		{
			Main.Add(AddRoom(Main.Last(), true, INDEX_NONE));
		}
		Site.BossRoom = AddRoom(Main.Last(), true, INDEX_NONE);
		Main.Add(Site.BossRoom);

		// Branches off the middle rooms (not the entrance, not the boss).
		const int32 BranchCount = Rng.RangeInclusive(Template.BranchMin, FMath::Max(Template.BranchMin, Template.BranchMax));
		TArray<TArray<int32>> Branches;
		for (int32 Branch = 0; Branch < BranchCount && MainLength > 0; ++Branch)
		{
			const int32 Junction = Main[Rng.RangeInclusive(1, MainLength)];
			const int32 Length = Rng.RangeInclusive(Template.BranchLengthMin, FMath::Max(Template.BranchLengthMin, Template.BranchLengthMax));
			TArray<int32> Rooms;
			int32 Parent = Junction;
			for (int32 Step = 0; Step < Length; ++Step)
			{
				Parent = AddRoom(Parent, false, Branch);
				Rooms.Add(Parent);
			}
			Branches.Add(Rooms);
		}

		// Roles. Branch ends lean towards treasure: the reason to explore.
		Site.Rooms[0].Role = ESimRoomRole::Entrance;
		Site.Rooms[Site.BossRoom].Role = ESimRoomRole::Boss;
		int32 Elites = 0;
		int32 Rests = 0;
		for (FSimSiteRoom& Room : Site.Rooms)
		{
			if (Room.Index == 0 || Room.Index == Site.BossRoom)
			{
				continue;
			}
			const bool bBranchEnd = !Room.bMainPath && Site.Children(Room.Index).Num() == 0;
			ESimRoomRole Role = bBranchEnd && Rng.RangeInclusive(1, 100) <= 60 ? ESimRoomRole::Treasure : SiteRollRole(Template, Rng);
			if (Role == ESimRoomRole::Elite && Elites >= Template.MaxElites)
			{
				Role = ESimRoomRole::Fight;
			}
			if (Role == ESimRoomRole::Rest && (Rests >= Template.MaxRests || Room.Depth < 2))
			{
				Role = ESimRoomRole::Empty;
			}
			Elites += Role == ESimRoomRole::Elite ? 1 : 0;
			Rests += Role == ESimRoomRole::Rest ? 1 : 0;
			Room.Role = Role;
		}

		// Lock and key: a door on the main path past a branch's junction; the key waits at that branch's end.
		if (Template.bLockAndKey && Branches.Num() > 0)
		{
			const int32 BranchIndex = Rng.RangeInclusive(0, Branches.Num() - 1);
			const int32 KeyRoom = Branches[BranchIndex].Last();
			const int32 Junction = Site.Rooms[Branches[BranchIndex][0]].Parent;
			const int32 JunctionStep = Main.IndexOfByKey(Junction);
			if (JunctionStep != INDEX_NONE && JunctionStep + 1 < Main.Num())
			{
				const int32 DoorRoom = Main[Rng.RangeInclusive(JunctionStep + 1, Main.Num() - 1)];
				Site.Rooms[DoorRoom].bKeyDoor = true;
				Site.Rooms[DoorRoom].DoorDC = SiteDC(Template.DCHard, Level) + 2;
				Site.Rooms[KeyRoom].bHoldsKey = true;
			}
		}

		// Contents.
		const FSimSiteLevelPool* Pool = SitePool(Template, Level);
		for (FSimSiteRoom& Room : Site.Rooms)
		{
			if (Room.Index > 0 && !Room.bKeyDoor && Rng.RangeInclusive(1, 100) <= Template.LockedDoorPercent)
			{
				Room.DoorDC = SiteDC(Rng.RangeInclusive(0, 1) == 0 ? Template.DCMedium : Template.DCHard, Level);
			}
			switch (Room.Role)
			{
			case ESimRoomRole::Fight:
				Room.Scenario = Pool ? SitePick(Pool->Fights, Rng) : NAME_None;
				break;
			case ESimRoomRole::Elite:
				Room.Scenario = Pool ? SitePick(Pool->Elites, Rng) : NAME_None;
				break;
			case ESimRoomRole::Boss:
				Room.Scenario = Pool ? Pool->Boss : NAME_None;
				break;
			case ESimRoomRole::Treasure:
				if (Rng.RangeInclusive(1, 100) <= Template.ChestLockedPercent)
				{
					Room.ChestLockDC = SiteDC(Rng.RangeInclusive(0, 2) == 0 ? Template.DCHard : Template.DCMedium, Level);
				}
				if (Rng.RangeInclusive(1, 100) <= Template.ChestTrappedPercent)
				{
					Room.ChestTrapDC = SiteDC(Template.DCMedium, Level);
					Room.TrapSpotDC = SiteDC(Template.DCMedium, Level);
					Room.TrapDisarmDC = SiteDC(Template.DCMedium, Level);
					Room.TrapDamageDice = Template.TrapDice + FMath::Max(0, Level - 1) / 2;
				}
				break;
			case ESimRoomRole::Trap:
				Room.TrapSpotDC = SiteDC(Rng.RangeInclusive(0, 1) == 0 ? Template.DCMedium : Template.DCHard, Level);
				Room.TrapDisarmDC = SiteDC(Template.DCMedium, Level);
				Room.TrapDamageDice = Template.TrapDice + FMath::Max(0, Level - 1) / 2;
				break;
			case ESimRoomRole::Event:
				Room.Event = Template.Events.Num() > 0 ? Template.Events[Rng.RangeInclusive(0, Template.Events.Num() - 1)] : ESimSiteEvent::Captive;
				Room.EventDC = SiteDC(Template.DCMedium, Level);
				break;
			default:
				break;
			}
			if ((Room.Role == ESimRoomRole::Treasure || Room.Role == ESimRoomRole::Empty) && Rng.RangeInclusive(1, 100) <= Template.CachePercent)
			{
				Room.CacheDC = SiteDC(Template.DCHard, Level);
			}
		}

		// Preview layout: the main path runs east; branches grow north or south from their junction.
		TMap<FIntPoint, int32> Taken;
		for (int32 Step = 0; Step < Main.Num(); ++Step)
		{
			FSimSiteRoom& Room = Site.Rooms[Main[Step]];
			Room.Cell = FIntPoint(Step, 0);
			Room.bPlaced = true;
			Taken.Add(Room.Cell, Room.Index);
		}
		for (int32 Branch = 0; Branch < Branches.Num(); ++Branch)
		{
			for (const int32 RoomIndex : Branches[Branch])
			{
				FSimSiteRoom& Room = Site.Rooms[RoomIndex];
				const FSimSiteRoom& Parent = Site.Rooms[Room.Parent];
				if (!Parent.bPlaced)
				{
					continue;
				}
				const int32 Away = Parent.bMainPath ? (Branch % 2 == 0 ? -1 : 1) : (Parent.Cell.Y < 0 ? -1 : 1);
				const FIntPoint Tries[] = { FIntPoint(Parent.Cell.X, Parent.Cell.Y + Away), FIntPoint(Parent.Cell.X, Parent.Cell.Y - Away),
					FIntPoint(Parent.Cell.X + 1, Parent.Cell.Y), FIntPoint(Parent.Cell.X - 1, Parent.Cell.Y) };
				for (const FIntPoint& Cell : Tries)
				{
					if (!Taken.Contains(Cell) && (Cell.Y != 0 || !Parent.bMainPath))
					{
						Room.Cell = Cell;
						Room.bPlaced = true;
						Taken.Add(Cell, Room.Index);
						break;
					}
				}
			}
		}
	}

	FString SiteJsonString(const FJsonObject& Obj, const TCHAR* Field)
	{
		FString Out;
		Obj.TryGetStringField(Field, Out);
		return Out;
	}

	TArray<FName> SiteJsonNames(const FJsonObject& Obj, const TCHAR* Field)
	{
		TArray<FName> Out;
		const FSiteJsonArray* Values = nullptr;
		if (Obj.TryGetArrayField(Field, Values))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				Out.Add(FName(*Value->AsString()));
			}
		}
		return Out;
	}

	void SiteJsonRange(const FJsonObject& Obj, const TCHAR* Field, int32& OutMin, int32& OutMax)
	{
		const FSiteJsonArray* Values = nullptr;
		if (Obj.TryGetArrayField(Field, Values) && Values->Num() == 2)
		{
			OutMin = FMath::RoundToInt((*Values)[0]->AsNumber());
			OutMax = FMath::RoundToInt((*Values)[1]->AsNumber());
		}
	}

	// ---- Running a site ----

	struct FSiteRun
	{
		const FSimContent& Content;
		const FSimUtilityContent& Utility;
		const FSimSite& Site;
		const FSimSiteTemplate* Template;
		const FSimSiteRunOptions& Options;
		ISimController& PartyController;
		ISimController& EnemyController;
		FSimPartyState Party;
		TArray<FSimHeroSheet> Sheets;
		FSimRng Rng;
		FSimSiteRunResult Result;
		uint64 Seed = 0;
		int32 FightCount = 0;
		/** Fights since the last long rest, carried across sites by an expedition (LongRestAfterFights). */
		int32 FightsSinceCamp = 0;
		/** Each hero's full combat deck, read at their first fight (0 = not seen yet). Carried across sites by an expedition. */
		TArray<int32> DeckSize;

		void NoteDeckSizes(const FSimState& State)
		{
			DeckSize.SetNum(Party.Heroes.Num());
			TArray<bool> Used;
			Used.Init(false, Party.Heroes.Num());
			bool bLow = false;
			for (const FSimUnit& Unit : State.Units)
			{
				if (Unit.Team != ESimTeam::Party)
				{
					continue;
				}
				for (int32 Index = 0; Index < Party.Heroes.Num(); ++Index)
				{
					const FSimHeroState& Hero = Party.Heroes[Index];
					if (Used[Index] || !Hero.IsAlive() || Hero.TemplateId != Unit.TemplateId)
					{
						continue;
					}
					Used[Index] = true;
					DeckSize[Index] = FMath::Max(DeckSize[Index], Unit.Deck.Num() + Hero.Exhausted.Num());
					bLow |= DeckSize[Index] > 0 && Unit.Deck.Num() * 2 < DeckSize[Index];
					break;
				}
			}
			Result.FightsLowDeck += bLow ? 1 : 0;
		}

		/** Records the day's card attrition for every living hero, just before a long rest. */
		void NoteDayEnd()
		{
			for (int32 Index = 0; Index < Party.Heroes.Num() && Index < DeckSize.Num(); ++Index)
			{
				const FSimHeroState& Hero = Party.Heroes[Index];
				if (!Hero.IsAlive() || DeckSize[Index] <= 0)
				{
					continue;
				}
				Result.DayEndHeroes++;
				Result.DayEndExhaustedPercent += 100.0 * Hero.Exhausted.Num() / DeckSize[Index];
				Result.DayEndStruggling += Hero.Exhausted.Num() * 2 >= DeckSize[Index] ? 1 : 0;
			}
		}
		bool bHaveKey = false;
		bool bNextFightSurprise = false;
		bool bEnded = false;

		FSiteRun(const FSimContent& InContent, const FSimUtilityContent& InUtility, const FSimSite& InSite, const FSimSiteTemplate* InTemplate,
			const FSimSiteRunOptions& InOptions, ISimController& InParty, ISimController& InEnemy)
			: Content(InContent), Utility(InUtility), Site(InSite), Template(InTemplate), Options(InOptions), PartyController(InParty), EnemyController(InEnemy)
		{
		}

		int32 PartyHPPercent() const
		{
			int32 HP = 0, Max = 0;
			for (const FSimHeroState& Hero : Party.Heroes)
			{
				if (Hero.IsAlive())
				{
					HP += Hero.HP;
					Max += Hero.MaxHP(Options.Rules);
				}
			}
			return Max > 0 ? 100 * HP / Max : 0;
		}

		bool AnyHeroBelowHalf() const
		{
			for (const FSimHeroState& Hero : Party.Heroes)
			{
				if (Hero.IsAlive() && Hero.HP * 2 < Hero.MaxHP(Options.Rules))
				{
					return true;
				}
			}
			return false;
		}

		FSimCheckResult Check(ESimCheckKind Kind, std::initializer_list<const TCHAR*> Skills, int32 DC, int32 Stakes, bool bGroup = false, bool bPassive = false)
		{
			FSimCheck Spec;
			Spec.Kind = Kind;
			for (const TCHAR* Skill : Skills)
			{
				Spec.Skills.Add(FName(Skill));
			}
			Spec.DC = DC;
			Spec.Stakes = Stakes;
			Spec.bGroup = bGroup;
			Spec.bPassive = bPassive;
			const FSimCheckResult Out = SimChecks::Resolve(Utility, Sheets, Party, Spec, Options.Policy, Rng);
			if (!bPassive)
			{
				Result.CheckAttempts[static_cast<int32>(Kind)]++;
				Result.CheckPasses[static_cast<int32>(Kind)] += Out.bPassed ? 1 : 0;
			}
			for (const TPair<int32, FName>& Played : Out.CardsPlayed)
			{
				Result.CardsPlayed.FindOrAdd(Played.Value)++;
				Result.UtilityCardsPlayed++;
			}
			if (Out.bNoisy)
			{
				Noise();
			}
			return Out;
		}

		/** Damage outside a fight: a hero at 0 is up again on 1 HP with an injury, or dies at the injury limit. */
		void Hurt(int32 HeroIndex, int32 Amount)
		{
			FSimHeroState& Hero = Party.Heroes[HeroIndex];
			if (!Hero.IsAlive() || Amount <= 0)
			{
				return;
			}
			Result.TrapDamage += FMath::Min(Amount, Hero.HP);
			Hero.HP -= Amount;
			if (Hero.HP <= 0)
			{
				Result.Downs++;
				Hero.TimesDowned++;
				if (Hero.Injuries >= Options.Rules.InjuryLimit)
				{
					Hero.bDead = true;
					Hero.HP = 0;
					Result.Deaths++;
				}
				else
				{
					Hero.Injuries++;
					Hero.HP = FMath::Min(1, Hero.MaxHP(Options.Rules));
				}
			}
		}

		int32 RandomLivingHero()
		{
			TArray<int32> Living;
			for (int32 Index = 0; Index < Party.Heroes.Num(); ++Index)
			{
				if (Party.Heroes[Index].IsAlive())
				{
					Living.Add(Index);
				}
			}
			return Living.Num() > 0 ? Living[Rng.RangeInclusive(0, Living.Num() - 1)] : INDEX_NONE;
		}

		void SpringTrap(int32 Dice, int32 Victim)
		{
			Result.TrapsSprung++;
			// Half the traps catch one hero for the full dice, the rest hit everyone for half.
			if (Rng.RangeInclusive(0, 1) == 0 && Victim != INDEX_NONE)
			{
				Hurt(Victim, FSimRange::Steps(FMath::Max(1, Dice), 6).RollWhole(Rng));
			}
			else
			{
				for (int32 Index = 0; Index < Party.Heroes.Num(); ++Index)
				{
					Hurt(Index, SimRange::Whole(FSimRange::Steps(FMath::Max(1, Dice), 6).Roll(Rng) * 0.5));
				}
			}
		}

		/** Spot, then disarm or dodge. True if the trap was dealt with. */
		bool FaceTrap(int32 SpotDC, int32 DisarmDC, int32 Dice, bool bChest, int32 Victim)
		{
			Result.Traps++;
			bool bSpotted = Check(ESimCheckKind::Spot, { TEXT("perception") }, SpotDC, 0, false, true).bPassed;
			if (!bSpotted)
			{
				bSpotted = Check(ESimCheckKind::Spot, { TEXT("perception"), TEXT("investigation") }, SpotDC, 2).bPassed;
			}
			if (!bSpotted)
			{
				SpringTrap(Dice, Victim);
				return false;
			}
			// A chest trap has to be disarmed; a room trap can be disarmed or dodged round.
			FSimCheck Disarm;
			Disarm.Kind = ESimCheckKind::Disarm;
			Disarm.Skills = { FName(TEXT("sleight_of_hand")) };
			Disarm.DC = DisarmDC;
			FSimCheck Dodge;
			Dodge.Kind = ESimCheckKind::Obstacle;
			Dodge.Skills = { FName(TEXT("acrobatics")), FName(TEXT("athletics")) };
			Dodge.DC = DisarmDC;
			Dodge.bGroup = true;
			int32 BestDisarm = MIN_int32, BestDodge = MIN_int32;
			for (int32 Index = 0; Index < Sheets.Num(); ++Index)
			{
				if (Party.Heroes[Index].IsAlive())
				{
					BestDisarm = FMath::Max(BestDisarm, SimChecks::BestModifier(Utility, Sheets[Index], Disarm));
				}
			}
			const bool bDisarm = bChest || BestDisarm >= DisarmDC - 12;
			const FSimCheckResult Out = bDisarm
				? Check(ESimCheckKind::Disarm, { TEXT("sleight_of_hand") }, DisarmDC, 2)
				: Check(ESimCheckKind::Obstacle, { TEXT("acrobatics"), TEXT("athletics") }, DisarmDC, 2, true);
			(void)BestDodge;
			if (!Out.bPassed)
			{
				SpringTrap(Dice, Out.HeroIndex != INDEX_NONE ? Out.HeroIndex : Victim);
				return false;
			}
			return true;
		}

		void Noise()
		{
			if (Template && Rng.RangeInclusive(1, 100) <= Template->WanderPercent)
			{
				const FSimSiteLevelPool* Pool = SitePool(*Template, Site.Level);
				if (Pool && Pool->Fights.Num() > 0)
				{
					Result.Wandering++;
					Fight(SitePick(Pool->Fights, Rng), false, false, ESimRoomRole::Entrance);
				}
			}
		}

		/** One fight with the campaign rules. Surprise for the party removes one more regular enemy; for the enemy, enemies keep full HP. */
		void Fight(FName Scenario, bool bPartySurprise, bool bEnemySurprise, ESimRoomRole Role = ESimRoomRole::Fight,
			int32 ExtraRemoved = 0, int32 HPPercentMod = 100)
		{
			if (bEnded || Scenario.IsNone())
			{
				return;
			}
			FSimCampaignRules Rules = SimSite::TuneRules(Options.Encounters, Options.PartyScaling, Scenario, Options.Rules);
			Rules.EnemiesRemoved += (bPartySurprise ? 1 : 0) + ExtraRemoved;
			Rules.EnemyHPPercent = FMath::Max(1, (Rules.EnemyHPPercent * HPPercentMod + 50) / 100);
			if (bEnemySurprise)
			{
				// Caught off guard: enemies a quarter tougher (80% campaign HP back to 100%).
				Rules.EnemyHPPercent = (Rules.EnemyHPPercent * 125 + 50) / 100;
			}
			FSimState State;
			TArray<FString> Errors;
			const uint64 FightSeed = Seed * 1000 + static_cast<uint64>(FightCount++);
			if (!FSimScenarioBuilder::Build(Content, Scenario, FightSeed, Party.LivingTemplateIds(), State, Errors))
			{
				Result.Errors.Append(Errors);
				bEnded = true;
				return;
			}
			FString Error;
			if (!SimCampaign::ApplyToFight(Party, Rules, State, Error))
			{
				Result.Errors.Add(Error);
				bEnded = true;
				return;
			}
			NoteDeckSizes(State);
			FSimFightRunner::FOptions RunOptions;
			RunOptions.MaxRounds = Options.MaxRounds;
			RunOptions.bKeepEvents = Rules.bExhaustCards;
			const FSimFightResult FightResult = FSimFightRunner::Run(State, Content, PartyController, EnemyController, RunOptions);
			FSimAfterFight After = SimCampaign::ReadFromFight(Party, Rules, State, FightResult.Winner);
			Result.CardsExhausted += SimCampaign::ExhaustPlayedCards(Party, Rules, State, FightResult.Events);
			SimCampaign::AfterBattleHealing(Party, Rules, Content, State, After);
			Result.Fights++;
			FightsSinceCamp++;
			Result.FightsByRole[static_cast<int32>(Role)]++;
			Result.WinsByRole[static_cast<int32>(Role)] += FightResult.Winner == ESimTeam::Party ? 1 : 0;
			Result.Downs += After.Downed.Num();
			Result.Deaths += After.Died.Num();
			if (FightResult.Winner == ESimTeam::Party)
			{
				Result.FightsWon++;
				Result.FightLoot++;
			}
			if (Party.IsWiped())
			{
				Result.EndRole = Role;
				Result.Outcome = ESimSiteOutcome::Wiped;
				bEnded = true;
				return;
			}
			MaybeRest();
		}

		double ExhaustedPerHero() const
		{
			int32 Living = 0, Exhausted = 0;
			for (const FSimHeroState& Hero : Party.Heroes)
			{
				if (Hero.IsAlive())
				{
					++Living;
					Exhausted += Hero.Exhausted.Num();
				}
			}
			return Living > 0 ? static_cast<double>(Exhausted) / Living : 0.0;
		}

		bool LowOnCards() const
		{
			return Options.RestExhaustedPerHero > 0 && ExhaustedPerHero() >= Options.RestExhaustedPerHero;
		}

		/**
		 * Makes camp inside the site instead of turning back (CampsPerSite): a wandering fight first on CampAmbushPercent, then a
		 * long rest. False if no camp is left or too few heroes stand to hold one.
		 */
		bool TryCamp(bool bCadence = false)
		{
			if ((!bCadence && Result.Camps >= Options.CampsPerSite) || Party.CountLiving() * 2 < Party.Heroes.Num())
			{
				return false;
			}
			if (Template && Rng.RangeInclusive(1, 100) <= Options.CampAmbushPercent)
			{
				const FSimSiteLevelPool* Pool = SitePool(*Template, Site.Level);
				if (Pool && Pool->Fights.Num() > 0)
				{
					Result.Wandering++;
					Fight(SitePick(Pool->Fights, Rng), false, false, ESimRoomRole::Entrance);
					if (bEnded)
					{
						return true;
					}
				}
			}
			NoteDayEnd();
			SimCampaign::Camp(Party, Options.Rules);
			Result.Camps++;
			FightsSinceCamp = 0;
			return true;
		}

		/** Turn back here? First the day's camp when the cadence calls for it, then a camp in the site instead of turning back. */
		bool MustRetreat()
		{
			if (Options.LongRestAfterFights > 0 && FightsSinceCamp >= Options.LongRestAfterFights)
			{
				TryCamp(true);
				if (bEnded)
				{
					return false;
				}
			}
			return ShouldRetreat() && !TryCamp();
		}

		void MaybeRest()
		{
			if (Party.ShortRestsToday < Options.Rules.ShortRestsPerDay && (PartyHPPercent() < Options.RestBelowPercent || AnyHeroBelowHalf() || LowOnCards()))
			{
				FString Error;
				if (SimCampaign::ShortRest(Party, Options.Rules, Error))
				{
					Result.ShortRests++;
				}
			}
		}

		bool ShouldRetreat() const
		{
			const int32 Living = Party.CountLiving();
			if (Living * 2 < Party.Heroes.Num())
			{
				return true;
			}
			return PartyHPPercent() < Options.RetreatBelowPercent && Party.ShortRestsToday >= Options.Rules.ShortRestsPerDay;
		}

		/** Opens the door into Room. False if it stays shut. */
		bool OpenDoor(const FSimSiteRoom& Room)
		{
			if (Room.DoorDC <= 0)
			{
				return true;
			}
			Result.LockedDoors++;
			if (Room.bKeyDoor && bHaveKey)
			{
				Result.DoorsOpened++;
				return true;
			}
			const int32 Stakes = Room.bMainPath ? 2 : 1;
			if (Check(ESimCheckKind::Lock, { TEXT("sleight_of_hand") }, Room.DoorDC, Stakes).bPassed)
			{
				Result.DoorsOpened++;
				return true;
			}
			// Force it: Athletics, harder, and loud. A main-path door can be worked at again, each try loud too.
			const int32 Tries = Room.bMainPath ? 3 : 1;
			for (int32 Try = 0; Try < Tries && !bEnded; ++Try)
			{
				const FSimCheckResult Forced = Check(ESimCheckKind::Lock, { TEXT("athletics"), TEXT("sleight_of_hand") }, Room.DoorDC + 2 - Try, Stakes);
				Noise();
				if (Forced.bPassed)
				{
					Result.DoorsOpened++;
					return true;
				}
			}
			return false;
		}

		void PlayRoom(const FSimSiteRoom& Room)
		{
			Result.RoomsVisited++;
			switch (Room.Role)
			{
			case ESimRoomRole::Fight:
			case ESimRoomRole::Elite:
			case ESimRoomRole::Boss:
			{
				bool bPartySurprise = bNextFightSurprise;
				bool bEnemySurprise = false;
				bNextFightSurprise = false;
				if (Options.bSneak && !bPartySurprise)
				{
					const int32 DC = SiteDC(Room.Role == ESimRoomRole::Fight ? Template->DCMedium : Template->DCHard, Site.Level);
					const FSimCheckResult Sneak = Check(ESimCheckKind::Stealth, { TEXT("stealth") }, DC, Room.Role == ESimRoomRole::Fight ? 1 : 2, true);
					// Everyone passes: slip past an ordinary fight. Half pass: the party gets the drop. Under a fifth: the enemy does.
					// By share of the party, so odd sizes aren't punished: with 5 heroes, 2 passes is a coin flip for the drop (2.5 is
					// half), and enemies get the drop on 0 passes as with 4 (the old "two short of half" let 1 pass of 5 be ambushed).
					const int32 Living = Party.CountLiving();
					const int32 Passes = Sneak.Margin + (Living + 1) / 2;
					const bool bEveryone = Passes >= Living;
					if (Room.Role == ESimRoomRole::Fight && bEveryone)
					{
						Result.Sneaked++;
						break;
					}
					bPartySurprise = Passes * 2 > Living || (Passes * 2 == Living - 1 && Rng.RangeInclusive(0, 1) == 1) || Passes * 2 == Living;
					bEnemySurprise = Passes * 5 < Living;
				}
				int32 ExtraRemoved = 0;
				int32 HPPercentMod = 100;
				const FSimEncounterTuning* Tuning = Options.Encounters.Find(Room.Scenario);
				const bool bTalkable = !Tuning || Tuning->bParley;
				if (Options.bParley && bTalkable && !bEnemySurprise && Room.Role != ESimRoomRole::Boss)
				{
					// Talk, bribe or bluff them down. An ordinary fight is avoided; an elite's leader keeps fighting, with fewer guards.
					const bool bElite = Room.Role == ESimRoomRole::Elite;
					const int32 DC = SiteDC(bElite ? Template->DCHard : Template->DCMedium, Site.Level);
					if (Check(ESimCheckKind::Social, { TEXT("persuasion"), TEXT("intimidation"), TEXT("deception") }, DC, 1).bPassed)
					{
						if (!bElite)
						{
							Result.Parleyed++;
							break;
						}
						Result.ElitesThinned++;
						ExtraRemoved = 1;
					}
					if (bEnded)
					{
						break;
					}
				}
				if (Options.bPrepare && Room.Role != ESimRoomRole::Fight && !bEnemySurprise)
				{
					const int32 DC = SiteDC(Template->DCMedium, Site.Level);
					if (Check(ESimCheckKind::Survival, { TEXT("survival"), TEXT("investigation"), TEXT("sleight_of_hand") }, DC, 1).bPassed)
					{
						Result.Prepared++;
						bPartySurprise = true;
						HPPercentMod = Options.PrepareHPPercent;
					}
					if (bEnded)
					{
						break;
					}
				}
				Fight(Room.Scenario, bPartySurprise, bEnemySurprise, Room.Role, ExtraRemoved, HPPercentMod);
				if (!bEnded && Room.Role == ESimRoomRole::Boss)
				{
					Result.bBossBeaten = true;
				}
				break;
			}
			case ESimRoomRole::Treasure:
			{
				Result.Chests++;
				const int32 Opener = RandomLivingHero();
				if (Room.ChestTrapDC > 0 && !FaceTrap(Room.TrapSpotDC, Room.TrapDisarmDC, Room.TrapDamageDice, true, Opener))
				{
					// Sprung, but the chest can still be opened.
				}
				bool bOpen = Room.ChestLockDC <= 0;
				if (!bOpen)
				{
					bOpen = Check(ESimCheckKind::Lock, { TEXT("sleight_of_hand") }, Room.ChestLockDC, 1).bPassed;
					if (!bOpen)
					{
						bOpen = Check(ESimCheckKind::Lock, { TEXT("athletics") }, Room.ChestLockDC + 2, 0).bPassed;
						Noise();
					}
				}
				Result.ChestsOpened += bOpen ? 1 : 0;
				break;
			}
			case ESimRoomRole::Trap:
				FaceTrap(Room.TrapSpotDC, Room.TrapDisarmDC, Room.TrapDamageDice, false, RandomLivingHero());
				break;
			case ESimRoomRole::Event:
				PlayEvent(Room);
				break;
			case ESimRoomRole::Rest:
				// A safe corner: a short rest that doesn't count against the day's two.
				if (PartyHPPercent() < 90)
				{
					const int32 Used = Party.ShortRestsToday;
					Party.ShortRestsToday = 0;
					FString Error;
					if (SimCampaign::ShortRest(Party, Options.Rules, Error))
					{
						Result.ShortRests++;
					}
					Party.ShortRestsToday = Used;
				}
				break;
			default:
				break;
			}
			if (bEnded)
			{
				return;
			}
			if (Room.CacheDC > 0)
			{
				Result.Caches++;
				Result.CachesFound += Check(ESimCheckKind::Search, { TEXT("perception"), TEXT("investigation") }, Room.CacheDC, 0).bPassed ? 1 : 0;
			}
			if (Room.bHoldsKey)
			{
				bHaveKey = true;
			}
		}

		void PlayEvent(const FSimSiteRoom& Room)
		{
			bool bPassed = false;
			switch (Room.Event)
			{
			case ESimSiteEvent::Captive:
				bPassed = Check(ESimCheckKind::Social, { TEXT("persuasion"), TEXT("intimidation"), TEXT("deception") }, Room.EventDC, 1).bPassed;
				if (bPassed)
				{
					Result.EventLoot++;
				}
				else
				{
					Noise();
				}
				break;
			case ESimSiteEvent::Shrine:
				bPassed = Check(ESimCheckKind::Lore, { TEXT("lore"), TEXT("insight") }, Room.EventDC, 1).bPassed;
				for (int32 Index = 0; Index < Party.Heroes.Num(); ++Index)
				{
					FSimHeroState& Hero = Party.Heroes[Index];
					if (!Hero.IsAlive())
					{
						continue;
					}
					if (bPassed)
					{
						const int32 Max = Hero.MaxHP(Options.Rules);
						Hero.HP = FMath::Min(Max, Hero.HP + (Max * 15 + 99) / 100);
					}
				}
				if (!bPassed)
				{
					Hurt(RandomLivingHero(), FSimRange::Steps(FMath::Max(1, Room.TrapSpotDC > 0 ? Room.TrapDamageDice : 1 + Site.Level / 2), 6).RollWhole(Rng));
				}
				break;
			case ESimSiteEvent::Chasm:
				bPassed = Check(ESimCheckKind::Obstacle, { TEXT("athletics"), TEXT("acrobatics") }, Room.EventDC, 2, true).bPassed;
				if (!bPassed)
				{
					for (int32 Index = 0; Index < Party.Heroes.Num(); ++Index)
					{
						Hurt(Index, FSimRange(1.0, 6.0).RollWhole(Rng) + Site.Level / 2);
					}
				}
				break;
			case ESimSiteEvent::Tracks:
				bPassed = Check(ESimCheckKind::Survival, { TEXT("survival"), TEXT("perception") }, Room.EventDC, 1).bPassed;
				bNextFightSurprise = bNextFightSurprise || bPassed;
				break;
			default:
				break;
			}
			Result.EventsPassed += bPassed ? 1 : 0;
			Result.EventsFailed += bPassed ? 0 : 1;
		}

		/** Walks a branch from its first room. Stops at a shut door. */
		void PlayBranch(int32 First)
		{
			int32 Current = First;
			while (Current != INDEX_NONE && !bEnded)
			{
				if (MustRetreat() || bEnded)
				{
					if (!bEnded)
					{
						Result.Outcome = ESimSiteOutcome::Retreated;
						bEnded = true;
					}
					return;
				}
				const FSimSiteRoom& Room = Site.Rooms[Current];
				if (!OpenDoor(Room) || bEnded)
				{
					return;
				}
				PlayRoom(Room);
				const TArray<int32> Next = Site.Children(Current);
				Current = Next.Num() > 0 ? Next[0] : INDEX_NONE;
			}
		}

		bool BranchHoldsKey(int32 First) const
		{
			for (int32 Current = First; Current != INDEX_NONE;)
			{
				if (Site.Rooms[Current].bHoldsKey)
				{
					return true;
				}
				const TArray<int32> Next = Site.Children(Current);
				Current = Next.Num() > 0 ? Next[0] : INDEX_NONE;
			}
			return false;
		}

		void Play()
		{
			Result.RoomsTotal = Site.Rooms.Num();
			int32 Current = 0;
			Result.RoomsVisited++; // the entrance
			while (!bEnded)
			{
				// Side branches off this room first, then onward along the main path.
				int32 NextMain = INDEX_NONE;
				for (const int32 Child : Site.Children(Current))
				{
					if (Site.Rooms[Child].bMainPath)
					{
						NextMain = Child;
						continue;
					}
					const bool bKeyBranch = BranchHoldsKey(Child);
					if (bKeyBranch || PartyHPPercent() >= Options.ExploreAbovePercent)
					{
						PlayBranch(Child);
					}
					if (bEnded)
					{
						return;
					}
				}
				if (NextMain == INDEX_NONE)
				{
					Result.Outcome = Result.bBossBeaten ? ESimSiteOutcome::Cleared : ESimSiteOutcome::Retreated;
					return;
				}
				if (MustRetreat())
				{
					Result.Outcome = ESimSiteOutcome::Retreated;
					return;
				}
				if (bEnded)
				{
					return;
				}
				const FSimSiteRoom& Room = Site.Rooms[NextMain];
				if (Room.Role == ESimRoomRole::Boss && Options.BossReadyPercent > 0 && PartyHPPercent() < Options.BossReadyPercent)
				{
					if (Party.ShortRestsToday < Options.Rules.ShortRestsPerDay)
					{
						FString Error;
						if (SimCampaign::ShortRest(Party, Options.Rules, Error))
						{
							Result.ShortRests++;
						}
					}
					if (PartyHPPercent() < Options.BossReadyPercent && !TryCamp())
					{
						Result.Outcome = ESimSiteOutcome::Retreated;
						return;
					}
					if (bEnded)
					{
						return;
					}
				}
				if (!OpenDoor(Room))
				{
					Result.Outcome = ESimSiteOutcome::Blocked;
					return;
				}
				if (bEnded)
				{
					return;
				}
				PlayRoom(Room);
				if (bEnded)
				{
					return;
				}
				if (Room.Role == ESimRoomRole::Boss)
				{
					Result.Outcome = ESimSiteOutcome::Cleared;
					return;
				}
				Current = NextMain;
			}
		}
	};

	double SitePct(double Part, double Whole)
	{
		return Whole > 0.0 ? 100.0 * Part / Whole : 0.0;
	}
}

namespace SimSite
{
	const TCHAR* ToString(ESimRoomRole Role)
	{
		const int32 Index = static_cast<int32>(Role);
		return Index >= 0 && Index < static_cast<int32>(ESimRoomRole::Count) ? SiteRoleNames[Index] : TEXT("?");
	}

	TCHAR Glyph(ESimRoomRole Role)
	{
		const int32 Index = static_cast<int32>(Role);
		return Index >= 0 && Index < static_cast<int32>(ESimRoomRole::Count) ? SiteRoleGlyphs[Index] : TEXT('?');
	}

	const TCHAR* ToString(ESimSiteEvent Event)
	{
		const int32 Index = static_cast<int32>(Event);
		return Index >= 0 && Index < static_cast<int32>(ESimSiteEvent::Count) ? SiteEventNames[Index] : TEXT("?");
	}

	bool Parse(const FString& Text, ESimRoomRole& OutRole)
	{
		for (int32 Index = 0; Index < static_cast<int32>(ESimRoomRole::Count); ++Index)
		{
			if (Text.Equals(SiteRoleNames[Index], ESearchCase::IgnoreCase))
			{
				OutRole = static_cast<ESimRoomRole>(Index);
				return true;
			}
		}
		return false;
	}

	bool Parse(const FString& Text, ESimSiteEvent& OutEvent)
	{
		for (int32 Index = 1; Index < static_cast<int32>(ESimSiteEvent::Count); ++Index)
		{
			if (Text.Equals(SiteEventNames[Index], ESearchCase::IgnoreCase))
			{
				OutEvent = static_cast<ESimSiteEvent>(Index);
				return true;
			}
		}
		return false;
	}

	bool Validate(const FSimContent& Content, const FSimSiteTemplate& Template, const FSimSite& Site, TArray<FString>& OutErrors)
	{
		const int32 Start = OutErrors.Num();
		const FString Where = FString::Printf(TEXT("site %s seed %llu"), *Template.Id.ToString(), static_cast<unsigned long long>(Site.Seed));
		if (Site.BossRoom == INDEX_NONE || !Site.Rooms.IsValidIndex(Site.BossRoom) || !Site.Rooms[Site.BossRoom].bMainPath)
		{
			OutErrors.Add(Where + TEXT(": no boss room on the main path"));
			return false;
		}
		const int32 Fights = Site.CountRole(ESimRoomRole::Fight) + Site.CountRole(ESimRoomRole::Elite);
		if (Fights < Template.MinFights || Fights > Template.MaxFights)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: %d fights, outside %d to %d"), *Where, Fights, Template.MinFights, Template.MaxFights));
		}
		if (Site.CountRole(ESimRoomRole::Elite) > Template.MaxElites)
		{
			OutErrors.Add(Where + TEXT(": too many elites"));
		}
		// The key must be reachable without passing its own door: walk up from the key to the main path.
		int32 KeyRoom = INDEX_NONE;
		int32 DoorRoom = INDEX_NONE;
		for (const FSimSiteRoom& Room : Site.Rooms)
		{
			KeyRoom = Room.bHoldsKey ? Room.Index : KeyRoom;
			DoorRoom = Room.bKeyDoor ? Room.Index : DoorRoom;
			if (SiteIsFight(Room.Role) || Room.Role == ESimRoomRole::Boss)
			{
				const FSimScenarioDef* Scenario = Content.FindScenario(Room.Scenario);
				if (!Scenario)
				{
					OutErrors.Add(FString::Printf(TEXT("%s: room %d has no scenario '%s'"), *Where, Room.Index, *Room.Scenario.ToString()));
				}
			}
		}
		if ((KeyRoom == INDEX_NONE) != (DoorRoom == INDEX_NONE))
		{
			OutErrors.Add(Where + TEXT(": a key without its door, or a door without its key"));
		}
		else if (KeyRoom != INDEX_NONE)
		{
			int32 Junction = KeyRoom;
			while (Junction != INDEX_NONE && !Site.Rooms[Junction].bMainPath)
			{
				Junction = Site.Rooms[Junction].Parent;
			}
			if (Junction == INDEX_NONE || Site.Rooms[Junction].Depth >= Site.Rooms[DoorRoom].Depth)
			{
				OutErrors.Add(Where + TEXT(": the key lies past its own door"));
			}
		}
		return OutErrors.Num() == Start;
	}

	bool Generate(const FSimContent& Content, const FSimSiteTemplate& Template, int32 Level, uint64 Seed, FSimSite& OutSite, TArray<FString>& OutErrors)
	{
		TArray<FString> LastErrors;
		for (int32 Attempt = 0; Attempt < SiteMaxAttempts; ++Attempt)
		{
			FSimRng Rng(Seed * 64 + static_cast<uint64>(Attempt), SiteGenStream);
			FSimSite Site;
			Site.Template = Template.Id;
			Site.Level = Level;
			Site.Seed = Seed;
			Site.Attempts = Attempt + 1;
			SiteBuild(Template, Level, Rng, Site);
			LastErrors.Reset();
			if (Validate(Content, Template, Site, LastErrors))
			{
				OutSite = Site;
				return true;
			}
		}
		OutErrors.Add(FString::Printf(TEXT("site %s: no valid layout in %d attempts"), *Template.Id.ToString(), SiteMaxAttempts));
		OutErrors.Append(LastErrors);
		return false;
	}

	FString Preview(const FSimSite& Site)
	{
		int32 MinX = 0, MaxX = 0, MinY = 0, MaxY = 0;
		for (const FSimSiteRoom& Room : Site.Rooms)
		{
			if (Room.bPlaced)
			{
				MinX = FMath::Min(MinX, Room.Cell.X);
				MaxX = FMath::Max(MaxX, Room.Cell.X);
				MinY = FMath::Min(MinY, Room.Cell.Y);
				MaxY = FMath::Max(MaxY, Room.Cell.Y);
			}
		}
		// Each room is "[G]" at column 4x; a horizontal door sits at 4x+3, a vertical one on the odd row between.
		const int32 Width = (MaxX - MinX) * 4 + 3;
		const int32 Height = (MaxY - MinY) * 2 + 1;
		TArray<TArray<TCHAR>> Lines;
		Lines.SetNum(Height);
		for (TArray<TCHAR>& Line : Lines)
		{
			Line.Init(TEXT(' '), Width);
		}
		auto Put = [&Lines](int32 Row, int32 Col, TCHAR Char)
		{
			if (Lines.IsValidIndex(Row) && Lines[Row].IsValidIndex(Col))
			{
				Lines[Row][Col] = Char;
			}
		};
		for (const FSimSiteRoom& Room : Site.Rooms)
		{
			if (!Room.bPlaced)
			{
				continue;
			}
			const int32 Row = (Room.Cell.Y - MinY) * 2;
			const int32 Col = (Room.Cell.X - MinX) * 4;
			Put(Row, Col, Room.bHoldsKey ? TEXT('{') : TEXT('['));
			Put(Row, Col + 1, Glyph(Room.Role));
			Put(Row, Col + 2, Room.bHoldsKey ? TEXT('}') : TEXT(']'));
			if (Room.Parent == INDEX_NONE || !Site.Rooms[Room.Parent].bPlaced)
			{
				continue;
			}
			const FSimSiteRoom& Parent = Site.Rooms[Room.Parent];
			const TCHAR Door = Room.bKeyDoor ? TEXT('K') : (Room.DoorDC > 0 ? TEXT('#') : TEXT('-'));
			if (Parent.Cell.Y == Room.Cell.Y)
			{
				const int32 Left = FMath::Min(Parent.Cell.X, Room.Cell.X);
				Put(Row, (Left - MinX) * 4 + 3, Door);
			}
			else
			{
				const int32 Top = FMath::Min(Parent.Cell.Y, Room.Cell.Y);
				Put((Top - MinY) * 2 + 1, Col + 1, Room.bKeyDoor ? TEXT('K') : (Room.DoorDC > 0 ? TEXT('#') : TEXT('|')));
			}
		}
		FString Out;
		for (const TArray<TCHAR>& Line : Lines)
		{
			int32 End = Line.Num();
			while (End > 0 && Line[End - 1] == TEXT(' '))
			{
				--End;
			}
			for (int32 Col = 0; Col < End; ++Col)
			{
				Out.AppendChar(Line[Col]);
			}
			Out += TEXT("\n");
		}
		Out += TEXT("\nLegend: E entrance, F fight, X elite, T treasure, ^ trap, ? event, R rest, . empty, B boss; {} holds the key; # locked door, K the key's door.\n\n");
		for (const FSimSiteRoom& Room : Site.Rooms)
		{
			FString Line = FString::Printf(TEXT("%2d %-8s depth %d %s"), Room.Index, ToString(Room.Role), Room.Depth,
				Room.bMainPath ? TEXT("main") : *FString::Printf(TEXT("branch %d"), Room.Branch));
			if (Room.DoorDC > 0)
			{
				Line += FString::Printf(TEXT(", door %s DC %d"), Room.bKeyDoor ? TEXT("(key)") : TEXT("locked"), Room.DoorDC);
			}
			if (!Room.Scenario.IsNone())
			{
				Line += FString::Printf(TEXT(", %s"), *Room.Scenario.ToString());
			}
			if (Room.Role == ESimRoomRole::Treasure)
			{
				Line += Room.ChestLockDC > 0 ? FString::Printf(TEXT(", chest locked DC %d"), Room.ChestLockDC) : FString(TEXT(", chest"));
				Line += Room.ChestTrapDC > 0 ? FString::Printf(TEXT(", trapped (spot %d, disarm %d, %d-%d)"), Room.TrapSpotDC, Room.TrapDisarmDC, Room.TrapDamageDice, 6 * Room.TrapDamageDice) : FString();
			}
			if (Room.Role == ESimRoomRole::Trap)
			{
				Line += FString::Printf(TEXT(", spot %d, disarm %d, %d-%d"), Room.TrapSpotDC, Room.TrapDisarmDC, Room.TrapDamageDice, 6 * Room.TrapDamageDice);
			}
			if (Room.Event != ESimSiteEvent::None)
			{
				Line += FString::Printf(TEXT(", %s DC %d"), ToString(Room.Event), Room.EventDC);
			}
			if (Room.CacheDC > 0)
			{
				Line += FString::Printf(TEXT(", hidden cache DC %d"), Room.CacheDC);
			}
			if (Room.bHoldsKey)
			{
				Line += TEXT(", key");
			}
			Out += Line + TEXT("\n");
		}
		return Out;
	}

	FSimSiteRunResult Run(const FSimContent& Content, const FSimUtilityContent& Utility, const FSimSiteTemplate& Template, const FSimSite& Site,
		const TArray<FName>& PartyTemplates, const FSimSiteRunOptions& Options, uint64 Seed, ISimController& PartyController, ISimController& EnemyController)
	{
		// Enemies scale to the party that set out (FSimCampaignRules::PartySize); a hero lost on the way doesn't shrink them.
		FSimSiteRunOptions SizedOptions = Options;
		if (SizedOptions.Rules.PartySize <= 0)
		{
			SizedOptions.Rules.PartySize = PartyTemplates.Num();
		}
		FSiteRun Runner(Content, Utility, Site, &Template, SizedOptions, PartyController, EnemyController);
		Runner.Seed = Seed;
		Runner.Rng.Seed(Seed, SiteRunStream);
		if (!SimCampaign::CreateParty(Content, PartyTemplates, Site.Level, Seed, 0, SizedOptions.Rules, Runner.Party, Runner.Result.Errors))
		{
			return Runner.Result;
		}
		SimChecks::GiveUtilityDecks(Content, Utility, Runner.Party, SizedOptions.Rules);
		if (!SimChecks::BuildSheets(Content, Utility, Runner.Party, Site.Level, Runner.Sheets, Runner.Result.Errors))
		{
			return Runner.Result;
		}
		Runner.Play();
		FSimSiteRunResult& Result = Runner.Result;
		Result.HPEndPercent = Runner.PartyHPPercent();
		for (const FSimHeroState& Hero : Runner.Party.Heroes)
		{
			Result.InjuriesEnd += Hero.IsAlive() ? Hero.Injuries : 0;
		}
		return Result;
	}

	FSimCampaignRules TuneRules(const TMap<FName, FSimEncounterTuning>& Encounters, const FSimPartyScaling& Scaling, FName Scenario,
		const FSimCampaignRules& Base)
	{
		FSimCampaignRules Rules = Base;
		Scaling.FillIn(Rules);
		if (const FSimEncounterTuning* Tuning = Encounters.Find(Scenario))
		{
			Rules.EnemyHPPercent = FMath::Max(1, (Rules.EnemyHPPercent * FMath::Max(1, Tuning->HPPercent) + 50) / 100);
			Rules.EnemyAccuracyBonus += Tuning->Accuracy;
			Rules.EnemyDamageBonus += Tuning->Damage;
		}
		return Rules;
	}

	FSimExpeditionResult RunExpedition(const FSimContent& Content, const FSimUtilityContent& Utility,
		const FSimSiteTemplates& Templates, const TArray<FName>& PartyTemplates, const FSimExpeditionOptions& Options, uint64 Seed,
		ISimController& PartyController, ISimController& EnemyController)
	{
		FSimExpeditionResult Out;
		if (Options.Templates.Num() == 0 || PartyTemplates.Num() == 0)
		{
			Out.Errors.Add(TEXT("Expedition: no site templates or no party"));
			return Out;
		}
		FSimSiteRunOptions SizedOptions = Options.Run;
		if (SizedOptions.Rules.PartySize <= 0)
		{
			SizedOptions.Rules.PartySize = PartyTemplates.Num();
		}
		if (SizedOptions.Encounters.Num() == 0 && !SizedOptions.PartyScaling.IsSet())
		{
			SizedOptions.Encounters = Templates.Encounters;
			SizedOptions.PartyScaling = Templates.ScalingFor(Options.Level);
		}
		FSimPartyState Party;
		if (!SimCampaign::CreateParty(Content, PartyTemplates, Options.Level, Seed, 1000000, SizedOptions.Rules, Party, Out.Errors))
		{
			return Out;
		}
		SimChecks::GiveUtilityDecks(Content, Utility, Party, SizedOptions.Rules);
		TArray<FSimHeroSheet> Sheets;
		if (!SimChecks::BuildSheets(Content, Utility, Party, Options.Level, Sheets, Out.Errors))
		{
			return Out;
		}
		FSimRng PickRng;
		PickRng.Seed(Seed, SiteRunStream + 1);
		const int32 Start = PickRng.RangeInclusive(0, Options.Templates.Num() - 1);
		int32 LivingAtWipe = 0;
		int32 FightsSinceCamp = 0;
		TArray<int32> DeckSize;

		while (Out.SitesCleared < Options.Sites && !Out.bWiped)
		{
			if (Out.Days >= Options.MaxDays)
			{
				Out.bOutOfDays = true;
				break;
			}
			const FName TemplateId = Options.Templates[(Start + Out.SitesCleared) % Options.Templates.Num()];
			const FSimSiteTemplate* Template = Templates.Find(TemplateId);
			if (!Template)
			{
				Out.Errors.Add(FString::Printf(TEXT("Expedition: unknown site template '%s'"), *TemplateId.ToString()));
				return Out;
			}
			const uint64 AttemptSeed = Seed * 131 + static_cast<uint64>(Out.Days) * 17 + 3;
			FSimSite Site;
			if (!Generate(Content, *Template, Options.Level, AttemptSeed, Site, Out.Errors))
			{
				return Out;
			}
			Out.Days += SizedOptions.LongRestAfterFights > 0 ? 0 : 1;
			FSiteRun Runner(Content, Utility, Site, Template, SizedOptions, PartyController, EnemyController);
			Runner.Seed = AttemptSeed;
			Runner.Rng.Seed(AttemptSeed, SiteRunStream);
			Runner.Party = Party;
			Runner.Sheets = Sheets;
			Runner.FightsSinceCamp = FightsSinceCamp;
			Runner.DeckSize = DeckSize;
			Runner.Play();
			FightsSinceCamp = Runner.FightsSinceCamp;
			DeckSize = Runner.DeckSize;
			if (Runner.Result.Errors.Num() > 0)
			{
				Out.Errors.Append(Runner.Result.Errors);
				return Out;
			}
			const int32 LivingBefore = Party.CountLiving();
			Party = Runner.Party;
			Out.Days += Runner.Result.Camps;
			Out.SiteCamps += Runner.Result.Camps;
			Out.LongRests += Runner.Result.Camps;
			Out.DayEndHeroes += Runner.Result.DayEndHeroes;
			Out.DayEndExhaustedPercent += Runner.Result.DayEndExhaustedPercent;
			Out.DayEndStruggling += Runner.Result.DayEndStruggling;
			Out.FightsLowDeck += Runner.Result.FightsLowDeck;
			Out.Fights += Runner.Result.Fights;
			Out.FightsWon += Runner.Result.FightsWon;
			Out.Avoided += Runner.Result.Sneaked + Runner.Result.Parleyed;
			Out.ShortRests += Runner.Result.ShortRests;
			if (Runner.Result.Outcome != ESimSiteOutcome::Wiped)
			{
				Out.DeathsOutsideWipe += LivingBefore - Party.CountLiving();
			}
			switch (Runner.Result.Outcome)
			{
			case ESimSiteOutcome::Cleared: ++Out.SitesCleared; break;
			case ESimSiteOutcome::Wiped: Out.bWiped = true; Out.WipedAtSite = Out.SitesCleared + 1; LivingAtWipe = LivingBefore; break;
			case ESimSiteOutcome::Blocked: ++Out.Blocked; break;
			default: ++Out.Retreats; break;
			}
			// With a day cadence the day runs on into the next site; a party that turned back or was shut out camps either way.
			const bool bCampNow = SizedOptions.LongRestAfterFights <= 0 || Runner.Result.Outcome != ESimSiteOutcome::Cleared
				|| FightsSinceCamp + 3 > SizedOptions.LongRestAfterFights; // the next site (about 3 fights) would run the day over
			if (!Out.bWiped && bCampNow)
			{
				FightsSinceCamp = 0;
				++Out.LongRests;
				for (int32 Index = 0; Index < Party.Heroes.Num() && Index < DeckSize.Num(); ++Index)
				{
					const FSimHeroState& Hero = Party.Heroes[Index];
					if (Hero.IsAlive() && DeckSize[Index] > 0)
					{
						Out.DayEndHeroes++;
						Out.DayEndExhaustedPercent += 100.0 * Hero.Exhausted.Num() / DeckSize[Index];
						Out.DayEndStruggling += Hero.Exhausted.Num() * 2 >= DeckSize[Index] ? 1 : 0;
					}
				}
				Out.Days += SizedOptions.LongRestAfterFights > 0 ? 1 : 0;
				SimCampaign::Camp(Party, SizedOptions.Rules);
				if (Options.bRecruitAtCamp && Party.CountLiving() < Party.Heroes.Num())
				{
					for (int32 Index = 0; Index < Party.Heroes.Num(); ++Index)
					{
						if (Party.Heroes[Index].IsAlive())
						{
							continue;
						}
						FSimPartyState Hired;
						if (!SimCampaign::CreateParty(Content, { Party.Heroes[Index].TemplateId }, Options.Level, AttemptSeed + 7 * static_cast<uint64>(Index), 0,
							SizedOptions.Rules, Hired, Out.Errors))
						{
							return Out;
						}
						Party.Heroes[Index] = Hired.Heroes[0];
						++Out.Recruits;
					}
					SimChecks::GiveUtilityDecks(Content, Utility, Party, SizedOptions.Rules);
					Sheets.Reset();
					if (!SimChecks::BuildSheets(Content, Utility, Party, Options.Level, Sheets, Out.Errors))
					{
						return Out;
					}
				}
			}
		}
		Out.bSurvived = !Out.bWiped && Out.SitesCleared >= Options.Sites;
		Out.HeroesLost = Out.DeathsOutsideWipe + LivingAtWipe;
		return Out;
	}

	FString RunBatch(const FSimContent& Content, const FSimUtilityContent& Utility, const FSimSiteTemplates& Templates,
		const FBatchOptions& Options, ISimController& PartyController, ISimController& EnemyController, TArray<FString>& OutErrors)
	{
		constexpr int32 KindCount = static_cast<int32>(ESimCheckKind::Count);
		FSimSiteRunOptions RunOptions = Options.Run;
		if (RunOptions.Encounters.Num() == 0 && !RunOptions.PartyScaling.IsSet())
		{
			RunOptions.Encounters = Templates.Encounters;
			RunOptions.PartyScaling = Templates.ScalingFor(Options.Level);
		}
		FString Text = FString::Printf(TEXT("# Site runs: party %s, level %d, %d runs per site from seed %llu\n\n"), *Options.PartyLabel, Options.Level,
			Options.Runs, static_cast<unsigned long long>(Options.Seed));
		Text += TEXT("Each run is one day: a fresh party (5 utility cards each, 2 short rests) enters a newly generated site and plays it to the boss, ");
		Text += TEXT("or until it retreats, wipes or meets a door it can't open. Campaign difficulty, card exhaustion and after-battle prayers are on.\n\n");

		FString Summary = TEXT("| Site | Cleared % | Retreated % | Wiped % | Blocked % | Rooms seen % | Fights | Won % | Sneaked | Wandering | Short rests | HP end % | Downs | Deaths |\n");
		Summary += TEXT("| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |\n");
		FString Checks = TEXT("| Site |");
		FString ChecksRule = TEXT("| --- |");
		for (int32 Kind = 0; Kind < KindCount; ++Kind)
		{
			Checks += FString::Printf(TEXT(" %s |"), SimChecks::ToString(static_cast<ESimCheckKind>(Kind)));
			ChecksRule += TEXT(" --- |");
		}
		Checks += TEXT("\n") + ChecksRule + TEXT("\n");
		FString Loot = TEXT("| Site | Chests opened | Caches found | Fight loot | Event loot | Traps sprung | Trap damage | Doors opened | Events passed | Utility cards played per hero | Combat cards exhausted per hero |\n");
		Loot += TEXT("| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |\n");
		FString Cards;
		FString Previews;
		FString FightTable = TEXT("| Site | Ordinary won % (per run) | Elite won % (per run) | Boss won % (reached %) | Wandering won % (per run) | Wipes in ordinary / elite / boss / wandering |\n");
		FightTable += TEXT("| --- | --- | --- | --- | --- | --- |\n");

		for (const FName TemplateId : Options.Templates)
		{
			const FSimSiteTemplate* Template = Templates.Find(TemplateId);
			if (!Template)
			{
				OutErrors.Add(FString::Printf(TEXT("Site: unknown template '%s'"), *TemplateId.ToString()));
				continue;
			}
			double N = 0, Outcomes[4] = {}, Rooms = 0, Fights = 0, Won = 0, Sneaked = 0, Wandering = 0, Rests = 0, HPEnd = 0, Downs = 0, Deaths = 0;
			double Attempts[KindCount] = {}, Passes[KindCount] = {};
			double Chests = 0, Opened = 0, Caches = 0, Found = 0, FightLoot = 0, EventLoot = 0, Traps = 0, Sprung = 0, TrapDamage = 0;
			double Locked = 0, DoorsOpened = 0, Events = 0, EventsPassed = 0, UtilityPlayed = 0, Exhausted = 0;
			TMap<FName, int32> CardUse;
			double RoleFights[static_cast<int32>(ESimRoomRole::Count)] = {}, RoleWins[static_cast<int32>(ESimRoomRole::Count)] = {};
			double WipeAt[static_cast<int32>(ESimRoomRole::Count)] = {};
			const double Heroes = FMath::Max(1, Options.Party.Num());
			for (int32 RunIndex = 0; RunIndex < Options.Runs; ++RunIndex)
			{
				const uint64 Seed = Options.Seed * 100000 + static_cast<uint64>(RunIndex);
				FSimSite Site;
				if (!Generate(Content, *Template, Options.Level, Seed, Site, OutErrors))
				{
					continue;
				}
				if (RunIndex == 0)
				{
					Previews += FString::Printf(TEXT("### %s (seed %llu)\n\n```\n%s```\n\n"), *Template->Name, static_cast<unsigned long long>(Seed), *Preview(Site));
				}
				const FSimSiteRunResult R = Run(Content, Utility, *Template, Site, Options.Party, RunOptions, Seed, PartyController, EnemyController);
				if (R.Errors.Num() > 0)
				{
					OutErrors.Append(R.Errors);
					continue;
				}
				N += 1;
				Outcomes[static_cast<int32>(R.Outcome)] += 1;
				Rooms += SitePct(R.RoomsVisited, R.RoomsTotal);
				Fights += R.Fights;
				Won += R.FightsWon;
				Sneaked += R.Sneaked;
				Wandering += R.Wandering;
				Rests += R.ShortRests;
				HPEnd += R.Outcome == ESimSiteOutcome::Wiped ? 0.0 : R.HPEndPercent;
				Downs += R.Downs;
				Deaths += R.Deaths;
				for (int32 Kind = 0; Kind < KindCount; ++Kind)
				{
					Attempts[Kind] += R.CheckAttempts[Kind];
					Passes[Kind] += R.CheckPasses[Kind];
				}
				Chests += R.Chests;
				Opened += R.ChestsOpened;
				Caches += R.Caches;
				Found += R.CachesFound;
				FightLoot += R.FightLoot;
				EventLoot += R.EventLoot;
				Traps += R.Traps;
				Sprung += R.TrapsSprung;
				TrapDamage += R.TrapDamage;
				Locked += R.LockedDoors;
				DoorsOpened += R.DoorsOpened;
				Events += R.EventsPassed + R.EventsFailed;
				EventsPassed += R.EventsPassed;
				UtilityPlayed += R.UtilityCardsPlayed;
				Exhausted += R.CardsExhausted;
				for (const TPair<FName, int32>& Pair : R.CardsPlayed)
				{
					CardUse.FindOrAdd(Pair.Key) += Pair.Value;
				}
				for (int32 Role = 0; Role < static_cast<int32>(ESimRoomRole::Count); ++Role)
				{
					RoleFights[Role] += R.FightsByRole[Role];
					RoleWins[Role] += R.WinsByRole[Role];
				}
				if (R.Outcome == ESimSiteOutcome::Wiped && R.EndRole != ESimRoomRole::Count)
				{
					WipeAt[static_cast<int32>(R.EndRole)] += 1;
				}
			}
			if (N <= 0)
			{
				continue;
			}
			Summary += FString::Printf(TEXT("| %s | %.1f | %.1f | %.1f | %.1f | %.0f | %.2f | %.1f | %.2f | %.2f | %.2f | %.0f | %.2f | %.2f |\n"), *Template->Name,
				SitePct(Outcomes[0], N), SitePct(Outcomes[1], N), SitePct(Outcomes[2], N), SitePct(Outcomes[3], N), Rooms / N, Fights / N, SitePct(Won, Fights),
				Sneaked / N, Wandering / N, Rests / N, HPEnd / FMath::Max(1.0, N - Outcomes[2]), Downs / N, Deaths / N);
			const int32 F = static_cast<int32>(ESimRoomRole::Fight), X = static_cast<int32>(ESimRoomRole::Elite), B = static_cast<int32>(ESimRoomRole::Boss), W = static_cast<int32>(ESimRoomRole::Entrance);
			FightTable += FString::Printf(TEXT("| %s | %.1f (%.2f) | %.1f (%.2f) | %.1f (%.0f) | %.1f (%.2f) | %.0f / %.0f / %.0f / %.0f |\n"), *Template->Name,
				SitePct(RoleWins[F], RoleFights[F]), RoleFights[F] / N, SitePct(RoleWins[X], RoleFights[X]), RoleFights[X] / N,
				SitePct(RoleWins[B], RoleFights[B]), SitePct(RoleFights[B], N), SitePct(RoleWins[W], RoleFights[W]), RoleFights[W] / N,
				WipeAt[F], WipeAt[X], WipeAt[B], WipeAt[W]);
			Checks += FString::Printf(TEXT("| %s |"), *Template->Name);
			for (int32 Kind = 0; Kind < KindCount; ++Kind)
			{
				Checks += Attempts[Kind] > 0 ? FString::Printf(TEXT(" %.0f%% of %.2f |"), SitePct(Passes[Kind], Attempts[Kind]), Attempts[Kind] / N) : FString(TEXT(" - |"));
			}
			Checks += TEXT("\n");
			Loot += FString::Printf(TEXT("| %s | %.2f of %.2f | %.2f of %.2f | %.2f | %.2f | %.2f of %.2f | %.1f | %.2f of %.2f | %.2f of %.2f | %.2f | %.1f |\n"), *Template->Name,
				Opened / N, Chests / N, Found / N, Caches / N, FightLoot / N, EventLoot / N, Sprung / N, Traps / N, TrapDamage / N, DoorsOpened / N, Locked / N,
				EventsPassed / N, Events / N, UtilityPlayed / N / Heroes, Exhausted / N / Heroes);
			TArray<TPair<FName, int32>> Sorted;
			for (const TPair<FName, int32>& Pair : CardUse)
			{
				Sorted.Add(Pair);
			}
			Sorted.Sort([](const TPair<FName, int32>& Lhs, const TPair<FName, int32>& Rhs) { return Lhs.Value > Rhs.Value || (Lhs.Value == Rhs.Value && Lhs.Key.LexicalLess(Rhs.Key)); });
			Cards += FString::Printf(TEXT("- **%s:** "), *Template->Name);
			for (int32 Index = 0; Index < Sorted.Num(); ++Index)
			{
				const FSimUtilityCardDef* Card = Utility.FindCard(Sorted[Index].Key);
				Cards += FString::Printf(TEXT("%s%s %.2f"), Index > 0 ? TEXT(", ") : TEXT(""), Card ? *Card->Name : *Sorted[Index].Key.ToString(), Sorted[Index].Value / N);
			}
			Cards += TEXT("\n");
		}

		Text += TEXT("## Outcomes\n\n") + Summary;
		Text += TEXT("\nRooms seen counts every room the party walked into, out of the whole site. Fights include wandering fights; Sneaked counts ordinary fights the party slipped past.\n");
		Text += TEXT("\n## Fights by kind\n\n") + FightTable;
		Text += TEXT("\n## Checks: pass rate, and attempts per run\n\n") + Checks;
		Text += TEXT("\nPassive Perception isn't counted; only rolled checks are.\n");
		Text += TEXT("\n## Loot, traps and doors, per run\n\n") + Loot;
		Text += TEXT("\n## Utility cards played per run\n\n") + Cards;
		Text += TEXT("\n## Sample sites\n\n") + Previews;
		return Text;
	}
}

bool FSimSiteTemplates::LoadFromString(const FString& JsonText, FSimSiteTemplates& Out, TArray<FString>& OutErrors)
{
	const int32 StartErrors = OutErrors.Num();
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonText);
	const FSiteJsonArray* Sites = nullptr;
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid() || !Root->TryGetArrayField(TEXT("sites"), Sites))
	{
		OutErrors.Add(TEXT("sites.json: not valid JSON, or no 'sites' array"));
		return false;
	}
	for (const TSharedPtr<FJsonValue>& Value : *Sites)
	{
		const TSharedPtr<FJsonObject> Obj = Value.IsValid() ? Value->AsObject() : nullptr;
		if (!Obj.IsValid())
		{
			continue;
		}
		FSimSiteTemplate Template;
		const FString Id = SiteJsonString(*Obj, TEXT("id"));
		if (Id.IsEmpty())
		{
			OutErrors.Add(TEXT("sites.json: a site needs an 'id'"));
			continue;
		}
		Template.Id = FName(*Id);
		Template.Name = SiteJsonString(*Obj, TEXT("name"));
		if (Template.Name.IsEmpty())
		{
			Template.Name = Id;
		}
		SiteJsonRange(*Obj, TEXT("mainRooms"), Template.MainMin, Template.MainMax);
		SiteJsonRange(*Obj, TEXT("branches"), Template.BranchMin, Template.BranchMax);
		SiteJsonRange(*Obj, TEXT("branchLength"), Template.BranchLengthMin, Template.BranchLengthMax);
		SiteJsonRange(*Obj, TEXT("fights"), Template.MinFights, Template.MaxFights);
		Obj->TryGetNumberField(TEXT("maxElites"), Template.MaxElites);
		Obj->TryGetNumberField(TEXT("maxRests"), Template.MaxRests);
		Obj->TryGetNumberField(TEXT("lockedDoorPercent"), Template.LockedDoorPercent);
		Obj->TryGetBoolField(TEXT("lockAndKey"), Template.bLockAndKey);
		Obj->TryGetNumberField(TEXT("dcEasy"), Template.DCEasy);
		Obj->TryGetNumberField(TEXT("dcMedium"), Template.DCMedium);
		Obj->TryGetNumberField(TEXT("dcHard"), Template.DCHard);
		Obj->TryGetNumberField(TEXT("trapDice"), Template.TrapDice);
		Obj->TryGetNumberField(TEXT("chestLockedPercent"), Template.ChestLockedPercent);
		Obj->TryGetNumberField(TEXT("chestTrappedPercent"), Template.ChestTrappedPercent);
		Obj->TryGetNumberField(TEXT("cachePercent"), Template.CachePercent);
		Obj->TryGetNumberField(TEXT("wanderPercent"), Template.WanderPercent);
		const TSharedPtr<FJsonObject>* Weights = nullptr;
		if (Obj->TryGetObjectField(TEXT("roomWeights"), Weights))
		{
			// Fixed role order, so the weights read the same whatever order the JSON map keeps.
			for (int32 Role = 0; Role < static_cast<int32>(ESimRoomRole::Count); ++Role)
			{
				double Weight = 0;
				if ((*Weights)->TryGetNumberField(SiteRoleNames[Role], Weight))
				{
					Template.RoleWeights.Add(TPair<ESimRoomRole, int32>(static_cast<ESimRoomRole>(Role), FMath::RoundToInt(Weight)));
				}
			}
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*Weights)->Values)
			{
				ESimRoomRole Role;
				if (!SimSite::Parse(Pair.Key, Role) || Role == ESimRoomRole::Entrance || Role == ESimRoomRole::Boss)
				{
					OutErrors.Add(FString::Printf(TEXT("sites.json [%s]: bad room weight '%s'"), *Id, *Pair.Key));
				}
			}
		}
		for (const FName Event : SiteJsonNames(*Obj, TEXT("events")))
		{
			ESimSiteEvent Parsed;
			if (SimSite::Parse(Event.ToString(), Parsed))
			{
				Template.Events.Add(Parsed);
			}
			else
			{
				OutErrors.Add(FString::Printf(TEXT("sites.json [%s]: unknown event '%s'"), *Id, *Event.ToString()));
			}
		}
		const TSharedPtr<FJsonObject>* Pools = nullptr;
		if (Obj->TryGetObjectField(TEXT("levels"), Pools))
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*Pools)->Values)
			{
				const TSharedPtr<FJsonObject> PoolObj = Pair.Value.IsValid() ? Pair.Value->AsObject() : nullptr;
				int32 Level = 0;
				for (int32 CharIndex = 0; CharIndex < Pair.Key.Len(); ++CharIndex)
				{
					const TCHAR Char = Pair.Key[CharIndex];
					Level = (Char >= TEXT('0') && Char <= TEXT('9')) ? Level * 10 + (Char - TEXT('0')) : -1000;
				}
				if (!PoolObj.IsValid() || Level <= 0)
				{
					OutErrors.Add(FString::Printf(TEXT("sites.json [%s]: bad level pool '%s'"), *Id, *Pair.Key));
					continue;
				}
				FSimSiteLevelPool Pool;
				Pool.Fights = SiteJsonNames(*PoolObj, TEXT("fights"));
				Pool.Elites = SiteJsonNames(*PoolObj, TEXT("elites"));
				Pool.Boss = FName(*SiteJsonString(*PoolObj, TEXT("boss")));
				Template.Pools.Add(Level, Pool);
			}
		}
		Out.Templates.Add(Template.Id, Template);
	}
	const TSharedPtr<FJsonObject>* Encounters = nullptr;
	if (Root->TryGetObjectField(TEXT("encounters"), Encounters))
	{
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*Encounters)->Values)
		{
			const TSharedPtr<FJsonObject> TuningObj = Pair.Value.IsValid() ? Pair.Value->AsObject() : nullptr;
			if (!TuningObj.IsValid())
			{
				OutErrors.Add(FString::Printf(TEXT("sites.json: encounter tuning '%s' is not an object"), *Pair.Key));
				continue;
			}
			FSimEncounterTuning Tuning;
			TuningObj->TryGetNumberField(TEXT("hp"), Tuning.HPPercent);
			TuningObj->TryGetNumberField(TEXT("accuracy"), Tuning.Accuracy);
			TuningObj->TryGetNumberField(TEXT("damage"), Tuning.Damage);
			TuningObj->TryGetBoolField(TEXT("parley"), Tuning.bParley);
			if (Tuning.HPPercent <= 0)
			{
				OutErrors.Add(FString::Printf(TEXT("sites.json: encounter '%s' needs hp above 0"), *Pair.Key));
				continue;
			}
			Out.Encounters.Add(FName(*Pair.Key), Tuning);
		}
	}
	const TSharedPtr<FJsonObject>* Scaling = nullptr;
	if (Root->TryGetObjectField(TEXT("partyScaling"), Scaling))
	{
		const auto ReadKey = [](const FString& Key)
		{
			int32 Value = 0;
			for (int32 CharIndex = 0; CharIndex < Key.Len(); ++CharIndex)
			{
				const TCHAR Char = Key[CharIndex];
				Value = (Char >= TEXT('0') && Char <= TEXT('9')) ? Value * 10 + (Char - TEXT('0')) : -1000;
			}
			return Key.Len() > 0 ? Value : -1;
		};
		// One level's tables (or the defaults outside "levels").
		const auto ReadScaling = [&OutErrors, &ReadKey](const FJsonObject& Obj, const FString& Where, FSimPartyScaling& OutScaling)
		{
			const auto ReadTable = [&OutErrors, &ReadKey, &Obj, &Where](const TCHAR* Field, TArray<int32>& OutTable, bool bDelta)
			{
				const TSharedPtr<FJsonObject>* Table = nullptr;
				if (!Obj.TryGetObjectField(Field, Table))
				{
					return;
				}
				for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*Table)->Values)
				{
					const int32 Size = ReadKey(Pair.Key);
					double Value = 0;
					if (Size <= 0 || Size > 12 || !Pair.Value.IsValid() || !Pair.Value->TryGetNumber(Value) || (!bDelta && Value <= 0))
					{
						OutErrors.Add(FString::Printf(TEXT("sites.json: partyScaling %s %s: bad entry '%s'"), *Where, Field, *Pair.Key));
						continue;
					}
					while (OutTable.Num() <= Size)
					{
						OutTable.Add(0);
					}
					OutTable[Size] = FMath::RoundToInt(Value);
				}
			};
			ReadTable(TEXT("regularHP"), OutScaling.RegularHPPercentBySize, false);
			ReadTable(TEXT("leaderHP"), OutScaling.LeaderHPPercentBySize, false);
			ReadTable(TEXT("regularAccuracy"), OutScaling.RegularAccuracyBySize, true);
			ReadTable(TEXT("regularDamage"), OutScaling.RegularDamageBySize, true);
			ReadTable(TEXT("leaderAccuracy"), OutScaling.LeaderAccuracyBySize, true);
			ReadTable(TEXT("leaderDamage"), OutScaling.LeaderDamageBySize, true);
		};
		bool bExact = false;
		(*Scaling)->TryGetBoolField(TEXT("exactEnemyBudget"), bExact);
		FSimPartyScaling Defaults;
		ReadScaling(**Scaling, TEXT("defaults"), Defaults);
		Defaults.bExactEnemyBudget = bExact;
		Out.PartyScaling.Add(0, Defaults);
		const TSharedPtr<FJsonObject>* Levels = nullptr;
		if ((*Scaling)->TryGetObjectField(TEXT("levels"), Levels))
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*Levels)->Values)
			{
				const int32 Level = ReadKey(Pair.Key);
				const TSharedPtr<FJsonObject> LevelObj = Pair.Value.IsValid() ? Pair.Value->AsObject() : nullptr;
				if (Level <= 0 || !LevelObj.IsValid())
				{
					OutErrors.Add(FString::Printf(TEXT("sites.json: partyScaling: bad level '%s'"), *Pair.Key));
					continue;
				}
				FSimPartyScaling LevelScaling;
				ReadScaling(*LevelObj, FString::Printf(TEXT("level %d"), Level), LevelScaling);
				LevelScaling.bExactEnemyBudget = bExact;
				Out.PartyScaling.Add(Level, LevelScaling);
			}
		}
	}
	return OutErrors.Num() == StartErrors;
}

void FSimPartyScaling::FillIn(FSimCampaignRules& Rules) const
{
	if (Rules.RegularHPPercentBySize.Num() == 0)
	{
		Rules.RegularHPPercentBySize = RegularHPPercentBySize;
	}
	if (Rules.LeaderHPPercentBySize.Num() == 0)
	{
		Rules.LeaderHPPercentBySize = LeaderHPPercentBySize;
	}
	for (const TPair<TArray<int32>*, const TArray<int32>*>& Pair : {
		TPair<TArray<int32>*, const TArray<int32>*>(&Rules.RegularAccuracyBySize, &RegularAccuracyBySize),
		TPair<TArray<int32>*, const TArray<int32>*>(&Rules.RegularDamageBySize, &RegularDamageBySize),
		TPair<TArray<int32>*, const TArray<int32>*>(&Rules.LeaderAccuracyBySize, &LeaderAccuracyBySize),
		TPair<TArray<int32>*, const TArray<int32>*>(&Rules.LeaderDamageBySize, &LeaderDamageBySize) })
	{
		if (Pair.Key->Num() == 0)
		{
			*Pair.Key = *Pair.Value;
		}
	}
	Rules.bExactEnemyBudget = Rules.bExactEnemyBudget || bExactEnemyBudget;
}

FSimPartyScaling FSimSiteTemplates::ScalingFor(int32 Level) const
{
	const FSimPartyScaling* Best = PartyScaling.Find(0);
	int32 BestLevel = 0;
	for (const TPair<int32, FSimPartyScaling>& Pair : PartyScaling)
	{
		if (Pair.Key > BestLevel && Pair.Key <= Level)
		{
			Best = &Pair.Value;
			BestLevel = Pair.Key;
		}
	}
	return Best ? *Best : FSimPartyScaling();
}

FSimCampaignRules FSimSiteTemplates::TunedRules(FName Scenario, const FSimCampaignRules& Base, int32 Level) const
{
	return SimSite::TuneRules(Encounters, ScalingFor(Level), Scenario, Base);
}

bool FSimSiteTemplates::LoadFromDirectory(const FString& Directory, FSimSiteTemplates& Out, TArray<FString>& OutErrors)
{
	FString Text;
	const FString Path = FPaths::Combine(Directory, TEXT("sites.json"));
	if (!FFileHelper::LoadFileToString(Text, *Path))
	{
		OutErrors.Add(FString::Printf(TEXT("sites.json: could not read %s"), *Path));
		return false;
	}
	return LoadFromString(Text, Out, OutErrors);
}

bool FSimSiteTemplates::Validate(const FSimContent& Content, TArray<FString>& OutErrors) const
{
	const int32 StartErrors = OutErrors.Num();
	for (const TPair<FName, FSimSiteTemplate>& Pair : Templates)
	{
		for (const TPair<int32, FSimSiteLevelPool>& Pool : Pair.Value.Pools)
		{
			auto CheckScenario = [&](FName Scenario, const TCHAR* What)
			{
				if (!Content.FindScenario(Scenario))
				{
					OutErrors.Add(FString::Printf(TEXT("sites.json [%s] level %d: unknown %s scenario '%s'"), *Pair.Key.ToString(), Pool.Key, What, *Scenario.ToString()));
				}
			};
			for (const FName Scenario : Pool.Value.Fights) { CheckScenario(Scenario, TEXT("fight")); }
			for (const FName Scenario : Pool.Value.Elites) { CheckScenario(Scenario, TEXT("elite")); }
			CheckScenario(Pool.Value.Boss, TEXT("boss"));
			if (Pool.Value.Fights.Num() == 0)
			{
				OutErrors.Add(FString::Printf(TEXT("sites.json [%s] level %d: no fights"), *Pair.Key.ToString(), Pool.Key));
			}
		}
	}
	for (const TPair<FName, FSimEncounterTuning>& Pair : Encounters)
	{
		if (!Content.FindScenario(Pair.Key))
		{
			OutErrors.Add(FString::Printf(TEXT("sites.json: encounter tuning for unknown scenario '%s'"), *Pair.Key.ToString()));
		}
	}
	return OutErrors.Num() == StartErrors;
}

TArray<int32> FSimSite::Children(int32 Room) const
{
	TArray<int32> Out;
	for (const FSimSiteRoom& Other : Rooms)
	{
		if (Other.Parent == Room)
		{
			Out.Add(Other.Index);
		}
	}
	return Out;
}

int32 FSimSite::CountRole(ESimRoomRole Role) const
{
	int32 Count = 0;
	for (const FSimSiteRoom& Room : Rooms)
	{
		Count += Room.Role == Role ? 1 : 0;
	}
	return Count;
}
