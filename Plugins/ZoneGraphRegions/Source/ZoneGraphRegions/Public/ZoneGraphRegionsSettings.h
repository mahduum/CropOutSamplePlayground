#pragma once

#include "Engine/DeveloperSettings.h"
#include "ZoneGraphTypes.h"
#include "ZoneGraphRegionsSettings.generated.h"

/**
 * Settings of graphs that are built during play. Lane profiles, tags, routing rules, tessellation and the distance and angle within which road ends
 * snap together come from the settings of the Zone Graph plugin.
 */
UCLASS(MinimalAPI, config = Plugins, defaultconfig, DisplayName = "Zone Graph Regions")
class UZoneGraphRegionsSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	/** Side of the square regions that are rebuilt one by one. Smaller regions rebuild faster but have more borders. Zero puts everything in one region. */
	UPROPERTY(EditAnywhere, config, Category = Regions, meta = (ClampMin = 0, ForceUnits = "cm"))
	double RegionSize = 12800.0;

	/**
	 * Marks the short copies of lanes that continue in the next region. Use a tag that no lane profile has, and add it to the Not Tags of every filter that
	 * searches for lanes, for example the lane filter of the navigation trait. Do not exclude it where an agent chooses its next lane.
	 */
	UPROPERTY(EditAnywhere, config, Category = Tags)
	FZoneGraphTag PortalTag;

	/** Put on lanes that are closed with SetLaneClosed. Exclude it wherever agents choose lanes. */
	UPROPERTY(EditAnywhere, config, Category = Tags)
	FZoneGraphTag ClosedLaneTag;

	/** Length of the copies at region borders. Agents leave a copy in the frame they enter it, so this only has to be long enough for a direction. */
	UPROPERTY(EditAnywhere, config, AdvancedDisplay, Category = Regions, meta = (ClampMin = 10, ForceUnits = "cm"))
	float PortalLength = 100.0f;

	/**
	 * Turns the zone shapes that designers placed into roads of the game when their level is loaded, so that players can connect, change and remove them.
	 * Otherwise they stay the fixed graph that was built in the editor, separate from the roads of the players.
	 */
	UPROPERTY(EditAnywhere, config, Category = "Level Roads")
	bool bUseLevelRoads = true;

	/** Also builds the lanes to openings of a crossing that no road is connected to, as the editor does. Agents would walk to the opening and stop there. */
	UPROPERTY(EditAnywhere, config, Category = "Level Roads")
	bool bLanesToUnusedOpenings = false;

	/** Lets the regions draw themselves with the ZoneGraph show flag. */
	UPROPERTY(EditAnywhere, config, Category = Debug)
	bool bDrawRegions = false;
};
