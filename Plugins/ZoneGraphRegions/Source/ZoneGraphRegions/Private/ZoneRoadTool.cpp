#include "ZoneRoadTool.h"
#include "Engine/World.h"
#include "ZoneGraphRegionSubsystem.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(ZoneRoadTool)

UZoneGraphRegionSubsystem* UZoneRoadTool::GetRoads() const
{
	const UWorld* World = GetWorld();
	return World ? World->GetSubsystem<UZoneGraphRegionSubsystem>() : nullptr;
}

void UZoneRoadTool::SetMode(const EZoneRoadToolMode NewMode)
{
	Cancel();
	Mode = NewMode;
}

void UZoneRoadTool::Cancel()
{
	Places.Reset();
	Start.Reset();
	End.Reset();
	Plan = FZoneRoadPlan();
	Drawing = FZoneRoadDrawing();
	RemovedRoad = FZoneRoadId();
	bDragging = false;
	bRemovesWholeRoad = false;
}

void UZoneRoadTool::Refresh(const FVector& Cursor)
{
	LastCursor = Cursor;
	Plan = FZoneRoadPlan();
	if (const UZoneGraphRegionSubsystem* Roads = GetRoads())
	{
		if (Mode == EZoneRoadToolMode::Build)
		{
			RefreshDrawing(Roads->GetNetwork());
		}
		else
		{
			RefreshRemoval(Roads->GetNetwork());
		}
	}
}

void UZoneRoadTool::RefreshDrawing(const FZoneRoadNetwork& Network)
{
	TArray<FVector> Positions = Places;
	Positions.Add(LastCursor);
	const FZoneRoadPlanner Planner(Network, Positions, Options);
	if (!HasStart())
	{
		// No direction yet, so nothing can be ruled out
		Start.Update(Planner.FindConnections(LastCursor, EZoneRoadEnd::Start, Profile), Options.MaxDistance);
		return;
	}
	Drawing.Points = FZoneRoadNetwork::MakeSmoothPoints(Positions);
	Drawing.Profile = Profile;
	Drawing.Tags = Tags;
	Start.Update(Planner.FindConnections(Drawing, EZoneRoadEnd::Start), Options.MaxDistance);
	End.Update(Planner.FindConnections(Drawing, EZoneRoadEnd::End), Options.MaxDistance);
	Drawing.Start = Start.GetSelected();
	Drawing.End = End.GetSelected();
	Plan = Planner.MakePlan(Drawing);
	FZoneRoadPlanner::BuildPreview(Plan);
}

void UZoneRoadTool::RefreshRemoval(const FZoneRoadNetwork& Network)
{
	if (!bDragging)
	{
		int32 Segment;
		float Time;
		FVector Nearest;
		RemovedRoad = FZoneRoadId();
		if (!Network.FindNearestRoad(LastCursor, Options.MaxDistance, RemovedRoad, Segment, Time, Nearest))
		{
			return;
		}
	}
	const FZoneRoad* Road = Network.FindRoad(RemovedRoad);
	if (!Road)
	{
		Cancel(); // somebody else removed it
		return;
	}
	TArray<FVector> Positions;
	for (const FZoneRoadPoint& Point : Road->Points)
	{
		Positions.Add(Point.Position);
	}
	const FZoneRoadPlanner Planner(Network, Positions, Options);
	Along = Planner.GetDistanceAlong(RemovedRoad, LastCursor);
	bRemovesWholeRoad = !bDragging || FMath::Abs(Along - DragStart) < MinRemovalDrag;
	const double From = bRemovesWholeRoad ? 0.0 : DragStart;
	const double To = bRemovesWholeRoad ? Planner.GetRoadLength(RemovedRoad) : Along;
	if (!bDragging)
	{
		RemovedLane = Planner.FindLaneAt(RemovedRoad, LastCursor);
	}
	Plan = RemovalTarget == EZoneRoadRemovalTarget::Lane ? Planner.MakeLaneRemoval(RemovedRoad, RemovedLane, From, To) : Planner.MakeRemoval(RemovedRoad, From, To);
}

bool UZoneRoadTool::PlaceStartOrBuild()
{
	if (Mode != EZoneRoadToolMode::Build)
	{
		return false;
	}
	if (!HasStart())
	{
		Places.Add(LastCursor);
		return true;
	}
	UZoneGraphRegionSubsystem* Roads = GetRoads();
	if (!CanBuild() || !Roads || !Roads->ApplyPlan(Plan))
	{
		return false;
	}
	Cancel();
	return true;
}

bool UZoneRoadTool::AddBend()
{
	if (Mode != EZoneRoadToolMode::Build || !HasStart() || FVector::Dist(Places.Last(), LastCursor) < Options.MinPieceLength)
	{
		return false;
	}
	Places.Add(LastCursor);
	return true;
}

void UZoneRoadTool::SelectNext()
{
	if (Mode == EZoneRoadToolMode::Remove)
	{
		RemovalTarget = RemovalTarget == EZoneRoadRemovalTarget::Road ? EZoneRoadRemovalTarget::Lane : EZoneRoadRemovalTarget::Road;
		return;
	}
	(HasStart() ? End : Start).SelectNext();
}

void UZoneRoadTool::SelectNextStart()
{
	Start.SelectNext();
}

bool UZoneRoadTool::BeginRemoval()
{
	if (Mode != EZoneRoadToolMode::Remove || !RemovedRoad.IsValid())
	{
		return false;
	}
	bDragging = true;
	DragStart = Along;
	return true;
}

bool UZoneRoadTool::EndRemoval()
{
	UZoneGraphRegionSubsystem* Roads = GetRoads();
	const bool bRemoved = bDragging && Roads && Roads->ApplyPlan(Plan);
	Cancel();
	return bRemoved;
}
