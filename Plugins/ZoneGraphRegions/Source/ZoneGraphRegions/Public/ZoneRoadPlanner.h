#pragma once

#include "ZoneRoadConnection.h"
#include "ZoneRoadNetwork.h"
#include "ZoneRoadPlanner.generated.h"

struct FZoneGraphRegionTable;
struct FZoneGraphStorage;
struct FZoneRoadPath;

/** A road as the player draws it. */
USTRUCT(BlueprintType)
struct FZoneRoadDrawing
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = ZoneRoad)
	TArray<FZoneRoadPoint> Points;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = ZoneRoad)
	FZoneLaneProfileRef Profile;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = ZoneRoad)
	FZoneGraphTagMask Tags = FZoneGraphTagMask::None;

	/** The road has to have exactly these lanes. Otherwise their directions change if they do not fit the road or opening that an end goes on into. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = ZoneRoad)
	bool bKeepLanes = false;

	/** What to do at the ends. They move to the place of the connection. */
	UPROPERTY(BlueprintReadWrite, Category = ZoneRoad)
	FZoneRoadConnection Start;

	UPROPERTY(BlueprintReadWrite, Category = ZoneRoad)
	FZoneRoadConnection End;
};

/** A lane as it would be, for a preview. */
USTRUCT(BlueprintType)
struct FZoneRoadPreviewLane
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	TArray<FVector> Points;

	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	TArray<FVector> Ups;

	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	float Width = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	FZoneRoadId Road;

	/** The new road and its junctions, or what is removed. The other lanes belong to roads that only get shorter. */
	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	bool bHighlight = false;
};

/** Part of a road that gets one more lane. */
USTRUCT(BlueprintType)
struct FZoneRoadStretch
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = ZoneRoad)
	FZoneRoadId Road;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = ZoneRoad)
	EZoneRoadSide Side = EZoneRoadSide::Right;

	/** Distance from the start of the road. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = ZoneRoad, meta = (ForceUnits = "cm"))
	double From = 0.0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = ZoneRoad, meta = (ForceUnits = "cm"))
	double To = 0.0;
};

/** Everything that building or removing a road would change. Nothing in the game changes until the plan is applied. */
USTRUCT(BlueprintType)
struct FZoneRoadPlan
{
	GENERATED_BODY()

	bool IsPossible() const { return Problem == EZoneRoadProblem::None; }

	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	EZoneRoadProblem Problem = EZoneRoadProblem::Gone;

	/** Where the problem is. */
	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	FVector ProblemPosition = FVector::ZeroVector;

	/** Number of roads that get a junction with the new road because it crosses them. */
	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	int32 NumCrossings = 0;

	/** True if roads get another lane and there is no new road. */
	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	bool bAddsLane = false;

	/** The new road in order. Several parts if it crosses others. If a lane is added, the parts of roads that get it. */
	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	TArray<FZoneRoadId> NewRoads;

	/** Junctions that are new or get one more road. */
	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	TArray<FZoneRoadId> Junctions;

	/** Lanes of everything that changes. Only filled by FZoneRoadPlanner::BuildPreview, and for removals. */
	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	TArray<FZoneRoadPreviewLane> Preview;

	/** The roads nearby, before and after. */
	UPROPERTY()
	FZoneRoadNetwork Before;

	UPROPERTY()
	FZoneRoadNetwork After;

	/** Which ends of the new road have to have lanes that go on. */
	bool bStartConnected = false;
	bool bEndConnected = false;
};

/**
 * Finds out how a road can be connected and works out what building it changes. All edits are made on a copy of the roads nearby: a plan that is not possible is
 * thrown away, and one that is possible is copied back as a single edit, so the game gets exactly what the preview showed.
 * Use it only for a moment: the roads are copied once, when it is made.
 */
class FZoneRoadPlanner
{
public:
	/** Copies the roads around these places: all points that will be drawn. */
	ZONEGRAPHREGIONS_API FZoneRoadPlanner(const FZoneRoadNetwork& Network, TConstArrayView<FVector> Places, const FZoneRoadConnectOptions& InOptions);
	ZONEGRAPHREGIONS_API ~FZoneRoadPlanner();
	UE_NONCOPYABLE(FZoneRoadPlanner);

	/** Makes lanes usable for drawings, see FZoneRoadNetwork::AddProfile. */
	ZONEGRAPHREGIONS_API FZoneLaneProfileRef AddProfile(const FZoneLaneProfile& Lanes);

