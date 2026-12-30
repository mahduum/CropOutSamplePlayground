#pragma once

#include "Engine/DeveloperSettings.h"
#include "ZoneGraphRegionsMassSettings.generated.h"

/** How Mass agents react when players change the roads below them. */
UCLASS(MinimalAPI, config = Plugins, defaultconfig, DisplayName = "Zone Graph Regions Mass")
class UZoneGraphRegionsMassSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	/**
	 * How far an agent without a lane looks for another one if there is none within the query radius of its navigation trait. It walks there in a straight
	 * line. Agents that find nothing stand still and look again whenever roads change; meanwhile the tasks of the engine that need a lane fail.
	 */
	UPROPERTY(EditAnywhere, config, Category = Agents, meta = (ClampMin = 0, ForceUnits = "cm"))
	float ReturnRadius = 5000.0f;
};
