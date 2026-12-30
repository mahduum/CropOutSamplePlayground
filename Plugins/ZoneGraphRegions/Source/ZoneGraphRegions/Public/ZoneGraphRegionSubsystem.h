#pragma once

#include "Engine/EngineBaseTypes.h"
#include "Mass/ExternalSubsystemTraits.h"
#include "Subsystems/WorldSubsystem.h"
#include "Tasks/Task.h"
#include "ZoneGraphRegionBuilder.h"
#include "ZoneRoadNetwork.h"
#include "ZoneGraphRegionSubsystem.generated.h"

class AZoneGraphRegionData;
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

	/** Replaces all roads, for example with those of a save game. Roads that are the same are not built again. */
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
	bool IsBuilding() const { return Task.IsValid() || bRebuildAll || Network.HasChanges(); }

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

	FZoneGraphRegionBuildStats LastBuildStats;
	FDelegateHandle TickStartHandle;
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
