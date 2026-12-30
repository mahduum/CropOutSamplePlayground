#pragma once

#include "ZoneRoadNetwork.h"

class AZoneRoadLevelData;
class ULevel;

/** Turns the zone shapes of a level into roads that the game can change. */
namespace UE::ZoneGraphRegions
{
struct FCapturedLevel
{
	FZoneRoadNetwork Roads;
	TMap<FGuid, TSoftObjectPtr<AActor>> Actors;
};

/** Reads the zone shapes that are registered with the ZoneGraph subsystem. Positions are relative to the transform. */
ZONEGRAPHREGIONSEDITOR_API FCapturedLevel CaptureLevel(const ULevel& Level, const FTransform& RelativeTo);

ZONEGRAPHREGIONSEDITOR_API AZoneRoadLevelData* FindLevelData(const ULevel& Level);

/** Updates the level data, and adds it if the level has zone shapes. The level only becomes dirty if something changed. */
ZONEGRAPHREGIONSEDITOR_API void UpdateLevelData(ULevel& Level);
}
