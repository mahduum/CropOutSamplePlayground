using UnrealBuildTool;

public class ZoneGraphRegionsMass : ModuleRules
{
	public ZoneGraphRegionsMass(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"DeveloperSettings",
			"Engine",
			"MassEntity",
			"ZoneGraph",
			"ZoneGraphRegions",
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"MassAIBehavior",
			"MassCommon",
			"MassCore",
			"MassCrowd",
			"MassMovement",
			"MassNavigation",
			"MassSignals",
			"MassZoneGraphNavigation",
			"StateTreeModule",
			"ZoneGraphAnnotations",
		});
	}
}