	/**
	 * All ways to connect one end of a new road at this place, best first, the loose end last. Whether they are possible depends on the drawing.
	 * Where another road ends, the new one goes on in as many of its lanes as it has itself: those next to each other that are nearest to the place and free.
	 * If it has more, it goes on in all of them, and lanes with the same direction are doubled until it has all of its own.
	 */
	ZONEGRAPHREGIONS_API TArray<FZoneRoadConnection> FindConnections(const FVector& Position, const EZoneRoadEnd NewEnd, const FZoneLaneProfileRef& Profile, const bool bKeepLanes = false) const;

	/** Gives the drawing the lanes of what this end goes on into, and keeps them for the other end. Nothing happens if the connection has no lanes to go on in. */
	ZONEGRAPHREGIONS_API void InheritLanes(FZoneRoadDrawing& Drawing, const FZoneRoadConnection& Connection, const EZoneRoadEnd NewEnd) const;

	/** The same for a road that is drawn, with the problem of each option. Every end is judged alone, as if the other one stayed loose and nothing was crossed. */
	ZONEGRAPHREGIONS_API TArray<FZoneRoadConnection> FindConnections(const FZoneRoadDrawing& Drawing, const EZoneRoadEnd NewEnd) const;

	/** Works out a new road with its connections and crossings. */
	ZONEGRAPHREGIONS_API FZoneRoadPlan MakePlan(const FZoneRoadDrawing& Drawing) const;

	/** Works out one more lane for the roads that the drawing runs alongside. It is like the lanes on that side that carry the same traffic as the drawn road. */
	ZONEGRAPHREGIONS_API FZoneRoadPlan MakeLanePlan(const FZoneRoadDrawing& Drawing) const;

	/**
	 * The same for given parts of roads, at most one for each road. Where the lane begins and ends in the middle of a road, a junction joins the narrow and the
	 * wide part. If the rest of the road is too short for that, the lane goes on to its end.
	 * @param Traffic a profile whose main lanes say what kind of lane to add.
	 */
	ZONEGRAPHREGIONS_API FZoneRoadPlan MakeLanePlan(TConstArrayView<FZoneRoadStretch> Stretches, const FZoneLaneProfileRef& Traffic) const;

	/** Tries the best connections at both ends. An end that cannot be connected stays loose. The plan has a problem if the road cannot be built at all. */
	ZONEGRAPHREGIONS_API FZoneRoadPlan MakeBestPlan(FZoneRoadDrawing Drawing) const;

	/**
	 * Works out what is left if a road is removed between two distances from its start. Pieces shorter than MinPieceLength are removed as well, and junctions made
	 * during play that have fewer than two roads left.
	 */
	ZONEGRAPHREGIONS_API FZoneRoadPlan MakeRemoval(const FZoneRoadId Road, double From, double To) const;

	/**
	 * Works out what is left if one lane is taken away from a road between two distances from its start. Where it begins and ends in the middle of the road, a
	 * junction joins the wide and the narrow part. Such a junction goes again when both of its roads have the same lanes.
	 * @param LaneId see FindLaneAt and FZoneLaneKey::Lane.
	 */
	ZONEGRAPHREGIONS_API FZoneRoadPlan MakeLaneRemoval(const FZoneRoadId Road, const int32 LaneId, double From, double To) const;

	/** @return id of the lane of this road that is nearest to the position, or -1. */
	ZONEGRAPHREGIONS_API int32 FindLaneAt(const FZoneRoadId Road, const FVector& Position) const;

	/** Builds the lanes of a plan. They can still show that lanes do not fit together, because of their directions or tags: the plan has a problem then. */
	ZONEGRAPHREGIONS_API static void BuildPreview(FZoneRoadPlan& Plan);

	/** Builds the lanes of these roads alone, as the game would, and hands them over. */
	static void BuildLanes(FZoneRoadNetwork Network, TFunctionRef<void(const FZoneGraphStorage&, const FZoneGraphRegionTable&)> Function);

	/** @return length of a road, or a negative number if it is not nearby. */
	ZONEGRAPHREGIONS_API double GetRoadLength(const FZoneRoadId Road) const;

	/** @return distance from the start of this road that is nearest to the position, or a negative number. */
	ZONEGRAPHREGIONS_API double GetDistanceAlong(const FZoneRoadId Road, const FVector& Position) const;

private:
	struct FNode;
	struct FPart;
	struct FLaneChange;

