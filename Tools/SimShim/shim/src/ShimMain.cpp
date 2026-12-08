// SimShim entry point.
//   simshim [-Project=<dir>] test [filter]            run the automation tests whose path contains filter
//   simshim [-Project=<dir>] <CombatSim params>       e.g. -Mode=Report -Runs=200 -Seed=1
#include "CoreMinimal.h"
#include "Misc/AutomationTest.h"
#include "AdventuringHarnessLog.h"
#include "CombatSimCommandlet.h"
#include <chrono>
#include <filesystem>

DEFINE_LOG_CATEGORY(LogAdventuringHarness);
extern int32 GShimErrorCount;
extern bool GShimQuietLog;

int main(int Argc, char** Argv)
{
	FString Params;
	FString Filter;
	bool bTests = false;
	for (int I = 1; I < Argc; ++I)
	{
		const FString Arg(Argv[I]);
		if (Arg.StartsWith("-Project=")) { FPaths::ShimProjectDir() = Arg.Mid(9); continue; }
		if (!bTests && Params.IsEmpty() && Arg == "test") { bTests = true; continue; }
		if (bTests) { Filter = Arg; continue; }
		if (!Params.IsEmpty()) { Params += " "; }
		Params += Arg.Contains(" ") && Arg.Contains("=") ? Arg.Replace("=", "=\"") + "\"" : Arg;
	}
	if (FPaths::ShimProjectDir().IsEmpty())
	{
		const char* Env = std::getenv("ADV_PROJECT");
		FPaths::ShimProjectDir() = Env ? FString(Env) : FString(std::filesystem::current_path().string());
	}

	if (bTests)
	{
		int32 Passed = 0, Failed = 0;
		TArray<FAutomationTestBase*> Tests = ShimAutomationRegistry();
		Tests.Sort([](const FAutomationTestBase& A, const FAutomationTestBase& B) { return A.Path.Std() < B.Path.Std(); });
		for (FAutomationTestBase* Test : Tests)
		{
			if (!Filter.IsEmpty())
			{
				// A comma-separated list: a test runs if its path contains any of them.
				TArray<FString> Parts;
				Filter.ParseIntoArray(Parts, TEXT(","), true);
				bool bAny = false;
				for (const FString& Part : Parts) { bAny = bAny || Test->Path.Contains(Part); }
				if (!bAny) { continue; }
			}
			if (const char* Skip = std::getenv("ADV_TEST_SKIP")) { if (*Skip && Test->Path.Contains(FString(Skip))) { continue; } }
			const bool bReturned = Test->RunTest(FString());
			const bool bOk = bReturned && !Test->HasAnyErrors();
			if (std::getenv("ADV_TEST_INFO"))
			{
				for (const FString& I : Test->Infos) { std::printf("INFO %s: %s\n", *Test->Path, *I); }
			}
			if (bOk) { ++Passed; }
			else
			{
				++Failed;
				std::printf("FAIL %s%s\n", *Test->Path, bReturned ? "" : " (returned false)");
				for (const FString& E : Test->Errors) { std::printf("    %s\n", *E); }
			}
		}
		std::printf("Tests: %d passed, %d failed\n", Passed, Failed);
		return Failed == 0 ? 0 : 1;
	}

	const auto Start = std::chrono::steady_clock::now();
	UCombatSimCommandlet Commandlet;
	const int32 Result = Commandlet.Main(Params);
	const double Seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - Start).count();
	std::printf("CombatSim exit %d, %d errors, %.1fs\n", Result, GShimErrorCount, Seconds);
	return Result;
}
