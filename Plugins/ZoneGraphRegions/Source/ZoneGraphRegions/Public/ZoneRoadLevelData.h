#pragma once

#include "GameFramework/Actor.h"
#include "ZoneRoadNetwork.h"
#include "ZoneRoadLevelData.generated.h"

/**
 * The zone shapes of a level as roads, one per level. Zone shapes only exist in the editor and AZoneGraphData only has finished lanes, so this is what the
 * game needs to change the roads of a level. Made and updated together with AZoneGraphData when ZoneGraph is built in the editor.
 */
UCLASS(MinimalAPI, NotPlaceable, NotBlueprintable, HideCategories = (Input, Rendering, Collision, Physics, LOD, Cooking, Replication))
class AZoneRoadLevelData : public AActor
{
	GENERATED_BODY()

public:
	ZONEGRAPHREGIONS_API AZoneRoadLevelData(const FObjectInitializer& ObjectInitializer = FObjectInitializer::Get());

#if WITH_EDITOR
	virtual bool CanChangeIsSpatiallyLoadedFlag() const override { return false; }
#endif

	/** Positions are relative to this actor, which moves with its level. */
	const FZoneRoadNetwork& GetRoads() const { return Roads; }

	/** Actors with the zone shapes, by FZoneRoad::Source. Only those that exist in the game. */
	const TMap<FGuid, TSoftObjectPtr<AActor>>& GetRoadActors() const { return RoadActors; }

	/** @return true if these roads are the same as the ones that are stored. */
	ZONEGRAPHREGIONS_API bool IsSame(const FZoneRoadNetwork& OtherRoads, const TMap<FGuid, TSoftObjectPtr<AActor>>& OtherActors) const;

	ZONEGRAPHREGIONS_API void SetRoads(const FZoneRoadNetwork& NewRoads, const TMap<FGuid, TSoftObjectPtr<AActor>>& NewActors);

private:
	UPROPERTY()
	FZoneRoadNetwork Roads;

	UPROPERTY()
	TMap<FGuid, TSoftObjectPtr<AActor>> RoadActors;
};
