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
edit('Source/AdventuringSim/Private/SimFormulas.cpp', [(
"case ESimTier::Boss:     return 3 + (5 * Steps) / 4; // passes 12-14: 88 to 90%, 80% at +2, 64% at +5; back to +3 for the one-of-each parties (56%)",
"case ESimTier::Boss:     return 4 + (5 * Steps) / 4; // passes 12-14: 88 to 90%, 80% at +2, 64% at +5; +3 for the one-of-each parties (56%); +4 once the Mender heals (76% at +3)")])
edit('Source/AdventuringHarness/Private/Tests/SimFormulaTests.cpp', [
('TestEqual(TEXT("Boss L1 damage bonus"), SimFormulas::TierDamageBonus(ESimTier::Boss, 1), 3);', 'TestEqual(TEXT("Boss L1 damage bonus"), SimFormulas::TierDamageBonus(ESimTier::Boss, 1), 4);'),
('TestEqual(TEXT("Boss L11 damage bonus"), SimFormulas::TierDamageBonus(ESimTier::Boss, 11), 15);', 'TestEqual(TEXT("Boss L11 damage bonus"), SimFormulas::TierDamageBonus(ESimTier::Boss, 11), 16);'),
])
print("ok")
edit('Source/AdventuringSim/Public/SimFormulas.h', [(
"""	 * Boss: 3 + 5(L-1)/4 (passes 12 and 13 went to 5 + 5(L-1)/4 for the old Warrior and Rogue parties: Boss wins
	 * sat at 88 to 90% after the Guardian's zone and Taunting Throw. The one-of-each Magus and Cleric parties won
	 * only 56% at +5, so it is back to +3). Placeholder numbers.""",
"""	 * Boss: 4 + 5(L-1)/4 (passes 12 and 13 went to 5 + 5(L-1)/4 for the old Warrior and Rogue parties: Boss wins
	 * sat at 88 to 90% after the Guardian's zone and Taunting Throw. The one-of-each Magus and Cleric parties won
	 * only 56% at +5, so it went back to +3; the Mender's heal dice took that to 76%, so +4). Placeholder numbers.""")])
print("ok2")
