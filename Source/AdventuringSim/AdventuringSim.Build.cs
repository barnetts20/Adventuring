// Adventuring - headless rules core.

using UnrealBuildTool;

public class AdventuringSim : ModuleRules
{
	public AdventuringSim(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		// The sim is deliberately UObject-free: Core, plus Json (which only
		// depends on Core) for loading SimData. Anything that needs CoreUObject
		// or Engine belongs in Adventuring or AdventuringHarness.
		PublicDependencyModuleNames.AddRange(new string[] { "Core" });
		PrivateDependencyModuleNames.AddRange(new string[] { "Json" });
	}
}
