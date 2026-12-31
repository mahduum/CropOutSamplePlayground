#pragma once

#include "ZoneRoadConnection.h"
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

	/** Save games get everything, also what the engine did not mark for them, such as lane profiles and tags. */
	bool Serialize(FArchive& Ar);

	/** @return the new road, or an invalid id if the points are not finite or closer together than a road can be. */
	FZoneRoadId CreateRoad(const FZoneLaneProfileRef& Profile, TConstArrayView<FZoneRoadPoint> Points, const FZoneGraphTagMask Tags = FZoneGraphTagMask::None);

	/** Adds a road or junction as it is. @return invalid if its points do not make a road. */
	FZoneRoadId AddRoad(FZoneRoad Road);

	/**
	 * Adds the roads a designer placed in a level. From then on they are like all others and can be connected, split and destroyed. This happens once for
	 * each level: later calls add nothing, whatever was changed in the level since, so a saved network stays as it was saved.
	 * @param LevelId The same whenever this level is loaded at this place.
	 * @return number of roads and junctions that were added.
	 */
	int32 AddLevelRoads(const FZoneRoadNetwork& Level, const FTransform& LevelTransform, const FGuid& LevelId);

	/** @return what is left of the road that came from a zone shape: nothing, the road, or several parts if it was split. */
	TArray<FZoneRoadId> FindRoadsOfSource(const FGuid& Source) const;

	/** @return FZoneRoad::Source of a road of a level that was loaded at this place. */
	static FGuid GetPlacedSource(const FGuid& Source, const FTransform& LevelTransform);

	/** Also takes the road out of its junctions. */
	bool DestroyRoad(const FZoneRoadId Id);

	/** Gives the road another curve. Entries of junctions at its ends move along. */
	bool SetRoadPoints(const FZoneRoadId Id, TConstArrayView<FZoneRoadPoint> Points);

	/** Gives the road other lanes. Tag changes of its old lanes are dropped. */
	bool SetRoadProfile(const FZoneRoadId Id, const FZoneLaneProfileRef& Profile);

	/**
	 * Widens a road by a copy of one of its lanes, along its whole length. It gets lanes that no designer has to have made. The other lanes stay where they are
	 * and keep their keys and tag changes. Entries of junctions follow. This does not look for overlaps, FZoneRoadPlanner does.
	 * @param Lane index in the profile of the road. The new lane lies beside it, on the given side.
	 */
	bool AddLane(const FZoneRoadId Id, const int32 Lane, const EZoneRoadSide Side);

	/**
	 * Takes a lane out of a road, along its whole length. The lanes between it and the nearer edge move in, the others stay where they are. All that are left
	 * keep their keys and tag changes. If only the lanes of the designer's profile are left, the road has that profile again.
	 * @param Lane index in the profile of the road.
	 * @return false if it is the only lane. Remove the road then.
	 */
	bool RemoveLane(const FZoneRoadId Id, const int32 Lane);

	/**
	 * Makes lanes usable for roads of this network, without changing the profiles of the project.
	 * @param Lanes Name and ID are those of the designer's profile they were made from.
	 * @return the profile of the project that has exactly these lanes, or one of this network.
	 */
	FZoneLaneProfileRef AddProfile(const FZoneLaneProfile& Lanes);

	/** @return for each lane of a road the road that its lane goes on in at this end without a junction, or an invalid id. */
	TArray<FZoneRoadId> FindRoadsOfLanes(const FZoneRoadEndRef& End) const;

	/** @return permanent id of a lane, see FZoneLaneKey::Lane, or -1. */
	int32 GetLaneId(const FZoneLaneProfileRef& Profile, const int32 Lane) const;

	/** @return index in the profile of the lane with this id, or -1. */
	int32 FindLaneIndex(const FZoneLaneProfileRef& Profile, const int32 LaneId) const;

	/** @return lanes of a road, also if it was widened during play. The ID in it is that of the designer's profile. */
	const FZoneLaneProfile* FindProfile(const FZoneLaneProfileRef& Profile) const;

	/** @return true if a road can go on in one with the other profile. */
	bool HaveSameLanes(const FZoneLaneProfileRef& A, const FZoneLaneProfileRef& B) const;

	/** Profiles made during play. */
	const TMap<FGuid, FZoneRoadProfile>& GetMadeProfiles() const { return Profiles; }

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

	/**
	 * Creates a road, connects each end to the best that is within reach and makes junctions with the roads it crosses. An end that cannot be connected stays
	 * loose. For a choice between connections, a preview or the reason why it is not possible use FZoneRoadPlanner.
	 * @return the first part of the road, or an invalid id if it cannot be built, for example because it would lie on another one. Nothing is changed then.
	 */
	FZoneRoadId CreateConnectedRoad(const FZoneLaneProfileRef& Profile, TConstArrayView<FZoneRoadPoint> Points, const FZoneGraphTagMask Tags,
		const FZoneRoadConnectOptions& Options, bool& bOutStartConnected, bool& bOutEndConnected);

	/** @return the junction a road end belongs to, or an invalid id. */
	FZoneRoadId FindJunctionOf(const FZoneRoadEndRef& End) const;

	/** @return true if the end belongs to a junction, or lies at an opening so that it is linked with it. */
	bool IsAtJunction(const FZoneRoadEndRef& End) const;

	/** @return ends within the snap distance that are in no junction, in a fixed order. */
	TArray<FZoneRoadEndRef> FindLooseEnds(const FVector& Position) const;

	/** @return true if nothing uses this entry of the junction: no road belongs to it or lies at it. */
	bool IsOpeningFree(const FZoneRoadId Junction, const FZoneRoadJunctionEntry& Entry) const;

	/** Gives an opening to the end of a road, which should lie there already. */
	bool UseOpening(const FZoneRoadId Junction, const int32 EntryId, const FZoneRoadEndRef& End);

	/** Gives openings to the roads that already lie at them. */
	void BindOpenings(const FZoneRoadId Junction);

	/** Copy of the roads that touch the box, with everything their junctions need. It can be edited like a network of its own. */
	FZoneRoadNetwork CopyNearby(const FBox& Box) const;

	/** The same for these roads and junctions. */
	FZoneRoadNetwork CopyRoads(TSet<FZoneRoadId> Ids) const;

	/**
	 * Takes over the edits that were made on a copy, as one edit.
	 * @param Before the copy as it was, `After` the same with its edits.
	 * @return false if one of these roads was changed here since. Nothing is changed then.
	 */
	bool ApplyChanges(const FZoneRoadNetwork& Before, const FZoneRoadNetwork& After);

	bool SetTurnRestrictions(const FZoneRoadId Junction, const FZoneRoadEndRef& End, const EZoneShapeLaneConnectionRestrictions Restrictions, const float InnerTurnRadius);

	/** Changes the tags of one lane without tessellating anything. The change stays until it is replaced or the road is destroyed. */
	void SetLaneTags(const FZoneLaneKey& Lane, const FZoneLaneTagChange& Change);
	FZoneLaneTagChange GetLaneTags(const FZoneLaneKey& Lane) const;

	const FZoneRoad* FindRoad(const FZoneRoadId Id) const { return Roads.Find(Id); }
	const TMap<FZoneRoadId, FZoneRoad>& GetRoads() const { return Roads; }

	/** Tag changes of the lanes of one road. */
	const TMap<FZoneLaneKey, FZoneLaneTagChange>* FindLaneTags(const FZoneRoadId Id) const;

	/** @return the nearest place on a road curve, or false if none is within the distance. */
	bool FindNearestRoad(const FVector& Position, const double MaxDistance, FZoneRoadId& OutRoad, int32& OutSegment, float& OutTime, FVector& OutPosition,
		const FZoneRoadId Ignore = FZoneRoadId()) const;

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
	FZoneRoadProfile GetEditableProfile(const FZoneLaneProfileRef& Profile) const;
	bool SetLanes(const FZoneRoadId Id, FZoneRoadProfile&& Lanes, const double MoveRight);
	void UpdateJunctionsOf(const FZoneRoadId Road);
	void ReplaceEnd(const FZoneRoadEndRef& From, const FZoneRoadEndRef& To);

	UPROPERTY(SaveGame)
	TMap<FZoneRoadId, FZoneRoad> Roads;

	/** Only roads that have changed lane tags. */
	UPROPERTY(SaveGame)
	TMap<FZoneRoadId, FZoneRoadLaneTags> LaneTags;

	/** Lanes of widened roads. Their ids come from their content, so they are the same everywhere. */
	UPROPERTY(SaveGame)
	TMap<FGuid, FZoneRoadProfile> Profiles;

	/** Levels whose roads were added, also those that had none. */
	UPROPERTY(SaveGame)
	TSet<FGuid> KnownLevels;

	UPROPERTY(SaveGame)
	int64 LastRoadId = 0;

	TSet<FZoneRoadId> Changed;
};

template <>
struct TStructOpsTypeTraits<FZoneRoadNetwork> : public TStructOpsTypeTraitsBase2<FZoneRoadNetwork>
{
	enum
	{
		WithSerializer = true
	};
};
