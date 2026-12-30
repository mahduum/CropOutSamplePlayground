#pragma once

#include "Engine/EngineBaseTypes.h"
#include "Mass/ExternalSubsystemTraits.h"
#include "Subsystems/WorldSubsystem.h"
#include "Tasks/Task.h"
#include "ZoneGraphRegionBuilder.h"
#include "ZoneRoadNetwork.h"
#include "ZoneRoadPlanner.h"
#include "ZoneGraphRegionSubsystem.generated.h"

class AZoneGraphData;
class AZoneGraphRegionData;
class AZoneRoadLevelData;
class UZoneGraphSubsystem;

/** What became of a lane when new regions were published. */
enum class EZoneLaneFate : uint8
{
	/** Not in a region that was published, the handle is still valid. */
	Untouched,

	/** The same lane at the same place, only its handle changed. */
	Kept,

	/** Still there, but with another shape. */
	Changed,

	Removed,
};

/** One region that was replaced. */
struct FZoneGraphRegionSwap
{
	/** Invalid if the region is new. */
	FZoneGraphDataHandle OldHandle;

	/** Invalid if the region has no roads any more. */
	FZoneGraphDataHandle NewHandle;

	/** The lanes the old handle stood for. */
	FZoneGraphRegionTable OldTable;
};

/** The regions that were published together. Only valid while the event is broadcast. */
struct FZoneGraphRegionPublish
{
	/** Finds out what became of a lane handle from before. `OutLane` is reset if the lane was removed. */
	ZONEGRAPHREGIONS_API EZoneLaneFate FindLane(const FZoneGraphLaneHandle OldLane, FZoneGraphLaneHandle& OutLane) const;

	/** @return tags the old lane had without the changes of the game. */
	ZONEGRAPHREGIONS_API FZoneGraphTagMask GetOldTags(const FZoneGraphLaneHandle OldLane) const;

	const class UZoneGraphRegionSubsystem* Subsystem = nullptr;
	TArray<FZoneGraphRegionSwap> Swaps;
	TMap<FZoneGraphDataHandle, int32> SwapOfOldHandle;
	FZoneGraphRegionBuildStats Stats;
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE(FOnZoneGraphRegionsChanged);

/**
 * The roads players build. Edits are collected during a frame, built in the background and published together at the start of a later frame, as ordinary
 * ZoneGraph data that every query and every agent of the engine can use. Each region is one AZoneGraphRegionData.
 */
UCLASS(MinimalAPI)
class UZoneGraphRegionSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	DECLARE_MULTICAST_DELEGATE(FOnPrePublish);
	DECLARE_MULTICAST_DELEGATE_OneParam(FOnPublished, const FZoneGraphRegionPublish&);

	//~ Begin USubsystem interface
	ZONEGRAPHREGIONS_API virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	ZONEGRAPHREGIONS_API virtual void Deinitialize() override;
	//~ End USubsystem interface

	//~ Begin UWorldSubsystem interface
	ZONEGRAPHREGIONS_API virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	//~ End UWorldSubsystem interface

	// Editing. All positions are in world space.

	/** @return the new road, or an invalid id if the points do not make a road. */
	UFUNCTION(BlueprintCallable, Category = "Zone Roads")
	FZoneRoadId CreateRoad(const FZoneLaneProfileRef& Profile, const TArray<FZoneRoadPoint>& Points, FZoneGraphTagMask Tags) { return Network.CreateRoad(Profile, Points, Tags); }

	/** Destroys a road or junction. */
	UFUNCTION(BlueprintCallable, Category = "Zone Roads")
	bool DestroyRoad(FZoneRoadId Road) { return Network.DestroyRoad(Road); }

	UFUNCTION(BlueprintCallable, Category = "Zone Roads")
	bool SetRoadPoints(FZoneRoadId Road, const TArray<FZoneRoadPoint>& Points) { return Network.SetRoadPoints(Road, Points); }

