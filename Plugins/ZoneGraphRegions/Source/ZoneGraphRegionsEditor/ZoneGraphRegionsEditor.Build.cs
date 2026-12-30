using UnrealBuildTool;

public class ZoneGraphRegionsEditor : ModuleRules
{
	public ZoneGraphRegionsEditor(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"ZoneGraph",
			"ZoneGraphRegions"
		});
		PrivateDependencyModuleNames.Add("UnrealEd");
	}
}
