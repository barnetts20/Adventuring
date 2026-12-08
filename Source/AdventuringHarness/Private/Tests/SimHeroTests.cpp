// Adventuring - automation tests for hero identity (narrative foundations: hero personalities and backgrounds).

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimCampaign.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimNpc.h"
#include "SimWorld.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimHeroPersonalityTest, "Adventuring.Sim.Hero.Personality", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimHeroPersonalityTest::RunTest(const FString& Parameters)
{
	TArray<FString> Errors;
	const FString Dir = FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData"));
	FSimContent Content;
	FSimNpcRules NpcRules;
	FSimContentLoader::LoadFromDirectory(Dir, Content, Errors);
	FSimNpcRules::LoadFromDirectory(Dir, NpcRules, Errors);
	for (const FString& Error : Errors)
	{
		AddError(Error);
	}
	if (Errors.Num() > 0 || !TestTrue(TEXT("axes loaded"), NpcRules.Axes.Num() >= 7)) { return false; }

	const FName Warrior(TEXT("guardian_warrior"));
	const FName Cleric(TEXT("mender_cleric"));
	const FName Rogue(TEXT("assassin_rogue"));
	FSimCampaignRules Rules;
	const auto MakeParty = [&](const TArray<FName>& Lineup, uint64 Seed)
	{
		FSimPartyState Party;
		TArray<FString> PartyErrors;
		SimCampaign::CreateParty(Content, Lineup, 1, Seed, 0, Rules, Party, PartyErrors);
		SimNpc::RollHeroPersonalities(NpcRules, Party);
		return Party;
	};

	// Every hero gets every axis, in range.
	const FSimPartyState Party = MakeParty({ Warrior, Cleric, Rogue }, 21);
	for (const FSimHeroState& Hero : Party.Heroes)
	{
		TestEqual(TEXT("a trait on every axis"), Hero.Personality.Num(), NpcRules.Axes.Num());
		for (const TPair<FName, int32>& Trait : Hero.Personality)
		{
			TestTrue(TEXT("traits are -3 to 3"), Trait.Value >= -3 && Trait.Value <= 3 && NpcRules.FindAxis(Trait.Key) != nullptr);
		}
	}

	// The same party gets the same people; a hero's roll doesn't depend on who else is in the party.
	const FSimPartyState Again = MakeParty({ Warrior, Cleric, Rogue }, 21);
	const FSimPartyState Other = MakeParty({ Rogue, Warrior }, 21);
	TestTrue(TEXT("same seed, same personalities"), Again.Heroes[0].Personality.OrderIndependentCompareEqual(Party.Heroes[0].Personality));
	TestTrue(TEXT("a hero's roll is their own"), Other.FindHero(Warrior)->Personality.OrderIndependentCompareEqual(Party.FindHero(Warrior)->Personality)
		&& Other.FindHero(Rogue)->Personality.OrderIndependentCompareEqual(Party.FindHero(Rogue)->Personality));
	const FSimPartyState Reseeded = MakeParty({ Warrior, Cleric, Rogue }, 22);
	bool bAnyDiffer = false;
	for (int32 Index = 0; Index < Party.Heroes.Num(); ++Index)
	{
		bAnyDiffer = bAnyDiffer || !Reseeded.Heroes[Index].Personality.OrderIndependentCompareEqual(Party.Heroes[Index].Personality);
	}
	TestTrue(TEXT("another seed, other people"), bAnyDiffer);

	// Leaning to the middle: over many rolls 0 is the most common value and the extremes are rare.
	TMap<int32, int32> Counts;
	int32 Total = 0;
	for (uint64 Seed = 1; Seed <= 300; ++Seed)
	{
		FSimRng Rng(Seed, 7);
		for (const TPair<FName, int32>& Trait : SimNpc::RollPersonality(NpcRules, Rng))
		{
			Counts.FindOrAdd(Trait.Value) += 1;
			++Total;
		}
	}
	const int32 Zero = Counts.FindRef(0);
	const int32 Extreme = Counts.FindRef(3) + Counts.FindRef(-3);
	TestTrue(TEXT("0 is the most common trait"), Zero > Counts.FindRef(1) && Zero > Counts.FindRef(-1) && Zero > Counts.FindRef(2));
	TestTrue(TEXT("3 either way is rare but happens"), Extreme > 0 && Extreme * 8 < Total);

	// The player edits a trait; rolling again keeps the edit.
	FSimPartyState Edited = Party;
	TestTrue(TEXT("sets a trait"), SimNpc::SetHeroTrait(NpcRules, Edited.Heroes[0], TEXT("courage"), 9));
	TestEqual(TEXT("clamped to 3"), Edited.Heroes[0].Personality.FindRef(TEXT("courage")), 3);
	TestFalse(TEXT("unknown axis refused"), SimNpc::SetHeroTrait(NpcRules, Edited.Heroes[0], TEXT("charisma"), 1));
	SimNpc::RollHeroPersonalities(NpcRules, Edited);
	TestEqual(TEXT("a rolled hero isn't rolled again"), Edited.Heroes[0].Personality.FindRef(TEXT("courage")), 3);
	TestTrue(TEXT("described in words"), SimNpc::DescribeTraits(NpcRules, Edited.Heroes[0].Personality, FString()).Contains(TEXT("brave")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimHeroBackgroundTest, "Adventuring.Sim.Hero.Background", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimHeroBackgroundTest::RunTest(const FString& Parameters)
{
	TArray<FString> Errors;
	const FString Dir = FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData"));
	FSimContent Content;
	FSimNpcRules NpcRules;
	FSimContentLoader::LoadFromDirectory(Dir, Content, Errors);
	FSimNpcRules::LoadFromDirectory(Dir, NpcRules, Errors);
	for (const FString& Error : Errors)
	{
		AddError(Error);
	}
	if (Errors.Num() > 0 || !TestTrue(TEXT("backgrounds loaded"), NpcRules.Backgrounds.Num() >= 6)) { return false; }
	for (const FSimHeroBackground& Background : NpcRules.Backgrounds)
	{
		TestTrue(FString::Printf(TEXT("%s has a name, a line and hook tags"), *Background.Id.ToString()),
			!Background.Name.IsEmpty() && !Background.Text.IsEmpty() && Background.Tags.Num() > 0);
	}

	const FName Warrior(TEXT("guardian_warrior"));
	const FName Cleric(TEXT("mender_cleric"));
	const FName Rogue(TEXT("assassin_rogue"));
	const FName Magus(TEXT("evoker_magus"));
	FSimCampaignRules Rules;
	const auto MakeParty = [&](const TArray<FName>& Lineup, uint64 Seed, bool bBackgrounds)
	{
		FSimPartyState Party;
		TArray<FString> PartyErrors;
		SimCampaign::CreateParty(Content, Lineup, 1, Seed, 0, Rules, Party, PartyErrors);
		if (bBackgrounds)
		{
			SimNpc::RollHeroBackgrounds(NpcRules, Party, &Content);
		}
		SimNpc::RollHeroPersonalities(NpcRules, Party);
		return Party;
	};

	// Every hero gets a real background; the same party gets the same ones; a hero's roll is their own.
	const FSimPartyState Party = MakeParty({ Warrior, Cleric, Rogue }, 21, true);
	for (const FSimHeroState& Hero : Party.Heroes)
	{
		TestNotNull(TEXT("a known background"), NpcRules.FindBackground(Hero.Background));
	}
	const FSimPartyState Again = MakeParty({ Warrior, Cleric, Rogue }, 21, true);
	const FSimPartyState Other = MakeParty({ Rogue, Warrior }, 21, true);
	TestTrue(TEXT("same seed, same backgrounds"), Again.Heroes[0].Background == Party.Heroes[0].Background && Again.Heroes[2].Background == Party.Heroes[2].Background);
	TestTrue(TEXT("a hero's background is their own"), Other.FindHero(Warrior)->Background == Party.FindHero(Warrior)->Background
		&& Other.FindHero(Rogue)->Background == Party.FindHero(Rogue)->Background);

	// Backgrounds roll on their own stream: personalities are the same with or without them.
	const FSimPartyState Plain = MakeParty({ Warrior, Cleric, Rogue }, 21, false);
	bool bSamePeople = true;
	for (int32 Index = 0; Index < Party.Heroes.Num(); ++Index)
	{
		bSamePeople = bSamePeople && Plain.Heroes[Index].Personality.OrderIndependentCompareEqual(Party.Heroes[Index].Personality);
	}
	TestTrue(TEXT("backgrounds never move a personality"), bSamePeople);
	TestTrue(TEXT("no backgrounds unless rolled"), Plain.Heroes[0].Background.IsNone());

	// A class's own backgrounds come up about three times as often: warriors are soldiers far more than magi are.
	int32 SoldierWarriors = 0;
	int32 SoldierMagi = 0;
	TSet<FName> Seen;
	for (uint64 Seed = 1; Seed <= 400; ++Seed)
	{
		const FSimPartyState Each = MakeParty({ Warrior, Magus }, Seed, true);
		SoldierWarriors += Each.Heroes[0].Background == FName(TEXT("soldier")) ? 1 : 0;
		SoldierMagi += Each.Heroes[1].Background == FName(TEXT("soldier")) ? 1 : 0;
		Seen.Add(Each.Heroes[0].Background);
		Seen.Add(Each.Heroes[1].Background);
	}
	AddInfo(FString::Printf(TEXT("soldiers in 400: %d warriors, %d magi; %d backgrounds seen"), SoldierWarriors, SoldierMagi, Seen.Num()));
	TestTrue(TEXT("class backgrounds lean"), SoldierWarriors > SoldierMagi * 2);
	TestEqual(TEXT("every background turns up"), Seen.Num(), NpcRules.Backgrounds.Num());

	// The player picks one; rolling again keeps it; unknown ones are refused.
	FSimPartyState Edited = Party;
	TestTrue(TEXT("sets a background"), SimNpc::SetHeroBackground(NpcRules, Edited.Heroes[0], TEXT("scholar")));
	TestFalse(TEXT("unknown background refused"), SimNpc::SetHeroBackground(NpcRules, Edited.Heroes[0], TEXT("astronaut")));
	SimNpc::RollHeroBackgrounds(NpcRules, Edited, &Content);
	TestEqual(TEXT("a chosen background stays"), Edited.Heroes[0].Background, FName(TEXT("scholar")));
	TestEqual(TEXT("named for the sheet"), SimNpc::BackgroundName(NpcRules, TEXT("scholar")), FString(TEXT("Scholar")));

	// The party's backgrounds and hook tags count the living only, each once.
	Edited.Heroes[1].Background = TEXT("soldier");
	Edited.Heroes[2].Background = TEXT("soldier");
	TestEqual(TEXT("each background once"), SimNpc::PartyBackgrounds(Edited).Num(), 2);
	Edited.Heroes[0].bDead = true;
	const TArray<FName> Tags = SimNpc::PartyBackgroundTags(NpcRules, Edited);
	TestTrue(TEXT("the dead scholar's lore is gone"), !SimNpc::PartyBackgrounds(Edited).Contains(FName(TEXT("scholar"))) && !Tags.Contains(FName(TEXT("lore"))));
	TestTrue(TEXT("the soldiers' tags"), Tags.Contains(FName(TEXT("law"))) && Tags.Contains(FName(TEXT("war"))));
	// The story generator's view: living heroes only, each with their background's hook tags.
	const TArray<FSimHookHero> Hooked = SimNpc::HookHeroes(NpcRules, Edited);
	TestEqual(TEXT("hook heroes: the living"), Hooked.Num(), Edited.Heroes.Num() - 1);
	const FSimHookHero* HookSoldier = Hooked.FindByPredicate([](const FSimHookHero& Hero) { return Hero.Background == FName(TEXT("soldier")); });
	TestTrue(TEXT("a hook hero carries id, name and tags"), HookSoldier && !HookSoldier->Hero.IsNone() && !HookSoldier->Name.IsEmpty()
		&& HookSoldier->Tags.Contains(FName(TEXT("law"))) && HookSoldier->Tags.Contains(FName(TEXT("war"))));

	// Dialogue: Hollis has a word for a soldier, none for a party without one, and none when nobody passes the backgrounds.
	const FSimDialogueTree* Hollis = NpcRules.FindTree(TEXT("hollis"));
	const FSimDialogueNode* Hello = Hollis ? Hollis->FindNode(TEXT("hello")) : nullptr;
	if (!TestNotNull(TEXT("Hollis's greeting"), Hello)) { return false; }
	const int32 SoldierOption = Hello->Options.IndexOfByPredicate([](const FSimDialogueOption& Option) { return Option.Conditions.Backgrounds.Contains(FName(TEXT("soldier"))); });
	if (!TestTrue(TEXT("a soldier's option"), SoldierOption != INDEX_NONE)) { return false; }
	FSimNpc Captain;
	Captain.Attitude = 0;
	const TArray<FName> NoFlags;
	const TArray<FName> Soldiers = { FName(TEXT("soldier")) };
	const TArray<FName> Scholars = { FName(TEXT("scholar")) };
	TestTrue(TEXT("shown to a soldier"), SimNpc::AvailableOptions(NpcRules, Captain, *Hello, NoFlags, nullptr, &Soldiers).Contains(SoldierOption));
	TestFalse(TEXT("hidden from a scholar"), SimNpc::AvailableOptions(NpcRules, Captain, *Hello, NoFlags, nullptr, &Scholars).Contains(SoldierOption));
	TestFalse(TEXT("hidden when backgrounds aren't known"), SimNpc::AvailableOptions(NpcRules, Captain, *Hello, NoFlags).Contains(SoldierOption));
	return true;
}

#endif
