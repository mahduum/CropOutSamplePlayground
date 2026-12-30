#include "ZoneGraphRegionStorage.h"
#include "Algo/Sort.h"
#include "ZoneGraphBuilder.h"
#include "ZoneGraphQuery.h"

namespace UE::ZoneGraphRegions
{
/** FZoneGraphBuilder::ConnectLanes is exported but protected. */
struct FLaneConnector : public FZoneGraphBuilder
{
	static void Connect(FZoneGraphStorage& Storage, TArray<FZoneShapeLaneInternalLink>& InternalLinks)
	{
		ConnectLanes(InternalLinks, Storage);
	}
};

/** The same as FZoneGraphBVTree::Build, which is not exported. */
struct FZoneTreeBuilder : public FZoneGraphBVTree
{
	void BuildFromZones(TConstArrayView<FZoneData> Zones)
	{
		Nodes.Reset();
		Origin = FVector::ZeroVector;
		QuantizationScale = 0.0f;
		if (Zones.IsEmpty())
		{
			return;
		}

		FBox TotalBounds(ForceInit);
		for (const FZoneData& Zone : Zones)
		{
			TotalBounds += Zone.Bounds;
		}
		QuantizationScale = MaxQuantizedCoord / FMath::Max(1.0f, static_cast<float>(TotalBounds.GetSize().GetMax()));
		Origin = TotalBounds.Min;

		TArray<FZoneGraphBVNode> Items;
		Items.Reserve(Zones.Num());
		for (int32 Index = 0; Index < Zones.Num(); ++Index)
		{
			Items.Add_GetRef(CalcNodeBounds(Zones[Index].Bounds)).Index = Index;
		}
		Nodes.Reserve(Items.Num() * 2 - 1);
		Subdivide(Items);
	}

private:
	void Subdivide(TArrayView<FZoneGraphBVNode> Items)
	{
		const int32 NodeIndex = Nodes.Add(Items[0]);
		if (Items.Num() == 1)
		{
			return;
		}

		FZoneGraphBVNode Bounds = Items[0];
		for (const FZoneGraphBVNode& Item : Items)
		{
			Bounds.MinX = FMath::Min(Bounds.MinX, Item.MinX);
			Bounds.MinY = FMath::Min(Bounds.MinY, Item.MinY);
			Bounds.MinZ = FMath::Min(Bounds.MinZ, Item.MinZ);
			Bounds.MaxX = FMath::Max(Bounds.MaxX, Item.MaxX);
			Bounds.MaxY = FMath::Max(Bounds.MaxY, Item.MaxY);
			Bounds.MaxZ = FMath::Max(Bounds.MaxZ, Item.MaxZ);
		}

		const int32 SizeX = Bounds.MaxX - Bounds.MinX;
		const int32 SizeY = Bounds.MaxY - Bounds.MinY;
		const int32 SizeZ = Bounds.MaxZ - Bounds.MinZ;
		uint16 FZoneGraphBVNode::* const Axis = (SizeX > SizeY && SizeX > SizeZ) ? &FZoneGraphBVNode::MinX : (SizeY > SizeZ ? &FZoneGraphBVNode::MinY : &FZoneGraphBVNode::MinZ);
		Algo::Sort(Items, [Axis](const FZoneGraphBVNode& A, const FZoneGraphBVNode& B) { return A.*Axis < B.*Axis; });

		const int32 Half = Items.Num() / 2;
		Subdivide(Items.Left(Half));
		Subdivide(Items.RightChop(Half));

		// Negative: how many nodes to skip to the next sibling
		Bounds.Index = -(Nodes.Num() - NodeIndex);
		Nodes[NodeIndex] = Bounds;
	}
};

void AppendStorage(const FZoneGraphStorage& Source, TConstArrayView<FZoneShapeLaneInternalLink> SourceLinks, FZoneGraphStorage& Target, TArray<FZoneShapeLaneInternalLink>& TargetLinks)
{
	const int32 FirstZone = Target.Zones.Num();
	const int32 FirstLane = Target.Lanes.Num();
	const int32 FirstPoint = Target.LanePoints.Num();
	const int32 FirstBoundaryPoint = Target.BoundaryPoints.Num();

	for (FZoneData Zone : Source.Zones)
	{
		Zone.BoundaryPointsBegin += FirstBoundaryPoint;
		Zone.BoundaryPointsEnd += FirstBoundaryPoint;
		Zone.LanesBegin += FirstLane;
		Zone.LanesEnd += FirstLane;
		Target.Zones.Add(Zone);
	}
	for (FZoneLaneData Lane : Source.Lanes)
	{
		Lane.PointsBegin += FirstPoint;
		Lane.PointsEnd += FirstPoint;
		Lane.ZoneIndex += FirstZone;
		Target.Lanes.Add(Lane);
	}
	for (FZoneShapeLaneInternalLink Link : SourceLinks)
	{
		Link.LaneIndex += FirstLane;
		Link.LinkData.DestLaneIndex += FirstLane;
		TargetLinks.Add(Link);
	}
	Target.BoundaryPoints.Append(Source.BoundaryPoints);
	Target.LanePoints.Append(Source.LanePoints);
	Target.LaneUpVectors.Append(Source.LaneUpVectors);
	Target.LaneTangentVectors.Append(Source.LaneTangentVectors);
	Target.LanePointProgressions.Append(Source.LanePointProgressions);
}

float AppendLanePart(const FZoneGraphStorage& Source, const int32 SourceLane, const bool bFromStart, const double Length, FZoneGraphStorage& Target)
{
	const FZoneLaneData& Lane = Source.Lanes[SourceLane];
	const float LaneLength = Source.LanePointProgressions[Lane.GetLastPoint()];
	const float Begin = bFromStart ? 0.0f : FMath::Max(0.0f, LaneLength - static_cast<float>(Length));
	const float End = bFromStart ? FMath::Min(LaneLength, static_cast<float>(Length)) : LaneLength;

	FZoneLaneData& Part = Target.Lanes.Add_GetRef(Lane);
	Part.ZoneIndex = Target.Zones.Num();
	Part.PointsBegin = Target.LanePoints.Num();

	const auto AddPoint = [&Target](const FVector& Position, const FVector& Up, const FVector& Tangent, const float Progression)
	{
		Target.LanePoints.Add(Position);
		Target.LaneUpVectors.Add(Up);
		Target.LaneTangentVectors.Add(Tangent);
		Target.LanePointProgressions.Add(Progression);
	};
	const auto AddPointAt = [&](const float Distance)
	{
		FZoneGraphLaneLocation Location;
		UE::ZoneGraph::Query::CalculateLocationAlongLane(Source, static_cast<uint32>(SourceLane), Distance, Location);
		AddPoint(Location.Position, Location.Up, Location.Tangent, Distance - Begin);
	};
	const auto CopyPoint = [&](const int32 Point)
	{
		AddPoint(Source.LanePoints[Point], Source.LaneUpVectors[Point], Source.LaneTangentVectors[Point], Source.LanePointProgressions[Point] - Begin);
	};

	// The ends of the lane are copied exactly, because lanes are linked by the places of their ends
	if (Begin > 0.0f)
	{
		AddPointAt(Begin);
	}
	else
	{
		CopyPoint(Lane.PointsBegin);
	}
	constexpr float MinDistance = 0.1f;
	for (int32 Point = Lane.PointsBegin + 1; Point < Lane.GetLastPoint(); ++Point)
	{
		const float Distance = Source.LanePointProgressions[Point];
		if (Distance > Begin + MinDistance && Distance < End - MinDistance)
		{
			CopyPoint(Point);
		}
	}
	if (End < LaneLength)
	{
		AddPointAt(End);
	}
	else
	{
		CopyPoint(Lane.GetLastPoint());
	}
	Part.PointsEnd = Target.LanePoints.Num();

	FZoneData& Zone = Target.Zones.AddDefaulted_GetRef();
	Zone.Tags = Source.GetZoneDataFromLaneIndex(SourceLane).Tags;
	Zone.LanesBegin = Target.Lanes.Num() - 1;
	Zone.LanesEnd = Target.Lanes.Num();
	Zone.BoundaryPointsBegin = Target.BoundaryPoints.Num();
	const auto AddBoundaryPoint = [&](const int32 Point, const double Side)
	{
		const FVector Right = FVector::CrossProduct(Target.LaneUpVectors[Point], Target.LaneTangentVectors[Point]).GetSafeNormal();
		Zone.Bounds += Target.BoundaryPoints.Add_GetRef(Target.LanePoints[Point] + Right * Side * Lane.Width * 0.5);
	};
	for (int32 Point = Part.PointsBegin; Point < Part.PointsEnd; ++Point)
	{
		AddBoundaryPoint(Point, -1.0);
	}
	for (int32 Point = Part.PointsEnd - 1; Point >= Part.PointsBegin; --Point)
	{
		AddBoundaryPoint(Point, 1.0);
	}
	Zone.BoundaryPointsEnd = Target.BoundaryPoints.Num();
	return Begin;
}

void ConnectLanes(FZoneGraphStorage& Storage, TArray<FZoneShapeLaneInternalLink>& InternalLinks)
{
	check(Storage.LaneLinks.IsEmpty());
	FLaneConnector::Connect(Storage, InternalLinks);
}

void BuildBounds(FZoneGraphStorage& Storage)
{
	Storage.Bounds.Init();
	for (const FZoneData& Zone : Storage.Zones)
	{
		Storage.Bounds += Zone.Bounds;
	}
	FZoneTreeBuilder Tree;
	Tree.BuildFromZones(Storage.Zones);
	Storage.ZoneBVTree = MoveTemp(static_cast<FZoneGraphBVTree&>(Tree));
}
}
