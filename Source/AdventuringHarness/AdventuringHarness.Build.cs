// Adventuring - editor-only harness for the sim: commandlets and automation tests.

using UnrealBuildTool;

public class AdventuringHarness : ModuleRules
{
	public AdventuringHarness(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"AdventuringSim",
		});
	}
}