	UFUNCTION(BlueprintCallable, Category = "Zone Roads")
	bool SetRoadProfile(FZoneRoadId Road, const FZoneLaneProfileRef& Profile) { return Network.SetRoadProfile(Road, Profile); }

	/** Cuts a road in two, with a gap for a junction. @return the second part, or an invalid id if one part would be too short. */
	UFUNCTION(BlueprintCallable, Category = "Zone Roads")
	FZoneRoadId SplitRoad(FZoneRoadId Road, int32 Segment, float Time, float Setback) { return Network.SplitRoad(Road, Segment, Time, Setback); }

	/** Joins two roads whose ends meet. The other road is destroyed. */
	UFUNCTION(BlueprintCallable, Category = "Zone Roads")
	bool MergeRoads(FZoneRoadId Road, FZoneRoadId Other) { return Network.MergeRoads(Road, Other); }

	UFUNCTION(BlueprintCallable, Category = "Zone Roads")
	FZoneRoadId CreateJunction(const TArray<FZoneRoadEndRef>& Ends, FZoneGraphTagMask Tags, EZoneShapePolygonRoutingType Routing) { return Network.CreateJunction(Ends, Tags, Routing); }

	UFUNCTION(BlueprintCallable, Category = "Zone Roads")
	bool SetJunctionEnds(FZoneRoadId Junction, const TArray<FZoneRoadEndRef>& Ends) { return Network.SetJunctionEnds(Junction, Ends); }

	// Connecting

	/**
	 * Creates a road, connects each end to the best that is within reach and makes junctions with the roads it crosses, no matter who made them. For a choice
	 * between connections, a preview or the reason why it is not possible use UZoneRoadTool or FZoneRoadPlanner.
	 * @return the first part of the road, or an invalid id if it cannot be built, for example because it would lie on another one. Nothing is changed then.
	 */
	UFUNCTION(BlueprintCallable, Category = "Zone Roads")
	FZoneRoadId CreateConnectedRoad(const FZoneLaneProfileRef& Profile, const TArray<FZoneRoadPoint>& Points, FZoneGraphTagMask Tags, const FZoneRoadConnectOptions& Options, bool& bStartConnected, bool& bEndConnected)
	{
		return Network.CreateConnectedRoad(Profile, Points, Tags, Options, bStartConnected, bEndConnected);
	}

	/**
	 * Gives a road one more lane between two distances from its start. The others stay where they are. Roads can get wider than any lane profile of the project.
	 * The lane is like the main lanes on that side of the road, and goes on to the end of the road if too little would be left.
	 * @return false if there is no room. Nothing is changed then.
	 */
	UFUNCTION(BlueprintCallable, Category = "Zone Roads")
	ZONEGRAPHREGIONS_API bool AddLane(FZoneRoadId Road, EZoneRoadSide Side, double From, double To, const FZoneRoadConnectOptions& Options);

	/**
	 * Takes one lane away from a road between two distances from its start, whoever made it.
	 * @param LaneId FZoneLaneKey::Lane of a lane of the road.
	 * @return false if it is the only lane, or if other lanes would lead nowhere without it. Nothing is changed then.
	 */
	UFUNCTION(BlueprintCallable, Category = "Zone Roads")
	ZONEGRAPHREGIONS_API bool RemoveLane(FZoneRoadId Road, int32 LaneId, double From, double To, const FZoneRoadConnectOptions& Options);

	/** Does what a plan of FZoneRoadPlanner contains, as one edit. @return false if it is not possible, or if the roads were changed since it was made. */
	UFUNCTION(BlueprintCallable, Category = "Zone Roads")
	bool ApplyPlan(const FZoneRoadPlan& Plan) { return Plan.IsPossible() && Network.ApplyChanges(Plan.Before, Plan.After); }

