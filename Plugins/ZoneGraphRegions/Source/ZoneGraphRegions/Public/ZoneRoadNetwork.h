#pragma once

#include "ZoneRoadTypes.h"
#include "ZoneRoadNetwork.generated.h"

/** Tag changes of the lanes of one road. */
USTRUCT()
struct FZoneRoadLaneTags
{
	GENERATED_BODY()

	UPROPERTY(SaveGame)
	TMap<FZoneLaneKey, FZoneLaneTagChange> Lanes;
};

/**
 * All roads and junctions of a world. This is the only truth: the lanes are always built from it. Plain data, so it can be put into a save game as it is
 * and edited without a world. In a game use the functions of UZoneGraphRegionSubsystem, which own one of these.
 */
USTRUCT(BlueprintType)
struct ZONEGRAPHREGIONS_API FZoneRoadNetwork
{
	GENERATED_BODY()

	/** @return the new road, or an invalid id if the points are not finite or closer together than a road can be. */
	FZoneRoadId CreateRoad(const FZoneLaneProfileRef& Profile, TConstArrayView<FZoneRoadPoint> Points, const FZoneGraphTagMask Tags = FZoneGraphTagMask::None);

	/** Also takes the road out of its junctions. */
	bool DestroyRoad(const FZoneRoadId Id);

	/** Gives the road another curve. Entries of junctions at its ends move along. */
	bool SetRoadPoints(const FZoneRoadId Id, TConstArrayView<FZoneRoadPoint> Points);

	/** Gives the road other lanes. Tag changes of its old lanes are dropped. */
	bool SetRoadProfile(const FZoneRoadId Id, const FZoneLaneProfileRef& Profile);

	bool SetRoadTags(const FZoneRoadId Id, const FZoneGraphTagMask Tags);

	/** Puts the road into the region of a place instead of the region of its centre, see FZoneRoad::RegionAnchor. */
	bool SetRegionAnchor(const FZoneRoadId Id, const FVector& Anchor);
	bool ClearRegionAnchor(const FZoneRoadId Id);

	/**
	 * Cuts a road in two. The first part keeps the id, the second gets the tag changes and the junctions at the far end.
	 * @param Segment curve between two points, counted from zero.
	 * @param Time place on that curve, 0 to 1.
	 * @param Setback removed on both sides of the cut, for a junction. See GetSetback.
	 * @return the second part, or an invalid id if one part would be too short. Nothing is changed then.
	 */
	FZoneRoadId SplitRoad(const FZoneRoadId Id, const int32 Segment, const float Time, const float Setback);

	/** Joins two roads whose ends meet, `Other` is destroyed. Fails if they do not meet or differ in lanes, tags or tag changes. */
	bool MergeRoads(const FZoneRoadId Id, const FZoneRoadId Other);

	/** Connects road ends. With fewer than two entries it has no lanes, but stays until it is destroyed. */
	FZoneRoadId CreateJunction(TConstArrayView<FZoneRoadEndRef> Ends, const FZoneGraphTagMask Tags = FZoneGraphTagMask::None,
		const EZoneShapePolygonRoutingType Routing = EZoneShapePolygonRoutingType::Bezier);

	/** Changes which road ends meet in a junction. Ends that stay keep their entries, and with them the keys of their lanes. */
	bool SetJunctionEnds(const FZoneRoadId Junction, TConstArrayView<FZoneRoadEndRef> Ends);

	bool SetTurnRestrictions(const FZoneRoadId Junction, const FZoneRoadEndRef& End, const EZoneShapeLaneConnectionRestrictions Restrictions, const float InnerTurnRadius);

	/** Changes the tags of one lane without tessellating anything. The change stays until it is replaced or the road is destroyed. */
	void SetLaneTags(const FZoneLaneKey& Lane, const FZoneLaneTagChange& Change);
	FZoneLaneTagChange GetLaneTags(const FZoneLaneKey& Lane) const;

	const FZoneRoad* FindRoad(const FZoneRoadId Id) const { return Roads.Find(Id); }
	const TMap<FZoneRoadId, FZoneRoad>& GetRoads() const { return Roads; }

	/** Tag changes of the lanes of one road. */
	const TMap<FZoneLaneKey, FZoneLaneTagChange>* FindLaneTags(const FZoneRoadId Id) const;

	/** @return the nearest place on a road curve, or false if none is within the distance. */
	bool FindNearestRoad(const FVector& Position, const double MaxDistance, FZoneRoadId& OutRoad, int32& OutSegment, float& OutTime, FVector& OutPosition) const;

	/** Roads changed since the last call, including destroyed ones. */
	bool HasChanges() const { return !Changed.IsEmpty(); }
	TArray<FZoneRoadId> TakeChanges();

	/** Marks every road as changed, for example after loading. */
	void MarkAllChanged();
	void MarkChanged(TConstArrayView<FZoneRoadId> Ids) { Changed.Append(Ids); }

	/** How far a road must end before the crossing point so that its corner with the next road, `Angle` degrees away, has the given radius. */
	static float GetSetback(const float Width, const float NextWidth, const float Angle, const float Radius);

	/** Points on a smooth curve through the positions. */
	static TArray<FZoneRoadPoint> MakeSmoothPoints(TConstArrayView<FVector> Positions);

private:
	bool UpdateEntry(FZoneRoadJunctionEntry& Entry) const;
	void UpdateJunctionsOf(const FZoneRoadId Road);
	void ReplaceEnd(const FZoneRoadEndRef& From, const FZoneRoadEndRef& To);

	UPROPERTY(SaveGame)
	TMap<FZoneRoadId, FZoneRoad> Roads;

	/** Only roads that have changed lane tags. */
	UPROPERTY(SaveGame)
	TMap<FZoneRoadId, FZoneRoadLaneTags> LaneTags;

	UPROPERTY(SaveGame)
	int64 LastRoadId = 0;

	TSet<FZoneRoadId> Changed;
};
