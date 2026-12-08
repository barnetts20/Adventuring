# Portent rework (Sam, 2026-11-28): 1 omen a round, and swapping one in costs the Oracle's reaction.
# Usage: python3 p35_portent_reaction.py <project dir>
import sys, pathlib
root = pathlib.Path(sys.argv[1]) / "Source"
def edit(rel, pairs):
    p = root / rel; s = p.read_text()
    for old, new in pairs:
        if new in s and old not in s: continue
        assert s.count(old) == 1, (rel, old[:70])
        s = s.replace(old, new)
    p.write_text(s); print("patched", p)
edit("AdventuringSim/Private/SimRules.cpp", [
 ("""			// Omens are the limit, not the reaction: any number a round, while they last (and the Oracle can act).
			if (!Attacker || !Target || !Oracle.HasReaction(ESimReaction::Portent) || !Oracle.IsAlive() || Oracle.LosesTurns() || Oracle.Omens.Num() == 0""",
  """			// Portent costs the Oracle's reaction (Sam, 2026-11-28): one swap a round, on an enemy's attack or an ally's.
			if (!Attacker || !Target || !Oracle.HasReaction(ESimReaction::Portent) || !Oracle.CanReact() || Oracle.Omens.Num() == 0"""),
 ("""				Spender->Omens.RemoveSingle(Omen);
			}""", """				Spender->Omens.RemoveSingle(Omen);
				Spender->Budget.bReactionUsed = true;
			}"""),
])
edit("AdventuringSim/Public/SimFormulas.h", [
 ("	inline constexpr int32 PortentOmens = 2;",
  "	/** 1 a round (Sam, 2026-11-28; was 2). Swapping one into a roll costs the Oracle's reaction (SimRules). */\n	inline constexpr int32 PortentOmens = 1;"),
])
edit("AdventuringHarness/Private/Tests/SimSubclassTests.cpp", [
 ('			TestFalse(TEXT("Portent leaves the reaction free (omens are the limit)"), State.FindUnit(Oracle)->Budget.bReactionUsed);',
  '			TestTrue(TEXT("Portent costs the Oracle\'s reaction"), State.FindUnit(Oracle)->Budget.bReactionUsed);'),
])
