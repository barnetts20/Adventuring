import sys, os
root = sys.argv[1]
def edit(path, pairs):
    p = os.path.join(root, path)
    s = open(p, newline='').read()
    for old, new in pairs:
        n = s.count(old)
        assert n == 1, (path, n, old[:60])
        s = s.replace(old, new)
    open(p, 'w', newline='').write(s)
edit('Source/AdventuringSim/Public/SimCards.h', [(
"""	ADVENTURINGSIM_API double EstimateBasicAttack(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor,
		const FSimUnit& Target);
}""",
"""	ADVENTURINGSIM_API double EstimateBasicAttack(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor,
		const FSimUnit& Target);

	/**
	 * True when Value is better than Best by more than rounding noise. UE builds with /fp:fast, so two options that
	 * are equal on paper (a card and a basic attack with the same expected damage) can differ in the last bits
	 * depending on how the compiler ordered the sums. Comparing through this keeps the first option on a tie, so every
	 * compiler (and the Linux harness) makes the same AI choice.
	 */
	inline bool ValueBeats(double Value, double Best) { return Value > Best + 1.e-6; }
}""")])
edit('Source/AdventuringSim/Private/SimController.cpp', [
("				if (Value > InOutBestValue)\n", "				if (SimCards::ValueBeats(Value, InOutBestValue))\n"),
("			if (SimCards::EstimateValue(State, Content, Unit, *Card, Option) < AIMinCardValue)\n", "			if (!SimCards::ValueBeats(SimCards::EstimateValue(State, Content, Unit, *Card, Option), AIMinCardValue - 2.e-6))\n"),
("			if (Value > BestValue)\n			{\n				BestValue = Value;\n				OutCommand = FSimCommand::MakePlayCard(Unit.Id, Card->Id,", "			if (SimCards::ValueBeats(Value, BestValue))\n			{\n				BestValue = Value;\n				OutCommand = FSimCommand::MakePlayCard(Unit.Id, Card->Id,"),
("				if (Value > BestThrow && SimCards::ValidateTarget(", "				if (SimCards::ValueBeats(Value, BestThrow) && SimCards::ValidateTarget("),
])
edit('Source/AdventuringSim/Private/SimIntents.cpp', [
("			if (Value > BestValue)\n			{\n				BestValue = Value;\n				OutIntent.CardId = CardId;", "			if (SimCards::ValueBeats(Value, BestValue))\n			{\n				BestValue = Value;\n				OutIntent.CardId = CardId;"),
])
print("ok")