	/** Removes a road between two distances from its start, together with leftovers that are too short and junctions that are not needed any more. */
	UFUNCTION(BlueprintCallable, Category = "Zone Roads")
	ZONEGRAPHREGIONS_API bool RemoveRoadPart(FZoneRoadId Road, double From, double To, const FZoneRoadConnectOptions& Options);

	// Roads that came with a level

	/** @return true if a level designer made this road. To protect such roads from players, ask before destroying them. */
	UFUNCTION(BlueprintPure, Category = "Zone Roads")
	ZONEGRAPHREGIONS_API bool IsLevelRoad(FZoneRoadId Road) const;

	/** @return the actor that has the zone shape of this road, for example a Blueprint with the mesh. Null for plain Zone Shape actors, which are only in the editor. */
	UFUNCTION(BlueprintPure, Category = "Zone Roads")
	ZONEGRAPHREGIONS_API AActor* GetRoadActor(FZoneRoadId Road) const;

	/** @return what is left of the roads of this actor. Empty if they were all destroyed, also in a loaded game: hide the mesh then. */
	UFUNCTION(BlueprintPure, Category = "Zone Roads")
	ZONEGRAPHREGIONS_API TArray<FZoneRoadId> FindRoadsOfActor(const AActor* Actor) const;

	/** Puts the closed lane tag of the settings on a lane, or takes it away. Agents already on the lane go on. */
	UFUNCTION(BlueprintCallable, Category = "Zone Roads")
	ZONEGRAPHREGIONS_API void SetLaneClosed(const FZoneLaneKey& Lane, bool bClosed);

	UFUNCTION(BlueprintPure, Category = "Zone Roads")
	bool FindNearestRoad(const FVector& Position, double MaxDistance, FZoneRoadId& Road, int32& Segment, float& Time, FVector& NearestPosition) const
	{
		return Network.FindNearestRoad(Position, MaxDistance, Road, Segment, Time, NearestPosition);
	}

	/** Copy of all roads for a save game. */
	UFUNCTION(BlueprintCallable, Category = "Zone Roads")
	FZoneRoadNetwork GetNetworkCopy() const { return Network; }

	/**
	 * Replaces all roads, for example with those of a save game. Roads that are the same are not built again. A saved network stays exactly as it was
	 * saved. Only loaded levels it never knew add their roads, so an empty network brings back the roads as the designers made them.
	 */
	UFUNCTION(BlueprintCallable, Category = "Zone Roads")
	ZONEGRAPHREGIONS_API void SetNetwork(const FZoneRoadNetwork& NewNetwork);

	/** For everything else. Changes are built like those above. */
	FZoneRoadNetwork& GetMutableNetwork() { return Network; }
	const FZoneRoadNetwork& GetNetwork() const { return Network; }

	// Building

	/** Builds and publishes all edits now instead of in the background, for example behind a loading screen. Not while Mass processors run. */
	UFUNCTION(BlueprintCallable, Category = "Zone Roads")
	ZONEGRAPHREGIONS_API void Flush();

	/** @return true if there are edits that are not published yet. */
	UFUNCTION(BlueprintPure, Category = "Zone Roads")
	bool IsBuilding() const { return Task.IsValid() || NeedsBuild(); }

	/** Builds every road again with the current settings. */
	UFUNCTION(BlueprintCallable, Category = "Zone Roads")
	void RebuildAll() { bRebuildAll = true; }

	/** Lanes can be read here, but old handles cannot be translated: use OnPublished for that. */
	UPROPERTY(BlueprintAssignable, Category = "Zone Roads")
	FOnZoneGraphRegionsChanged OnRegionsChanged;

	/** Before the old regions are removed. */
	FOnPrePublish OnPrePublish;

	/** After the new regions are registered. Everything that keeps lane handles must translate them here. */
	FOnPublished OnPublished;

	const FZoneGraphRegionBuildStats& GetLastBuildStats() const { return LastBuildStats; }

	// Lookup. May be called from any thread while nothing is published, so also from Mass processors.

