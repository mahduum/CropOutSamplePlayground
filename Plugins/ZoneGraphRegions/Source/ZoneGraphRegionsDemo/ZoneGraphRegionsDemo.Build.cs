using UnrealBuildTool;

/** Example of a game that lets a player build and remove roads. Nothing else depends on it: take this module out of the plugin if you do not need it. */
public class ZoneGraphRegionsDemo : ModuleRules
{
	public ZoneGraphRegionsDemo(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"UMG",
			"ZoneGraph",
			"ZoneGraphRegions"
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"EnhancedInput",
			"GeometryCore",
			"GeometryFramework",
			"InputCore",
			"Slate",
			"SlateCore"
		});
	}
}