	FZoneRoadPlan MakePlan(const FZoneRoadDrawing& Drawing, const bool bConnectCrossings, const bool bCheckOverlaps) const;
	bool GetPlace(const FZoneRoadConnection& Connection, FVector& OutPlace) const;
	FZoneLaneProfile GetInheritedLanes(const FZoneRoadConnection& Connection, const EZoneRoadEnd NewEnd) const;
	FZoneLaneProfile GetFittedLanes(const FZoneRoadConnection& Connection, const EZoneRoadEnd NewEnd, const FZoneLaneProfileRef& Profile, FVector2D& OutExtraWidth) const;
	EZoneRoadProblem MakeRoomToWiden(TArray<FZoneRoadPoint>& Points, const EZoneRoadEnd NewEnd, const FZoneRoadConnection& Connection, const FVector2D& ExtraWidth) const;
	bool IsWideningBlocked(const FZoneRoadPlan& Plan, const FZoneRoadId Junction, FVector& OutPlace) const;
	bool CanInherit(const FZoneRoadConnection& Connection, const EZoneRoadEnd NewEnd, const FZoneLaneProfileRef& Profile, const bool bKeepLanes) const;
	bool FindLanesToContinue(const FVector& Position, const EZoneRoadEnd NewEnd, const FZoneLaneProfileRef& Profile, const bool bKeepLanes, FZoneRoadConnection& Connection) const;
	EZoneRoadProblem CheckAngles(const FNode& Node) const;
	bool KeepsLanesOf(const FZoneRoadNetwork& After, const FZoneRoadEndRef& OldEnd, const FZoneRoadEndRef& NewEnd) const;
	FZoneRoadConnection ResolveJunction(const FZoneRoadConnection& Connection, const FZoneRoadDrawing& Drawing, const EZoneRoadEnd NewEnd) const;
	EZoneRoadProblem AlignEnd(TArray<FZoneRoadPoint>& Points, const EZoneRoadEnd NewEnd, const FZoneRoadConnection& Connection) const;
	EZoneRoadProblem AddEndNode(const FZoneRoadConnection& Connection, const EZoneRoadEnd NewEnd, TArray<FPart>& Parts, TArray<FNode>& Nodes) const;
	EZoneRoadProblem AddCrossings(const FZoneRoadConnection& Start, const FZoneRoadConnection& End, TArray<FPart>& Parts, TArray<FNode>& Nodes, FVector& OutPlace) const;
	bool UpdateSetback(FNode& Node, const double CornerRadius) const;
	EZoneRoadProblem Cut(FZoneRoadNetwork& After, FPart& Part, TArray<FNode>& Nodes, FVector& OutPlace) const;
	/** Adds the lanes of a road to a preview, highlighted. @param OnlyLane id of a lane, or -1 for all. */
	void ShowAlone(const FZoneRoad& Road, const int32 OnlyLane, TArray<FZoneRoadPreviewLane>& OutLanes) const;
	double GetMinLaneRest() const;
	EZoneRoadProblem ChangeLanes(TArray<FLaneChange>& Lanes, FZoneRoadPlan& Plan, FVector& OutPlace) const;
	int32 FindOrAddPart(const FZoneRoadId Id, TArray<FPart>& Parts) const;
	bool IsThroughJunction(const FZoneRoad& Junction, const FZoneRoadPath& Path, const double Width) const;
	bool FindLaneOption(const FZoneRoadDrawing& Drawing, FZoneRoadConnection& OutOption) const;
	TArray<FZoneRoadStretch> FindStretches(const FZoneRoadDrawing& Drawing) const;
	bool FindOverlap(const FZoneRoadNetwork& After, TConstArrayView<FZoneRoadId> NewRoads, const bool bPassesOver, FVector& OutPlace) const;
	bool IsOnRoad(const FZoneRoadDrawing& Drawing, const EZoneRoadEnd NewEnd) const;

	FZoneRoadConnectOptions Options;

	/** The roads nearby. They never change; mutable only because lanes that a new road inherits are added to its profiles. */
	mutable FZoneRoadNetwork Local;
	TMap<FZoneRoadId, TSharedRef<const FZoneRoadPath>> Paths;
	TArray<FZoneRoadId> Ids;
};
