#pragma once

#include "ZoneRoadTypes.h"

struct FZoneRoadNetwork;
struct FZoneShapeLaneInternalLink;

/** Short copy of a lane that continues in another region. Links cannot leave a graph data, so agents step onto the copy and are moved to the real lane. */
struct FZoneLanePortal
{
	bool operator==(const FZoneLanePortal& Other) const { return Target == Other.Target && bAtStart == Other.bAtStart; }

	FZoneLaneKey Target;

	/** Which end of the target was copied. */
	bool bAtStart = true;

	/** Distance along the target where the copy begins. */
	float StartDistance = 0.0f;
};

/** What the lanes of a region are, next to its FZoneGraphStorage. The portals follow after the lanes in the storage. */
struct FZoneGraphRegionTable
{
	TArray<FZoneLaneKey> LaneKeys;

	/** Hash of the shape, width and original tags of each lane. */
	TArray<uint32> LaneHashes;

	/** Tags of each lane without the changes of the game. */
	TArray<FZoneGraphTagMask> LaneTags;

	TArray<FZoneLanePortal> Portals;
};

struct FZoneGraphBuiltRegion
{
	/** Stays the same as long as the region has roads, then it is used for another one. */
	int32 Region = INDEX_NONE;

	/** Empty if the region has no lanes left. */
	FZoneGraphStorage Storage;
	FZoneGraphRegionTable Table;
};

struct FZoneGraphRegionBuildStats
{
	int32 ChangedRoads = 0;
	int32 TessellatedRoads = 0;
	int32 BuiltRegions = 0;
	double Milliseconds = 0.0;
};

struct FZoneGraphRegionBuildResult
{
	TArray<FZoneGraphBuiltRegion> Regions;
	FZoneGraphRegionBuildStats Stats;
};

/** Copy of everything a build reads, so that the game can go on changing its roads. */
struct FZoneGraphRegionBuildInput
{
	struct FChangedRoad
	{
		FZoneRoadId Id;

		/** Not set if the road was destroyed. */
		TOptional<FZoneRoad> Road;
		TMap<FZoneLaneKey, FZoneLaneTagChange> LaneTags;
	};

	/** Takes the changes of the network and copies the current settings. Game thread only. */
	ZONEGRAPHREGIONS_API static FZoneGraphRegionBuildInput Take(FZoneRoadNetwork& Network);

	TArray<FChangedRoad> Changes;
	TMap<FGuid, FZoneLaneProfile> Profiles;

	/** Permanent ids of the lanes, only of profiles made during play. In the others it is the index. */
	TMap<FGuid, TArray<int32>> LaneIds;
	FZoneGraphTagMask LaneConnectionMask = FZoneGraphTagMask::All;
	FZoneGraphTag PortalTag;
	double RegionSize = 0.0;
	double SnapDistance = 0.0;
	double SnapAngle = 0.0;
	double PortalLength = 100.0;
	bool bLanesToUnusedOpenings = false;

	/** Tessellates everything again, after the settings changed. */
	bool bRebuildAll = false;
};

/**
 * Turns changed roads into changed regions. It remembers the tessellated roads, so an edit costs only the roads it touches and the regions they are in.
 * The result depends only on the roads, not on the order they were built in. One build at a time, on any thread.
 */
class ZONEGRAPHREGIONS_API FZoneGraphRegionBuilder
{
public:
	FZoneGraphRegionBuilder();
	~FZoneGraphRegionBuilder();
	UE_NONCOPYABLE(FZoneGraphRegionBuilder);

	FZoneGraphRegionBuildResult Build(const FZoneGraphRegionBuildInput& Input);

private:
	struct FConnectorId
	{
		bool operator==(const FConnectorId& Other) const { return Road == Other.Road && Entry == Other.Entry; }
		bool operator<(const FConnectorId& Other) const { return Road == Other.Road ? Entry < Other.Entry : Road < Other.Road; }

		FZoneRoadId Road;
		int32 Entry = 0;
	};

	/** The end of a road or an entry of a junction, where it can snap to another one. */
	struct FConnector
	{
		FConnectorId Id;
		FVector Position;

		/** Away from its road or junction. */
		FVector Outward;
		FVector Up;
		FGuid Profile;

		/** True if the profile has to be mirrored to see it while looking outward. */
		bool bMirrored = false;
		bool bJunction = false;
	};

	struct FLaneEnd
	{
		bool operator==(const FLaneEnd& Other) const { return Road == Other.Road && Lane == Other.Lane && bStart == Other.bStart; }

		FZoneRoadId Road;
		int32 Lane = 0;
		bool bStart = false;
	};

	struct FGeometry;

	struct FBuiltRoad
	{
		FZoneRoad Drawn;

		/** With its ends snapped to those of its neighbours. */
		FZoneRoad Snapped;
		TMap<FZoneLaneKey, FZoneLaneTagChange> LaneTags;
		TSharedPtr<const FGeometry> Geometry;
		int32 Region = INDEX_NONE;
	};

	struct FRegion
	{
		FIntPoint Cell = FIntPoint::ZeroValue;
		TSet<FZoneRoadId> Roads;
	};

	static TArray<FConnector> GetConnectors(const FZoneRoadId Id, const FZoneRoad& Road);
	bool FindConnector(const FConnectorId& Id, FConnector& OutConnector) const;
	void AddConnectors(const FZoneRoadId Id, const FZoneRoad& Road, TArray<FVector>& OutPlaces);
	void RemoveConnectors(const FZoneRoadId Id, const FZoneRoad& Road, TArray<FVector>& OutPlaces);
	void FindRoadsNear(const FVector& Position, const double Distance, TSet<FZoneRoadId>& OutRoads) const;
	bool FindBestMatch(const FZoneGraphRegionBuildInput& Input, const FConnector& Connector, FConnector& OutMatch) const;
	FZoneRoad Snap(const FZoneGraphRegionBuildInput& Input, const FZoneRoadId Id, const FZoneRoad& Road) const;

	static TSharedPtr<const FGeometry> Tessellate(const FZoneGraphRegionBuildInput& Input, const FZoneRoadId Id, const FZoneRoad& Road);
	void AddLaneEnds(const FZoneRoadId Id, const FGeometry& Geometry);
	void RemoveLaneEnds(const FZoneRoadId Id, const FGeometry& Geometry);
	void MarkDirty(const FBuiltRoad& Road, TSet<int32>& DirtyRegions) const;
	void MoveToRegion(const FZoneGraphRegionBuildInput& Input, const FZoneRoadId Id, FBuiltRoad& Road);
	FZoneGraphBuiltRegion BuildRegion(const FZoneGraphRegionBuildInput& Input, const int32 RegionIndex) const;

	template <typename FunctionType>
	void ForEachLaneEndNear(const FVector& Position, FunctionType&& Function) const;

	TMap<FZoneRoadId, FBuiltRoad> Roads;
	TArray<FRegion> Regions;
	TArray<int32> FreeRegions;
	TMap<FIntPoint, int32> RegionOfCell;

	/** Ends as they were drawn, so that a snapped end does not pull others along. */
	TMultiMap<FIntVector, FConnectorId> ConnectorGrid;
	double ConnectorCellSize = 0.0;

	TMultiMap<FIntVector, FLaneEnd> LaneEndGrid;
};
