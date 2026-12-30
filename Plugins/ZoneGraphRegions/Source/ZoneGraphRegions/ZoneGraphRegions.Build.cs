using UnrealBuildTool;

public class ZoneGraphRegions : ModuleRules
{
	public ZoneGraphRegions(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"DeveloperSettings",
			"Engine",
			"MassCore", // subsystem traits: Mass processors may read the region subsystem
			"MassEntity",
			"ZoneGraph"
		});
	}
}
