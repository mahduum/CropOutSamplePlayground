#pragma once

#include "Curves/BezierUtilities.h"
#include "ZoneRoadTypes.h"

struct FZoneRoadNetwork;

/** The curve of a road as a line, with the distance of each point from the start. */
struct FZoneRoadPath
{
	FZoneRoadPath() = default;
	explicit FZoneRoadPath(TConstArrayView<FZoneRoadPoint> Points);

	double GetLength() const { return Distances.IsEmpty() ? 0.0 : Distances.Last(); }
	FVector GetPosition(const double Along) const;
	FVector GetDirection(const double Along) const;

	/** The curve between two road points, and the time on it. */
	void FindCurve(const double Along, int32& OutSegment, float& OutTime) const;

	/** @return distance from the start of the nearest place. */
	double FindNearest(const FVector& Position) const;

	TArray<FVector> Positions;
	TArray<double> Distances;
	FBox Bounds = FBox(ForceInit);

private:
	/**
	 * Finds the straight piece of the path that lies at a distance from the start.
	 *
	 * In geometry a chord is the straight line between two points of a curve. The road is a curve, but it is stored as the points
	 * in Positions, so what lies between two neighbouring points is a chord. Everything that asks for a place on the road
	 * (GetPosition, GetDirection, FindCurve) first needs the chord it is on.
	 *
	 * @param Along  distance from the start, measured along the chords. Before the start or behind the end: the first or last chord.
	 * @param OutTime  where on the chord: 0 at its first point, 1 at its second
	 * @return index of the first point of the chord, the second one is the next
	 */
	int32 FindChord(const double Along, double& OutTime) const;
};

/** Work on the curves of roads that does not need a network. */
namespace UE::ZoneGraphRegions
{
/** Shorter pieces of road have no usable direction. */
constexpr double MinRoadLength = 10.0;

/** Lane ends closer than this are linked, the same value as in FZoneGraphBuilder::ConnectLanes. */
constexpr double LaneLinkDistance = 2.0;

/** Ends closer than this can be merged. */
constexpr double MergeDistance = 25.0;

/** The four control points of the curve between two road points. */
struct FCurve
{
	FCurve(const FZoneRoadPoint& Start, const FZoneRoadPoint& End)
		: P0(Start.Position), P1(Start.Position + Start.OutControl), P2(End.Position + End.InControl), P3(End.Position)
	{
	}

	FVector Eval(const float Time) const { return UE::CubicBezier::Eval(P0, P1, P2, P3, Time); }

	FVector P0, P1, P2, P3;
};

double GetCurveLength(TConstArrayView<FZoneRoadPoint> Points);
bool IsValidCurve(TConstArrayView<FZoneRoadPoint> Points);

/** Cuts the curve in two. Both parts get the point at the cut. */
void Cut(TConstArrayView<FZoneRoadPoint> Points, const int32 Segment, const float Time, TArray<FZoneRoadPoint>& OutBefore, TArray<FZoneRoadPoint>& OutAfter);

/** Removes a length from one end. @return false if less than a usable road would be left. */
bool Trim(TArray<FZoneRoadPoint>& Points, const double Distance, const EZoneRoadEnd End);

void ReversePoints(TArray<FZoneRoadPoint>& Points);

/** @return the curve beside this one, to the right if the distance is positive. It gets more points where a curve would otherwise not stay parallel. */
TArray<FZoneRoadPoint> MoveSideways(TArray<FZoneRoadPoint> Points, const double Distance);

// Defined in ZoneRoadConnection.cpp
double GetWidth(const FZoneRoadNetwork& Network, const FZoneLaneProfileRef& Ref);

/** @return angle between two directions in degrees. */
double GetAngle(const FVector& A, const FVector& B);

/** @return direction in which the road leaves through its end. */
FVector GetOutward(const FZoneRoad& Road, const EZoneRoadEnd End);

/**
 * @param First index in the profile of the road.
 * @return the middle of some neighbouring lanes at the end of a road.
 */
FVector GetLanePlace(const FZoneRoad& Road, const EZoneRoadEnd End, const FZoneLaneProfile& Profile, const int32 First, const int32 Num = 1);

/** @return true if a road with these lanes can come through an opening with this end. */
bool FitsOpening(const FZoneRoadNetwork& Network, const FZoneLaneProfileRef& Ref, const EZoneRoadEnd End, const FZoneRoadJunctionEntry& Entry);

FZoneRoadPoint JoinPoints(const FZoneRoadPoint& Last, const FZoneRoadPoint& First);
bool Meet(const FZoneRoadPoint& A, const FZoneRoadPoint& B);
}
