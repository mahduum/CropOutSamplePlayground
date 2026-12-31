#pragma once

#include "ZoneRoadTypes.h"
#include "ZoneRoadConnection.generated.h"

/** What the end of a new road can be connected to. */
UENUM(BlueprintType)
enum class EZoneRoadConnectionType : uint8
{
	None,		// The end stays loose.
	Continue,	// Goes on where another road ends: lane for lane, in all of its lanes or in those at the cursor. With more lanes than it has, a short piece widens the road.
	Opening,	// Opening of a crossing that a designer made and nothing uses.
	RoadEnd,	// New junction where one or more roads end.
	RoadMiddle,	// New junction somewhere along a road.
	Junction,	// One more road at a junction.
	AddLane,	// No new road: the roads that the drawing runs alongside get one more lane there.
};

/** Why a road cannot be built. */
UENUM(BlueprintType)
enum class EZoneRoadProblem : uint8
{
	None,
	TooShort,			// The new road is too short.
	OtherTooShort,		// The other road leaves no room for a junction here.
	AngleTooSmall,		// Two roads would lie on top of each other at the junction.
	TurnTooSharp,		// No lane may turn that sharply, see Lane Connection Angle in the settings of the Zone Graph plugin.
	CrossingsTooClose,	// Two junctions of the new road are too close to each other.
	ThroughJunction,	// The road runs through a junction it is not connected to.
	Overlap,			// The road would partly lie on another one.
	LanesDoNotFit,		// The junction would have no lanes to or from the new road.
	Gone,				// What it was to be connected to has changed.
	OnlyLane,			// The road has no other lane, so the road itself has to be removed.
	NoWayOn,			// A lane would end at a junction from which nothing leads on.
	NotSquare,			// Junctions need roads that meet at nearly a right angle, see Max Skew.
};

/** One way to connect the end of a new road. It does not matter who made the other road. */
USTRUCT(BlueprintType)
struct FZoneRoadConnection
{
	GENERATED_BODY()

	/** @return true if this is the same option in another frame. Its place along a road may have moved, but not to another pass of a road that comes by twice. */
	ZONEGRAPHREGIONS_API bool IsSameAs(const FZoneRoadConnection& Other) const;

	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	EZoneRoadConnectionType Type = EZoneRoadConnectionType::None;

	/** The other road, or the junction for openings and junctions. */
	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	FZoneRoadId Road;

	/** Opening: id of the entry. */
	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	int32 Entry = INDEX_NONE;

	/** Continue and road end: which end. */
	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	EZoneRoadEnd End = EZoneRoadEnd::Start;

	/** Continue: the lanes that go on, as a range in the profile of the other road. The new road always has as many lanes as were drawn, and their directions if they fit these. */
	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	int32 FirstLane = INDEX_NONE;

	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	int32 NumLanes = 0;

	/** Continue: false if the other road has more lanes than those. */
	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	bool bAllLanes = true;

	/** Continue: how many lanes the new road has more than the other one. */
	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	int32 NumExtraLanes = 0;

	/** Add a lane: on which side of the other road. */
	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	EZoneRoadSide Side = EZoneRoadSide::Left;

	/** Middle of a road: distance from its start. */
	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	double Along = 0.0;

	/** Where the roads would meet. */
	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	FVector Position = FVector::ZeroVector;

	/** From the place that was asked for. */
	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	double Distance = 0.0;

	/** The lower the better. */
	double Score = 0.0;

	/** Why this option cannot be used for the road that is drawn. */
	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	EZoneRoadProblem Problem = EZoneRoadProblem::None;
};

/** How roads are connected. */
USTRUCT(BlueprintType)
struct FZoneRoadConnectOptions
{
	GENERATED_BODY()

	/** How far from its end a new road looks for something to connect to. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = ZoneRoad, meta = (ClampMin = 0, ForceUnits = "cm"))
	double MaxDistance = 500.0;

	/** Largest bend with which a road may continue another one or go into an opening. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = ZoneRoad, meta = (ClampMin = 0, ClampMax = 90, ForceUnits = "deg"))
	float MaxBend = 60.0f;

	/** How far from a right angle roads may meet at a junction. Where one road ends, a road at a smaller angle continues its lanes instead. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = ZoneRoad, meta = (ClampMin = 0, ClampMax = 70, ForceUnits = "deg"))
	float MaxSkew = 30.0f;

	/** Radius of the corners of new junctions. Made smaller if the roads are too short for it. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = ZoneRoad, meta = (ClampMin = 0, ForceUnits = "cm"))
	float CornerRadius = 300.0f;

	/** Shorter pieces of road are not left over. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = ZoneRoad, meta = (ClampMin = 10, ForceUnits = "cm"))
	double MinPieceLength = 100.0;

	/** Roads with at least this much height between them do not touch each other. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = ZoneRoad, meta = (ClampMin = 0, ForceUnits = "cm"))
	double ClearHeight = 300.0;

	/** How deep the edges of two roads may overlap. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = ZoneRoad, meta = (ClampMin = 0, ForceUnits = "cm"))
	double OverlapTolerance = 30.0;

	/** Makes a junction with every road the new one crosses. Otherwise it passes over them. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = ZoneRoad)
	bool bConnectCrossings = true;

	/** A road that is drawn alongside another one, partly on it, can widen that road by a lane instead. Roads can get wider than any lane profile of the project. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = ZoneRoad)
	bool bAddLanes = true;

	/** Length of the piece in which a road gets wider: where an added lane begins or ends, and where a new road goes on with more lanes. Shorter if there is no room. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = ZoneRoad, meta = (ClampMin = 100, ForceUnits = "cm"))
	double LaneTaper = 1000.0;

	/** Tags of new junctions. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = ZoneRoad)
	FZoneGraphTagMask JunctionTags = FZoneGraphTagMask::None;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = ZoneRoad)
	EZoneShapePolygonRoutingType Routing = EZoneShapePolygonRoutingType::Bezier;
};

/**
 * The options for one end of a road, and the one that is selected. It follows the best one until the player selects another. That one then stays while the
 * end moves, and the list keeps its order.
 */
USTRUCT(BlueprintType)
struct FZoneRoadConnectionChoice
{
	GENERATED_BODY()

	/** Options are kept up to this many times the normal distance once the player selected one, so that it does not flicker at the limit. */
	static constexpr double KeepFactor = 1.2;

	ZONEGRAPHREGIONS_API void Reset();

	/** @param Found best first, up to KeepFactor * MaxDistance away. */
	ZONEGRAPHREGIONS_API void Update(TArray<FZoneRoadConnection> Found, const double MaxDistance);

	/** Selects the next option that is possible. */
	ZONEGRAPHREGIONS_API void SelectNext();
	ZONEGRAPHREGIONS_API void Select(const int32 Index);

	FZoneRoadConnection GetSelected() const { return Options.IsValidIndex(Selected) ? Options[Selected] : FZoneRoadConnection(); }

	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	TArray<FZoneRoadConnection> Options;

	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	int32 Selected = INDEX_NONE;

	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad)
	bool bSelectedByPlayer = false;
};
