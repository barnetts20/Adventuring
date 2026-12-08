import sys, os
root = sys.argv[1]
def edit(path, pairs):
    p = os.path.join(root, path)
    s = open(p, newline='').read()
    for old, new in pairs:
        n = s.count(old)
        assert n == 1, (path, n, old[:70])
        s = s.replace(old, new)
    open(p, 'w', newline='').write(s)
C = 'Source/AdventuringHarness/Private/CombatSimCommandlet.cpp'
edit(C, [
("""	TArray<FMixParty> Parties;

	for (int32 Mask = 0; Mask < NumParties; ++Mask)
	{
		FMixParty& Party = Parties.AddDefaulted_GetRef();
		Party.Mask = Mask;
		Options.Party.Reset();
		TArray<FString> Names;
		for (int32 Class = 0; Class < NumClasses; ++Class)
		{
			const int32 Pick = (Mask >> Class) & 1;
			Options.Party.Add(FName(Classes[Class].Units[Pick]));
			Names.Add(Classes[Class].Short[Pick]);
		}
		Party.Label = FString::Join(Names, TEXT("+"));""",
"""	TArray<FMixParty> Parties;
	// Stacked baselines: four heroes of one subclass. Variety should beat these (design doc, Class fantasy and synergies).
	TArray<FMixParty> Stacked;
	constexpr int32 NumStacked = NumClasses * 2;

	for (int32 Index = 0; Index < NumParties + NumStacked; ++Index)
	{
		const bool bStacked = Index >= NumParties;
		const int32 Mask = bStacked ? -1 : Index;
		FMixParty& Party = bStacked ? Stacked.AddDefaulted_GetRef() : Parties.AddDefaulted_GetRef();
		Party.Mask = Mask;
		Options.Party.Reset();
		TArray<FString> Names;
		for (int32 Class = 0; Class < NumClasses; ++Class)
		{
			const int32 StackClass = (Index - NumParties) / 2;
			const int32 Pick = bStacked ? (Index - NumParties) % 2 : (Mask >> Class) & 1;
			Options.Party.Add(FName(Classes[bStacked ? StackClass : Class].Units[Pick]));
			Names.Add(Classes[bStacked ? StackClass : Class].Short[Pick]);
		}
		Party.Label = bStacked ? FString::Printf(TEXT("4x %s"), *Names[0]) : FString::Join(Names, TEXT("+"));"""),
("""	Markdown += TEXT("\\nShort names: Grd Guardian,""",
"""	// Stacked parties against the mixed ones.
	const FMixParty* BestMixed = Sorted.Num() > 0 ? Sorted[0] : nullptr;
	Markdown += TEXT("\\n## Stacked parties\\n\\nFour heroes of one subclass, on the same scenarios. A stacked party that beats the best mixed party means variety isn't paying off yet.\\n\\n| Party | Standard win | Boss win | Standard HP left | Rounds (Std / Boss) | Heroes lost/fight | Beats the best mixed party |\\n| --- | --- | --- | --- | --- | --- | --- |\\n");
	int32 StackedAhead = 0;
	for (const FMixParty& Party : Stacked)
	{
		const bool bAhead = BestMixed && Party.BossWin() > BestMixed->BossWin();
		StackedAhead += bAhead ? 1 : 0;
		Markdown += FString::Printf(TEXT("| %s | %.1f%% | %.1f%% | %.1f%% | %.1f / %.1f | %.2f | %s |\\n"),
			*Party.Label, Party.StdWin(), Party.BossWin(), Party.StdHP(), Party.StdLen(), Party.BossLen(), Party.Lost(), bAhead ? TEXT("yes") : TEXT(""));
	}
	if (BestMixed)
	{
		Markdown += FString::Printf(TEXT("\\nBest mixed party: %s at %.1f%% Boss wins. %d of %d stacked parties beat it.\\n"), *BestMixed->Label, BestMixed->BossWin(), StackedAhead, Stacked.Num());
		UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: best mixed party %s, Boss %.1f%%; %d of %d stacked parties beat it"), *BestMixed->Label, BestMixed->BossWin(), StackedAhead, Stacked.Num());
	}
	Markdown += TEXT("\\nShort names: Grd Guardian,"""),
])
edit('Source/AdventuringHarness/Private/CombatSimCommandlet.h', [(
""" *                      which subclass pairings do better together than apart.""",
""" *                      which subclass pairings do better together than apart. Also runs the 8 stacked parties (four of
 *                      one subclass) as a baseline that variety should beat.""")])
print("ok")
