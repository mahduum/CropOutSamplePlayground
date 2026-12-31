#pragma once

#include "ZoneRoadCurve.h"
#include "ZoneRoadPlanner.h"

// Shared by the files of FZoneRoadPlanner

namespace UE::ZoneGraphRegions
{
/** Roads that meet at a sharper angle would lie on top of each other. */
constexpr double MinMeetingAngle = 20.0;

/** A road as a line with a width. */
struct FBand
{
	const FZoneRoadPath* Path = nullptr;
	double HalfWidth = 0.0;
};

inline FVector2D To2D(const FVector& Vector) { return FVector2D(Vector.X, Vector.Y); }

inline FVector GetRight(const FVector& Direction) { return FVector::CrossProduct(FVector::UpVector, Direction).GetSafeNormal(); }

/** @return middle of the entries of a junction. */
inline FVector GetCenter(const FZoneRoad& Junction)
{
	FVector Center = FVector::ZeroVector;
	for (const FZoneRoadJunctionEntry& Entry : Junction.Entries)
	{
		Center += Entry.Position / Junction.Entries.Num();
	}
	return Center;
}
}

/** One road that comes out of a new junction. */
struct FZoneRoadArm
{
	/** Away from the junction. */
	FVector Direction;
	double Width = 0.0;

	/** Belongs to the road that is drawn. */
	bool bNew = false;
};

/** A place where the new road is connected with a junction. */
struct FZoneRoadPlanner::FNode
{
	/** Valid if the junction is there already. */
	FZoneRoadId Junction;
	FVector Position = FVector::ZeroVector;
	TArray<FZoneRoadArm> Arms;

	/** How far the roads end before the place where they would meet. */
	double Setback = 0.0;
	bool bCrossing = false;

	/** Ends that come into the junction, once the roads are cut. */
	TArray<FZoneRoadEndRef> Ends;
};

/** A lane that is added to a road or taken away from it. */
struct FZoneRoadPlanner::FLaneChange
{
	FZoneRoadStretch Stretch;

	/** Index of the lane that is removed, or of the one that is copied. */
	int32 Lane = INDEX_NONE;
	double Width = 0.0;
	bool bRemove = false;
	int32 Part = INDEX_NONE;

	/** Which piece of the road changes, once the road is cut. */
	int32 Piece = 0;
};

/** A road that gets cut or shortened. The first one is the new road. */
struct FZoneRoadPlanner::FPart
{
	FZoneRoadId Road;
	const FZoneRoadPath* Path = nullptr;
	double Width = 0.0;
	TArray<TPair<double, int32>> Cuts;
	int32 StartNode = INDEX_NONE;
	int32 EndNode = INDEX_NONE;

	/** Result in order. The first piece keeps the id of the road. */
	TArray<FZoneRoadId> Pieces;
};
