// Adventuring - editor-only harness for the campaign generator.

#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "CampaignGenCommandlet.generated.h"

/**
 * Batch runner for the campaign generator (SimSaga, story step 4).
 *
 *   UnrealEditor-Cmd.exe Adventuring.uproject -run=CampaignGen [-Count=200] [-Seed=1] [-Spine=mystery] [-Days=80] [-Ledger] [-Validate] [-Extra=draft.json] -unattended -nopause -nullrhi
 *
 * Generates Count campaign bibles from consecutive seeds and writes to Saved/CampaignGen:
 *   report_<time>.md   The diversity report (Saved/Research/campaign-narrative-research.md section 5): validity (every
 *                      bible through SimSaga::Check and CheckInWorld), near-duplicate rate and median distance, entropy
 *                      per dimension, trope and spine coverage and dead tropes, the spine x tone grid, and clock pacing
 *                      (each bible played idle until the primary doom), plus a few sample premises.
 *   bibles_<time>.jsonl One bible per line, as the LLM layer will read it.
 * Returns non-zero if any bible is invalid.
 */
UCLASS()
class UCampaignGenCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:
	UCampaignGenCommandlet();

	virtual int32 Main(const FString& Params) override;
};