	/** @return the current handle of a lane, invalid if it does not exist or is not published yet. */
	ZONEGRAPHREGIONS_API FZoneGraphLaneHandle FindLane(const FZoneLaneKey& Key) const;

	/** @return the permanent key of a lane. For a portal the key of the lane it stands for. */
	ZONEGRAPHREGIONS_API FZoneLaneKey GetLaneKey(const FZoneGraphLaneHandle Lane) const;

	/** @return the portal if the lane is one, else null. */
	ZONEGRAPHREGIONS_API const FZoneLanePortal* FindPortal(const FZoneGraphLaneHandle Lane) const;

	/** Replaces a portal and a distance along it by the real lane. @return false if the lane is not a portal. */
	ZONEGRAPHREGIONS_API bool ResolvePortal(FZoneGraphLaneHandle& InOutLane, float& InOutDistance, float& OutLaneLength) const;

	/** @return table of a region, or null if the handle is not from one or is out of date. */
	ZONEGRAPHREGIONS_API const FZoneGraphRegionTable* FindTable(const FZoneGraphDataHandle Handle) const;

protected:
	ZONEGRAPHREGIONS_API virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	struct FPublishedRegion
	{
		TWeakObjectPtr<AZoneGraphRegionData> Data;
		FZoneGraphDataHandle Handle;
		FZoneGraphRegionTable Table;
	};

	bool NeedsBuild() const { return bRebuildAll || Network.HasChanges() || !WaitingGraphs.IsEmpty(); }

	void OnLevelAdded(ULevel* Level, UWorld* World);

	/** Takes over the roads of a level. Its own graph stays until they are published. */
	void AddLevelRoads(const ULevel& Level);
	void AddRoadsOfVisibleLevels();

	void OnWorldTickStart(UWorld* World, ELevelTick TickType, float DeltaSeconds);
	void StartBuild();
	void Publish(FZoneGraphRegionBuildResult&& Result);
	void RemoveRegionData(UZoneGraphSubsystem& ZoneGraph, FPublishedRegion& Region, const bool bDestroy);

#if WITH_EDITOR
	void OnPreSettingsChanged(UObject* Object, const class FEditPropertyChain& PropertyChain);
	void OnSettingsChanged(UObject* Object, struct FPropertyChangedEvent& Event);
	FDelegateHandle PreSettingsChangedHandle;
	FDelegateHandle SettingsChangedHandle;
#endif

	UPROPERTY(Transient)
	FZoneRoadNetwork Network;

	FZoneGraphRegionBuilder Builder;
	UE::Tasks::TTask<FZoneGraphRegionBuildResult> Task;
	bool bRebuildAll = false;
	bool bWarnedAboutTags = false;

	/** By region number. */
	TArray<FPublishedRegion> Regions;

	/** Region of each slot of the ZoneGraph subsystem, which is the index of a data handle. */
	TMap<uint16, int32> RegionOfSlot;
	TMap<FZoneLaneKey, FZoneGraphLaneHandle> LaneOfKey;

	/** Graphs built in the editor whose roads are in the network now, before and while these are built. */
	TArray<TWeakObjectPtr<AZoneGraphData>> WaitingGraphs;
	TArray<TWeakObjectPtr<AZoneGraphData>> ReplacedGraphs;

	struct FLevelRoad
	{
		TWeakObjectPtr<const AZoneRoadLevelData> Data;
		TWeakObjectPtr<AActor> Actor;
	};

	/** By source. */
	TMap<FGuid, FLevelRoad> LevelRoads;

	FZoneGraphRegionBuildStats LastBuildStats;
	FDelegateHandle TickStartHandle;
	FDelegateHandle LevelAddedHandle;
};

template <>
struct TMassExternalSubsystemTraits<UZoneGraphRegionSubsystem> final
{
	enum
	{
		GameThreadOnly = false,
		ThreadSafeWrite = false
	};
};
