#include "ZoneRoadLevelCapture.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "ZoneGraphSubsystem.h"
#include "ZoneRoadLevelData.h"
#include "ZoneShapeComponent.h"

namespace UE::ZoneGraphRegions
{
struct FCapturedShape
{
	FGuid Source;
	const UZoneShapeComponent* Shape = nullptr;
	FZoneRoadId Road;
};

static bool IsSpline(const UZoneShapeComponent& Shape)
{
	return Shape.GetShapeType() == FZoneShapeType::Spline;
}

static FZoneRoad CaptureSpline(const UZoneShapeComponent& Shape, const FTransform& ToLevel, const FZoneLaneProfileRef& Profile)
{
	FZoneRoad Road;
	Road.Type = EZoneRoadType::Road;
	Road.Profile = Profile;
	for (const FZoneShapePoint& Point : Shape.GetPoints())
	{
		FZoneRoadPoint& RoadPoint = Road.Points.AddDefaulted_GetRef();
		RoadPoint.Position = ToLevel.TransformPosition(Point.Position);
		RoadPoint.Up = ToLevel.TransformVectorNoScale(Point.Rotation.RotateVector(FVector::UpVector));
		if (Point.Type == FZoneShapePointType::Bezier || Point.Type == FZoneShapePointType::AutoBezier)
		{
			RoadPoint.InControl = ToLevel.TransformPosition(Point.GetInControlPoint()) - RoadPoint.Position;
			RoadPoint.OutControl = ToLevel.TransformPosition(Point.GetOutControlPoint()) - RoadPoint.Position;
		}
	}
	if (Shape.IsLaneProfileReversed())
	{
		// The same lanes as those of a road that goes the other way
		TArray<FZoneRoadPoint> Points;
		for (int32 Index = Road.Points.Num() - 1; Index >= 0; --Index)
		{
			const FZoneRoadPoint& Point = Road.Points[Index];
			Points.Emplace(Point.Position, Point.OutControl, Point.InControl, Point.Up);
		}
		Road.Points = MoveTemp(Points);
	}
	return Road;
}

/** Only the openings matter: the other points of the polygon do not change any lane. */
static FZoneRoad CapturePolygon(const UZoneShapeComponent& Shape, const FTransform& ToLevel, const FZoneLaneProfileRef& CommonProfile, const TArray<FCapturedShape>& Shapes)
{
	FZoneRoad Junction;
	Junction.Type = EZoneRoadType::Junction;
	Junction.Routing = Shape.GetPolygonRoutingType();

	const TConstArrayView<FZoneShapeConnector> Connectors = Shape.GetShapeConnectors();
	const TConstArrayView<FZoneShapeConnection> Connections = Shape.GetConnectedShapes();
	const TConstArrayView<FZoneShapePoint> Points = Shape.GetPoints();
	for (int32 PointIndex = 0; PointIndex < Points.Num(); ++PointIndex)
	{
		const FZoneShapePoint& Point = Points[PointIndex];
		if (Point.Type != FZoneShapePointType::LaneProfile)
		{
			continue;
		}
		const bool bInherit = Point.LaneProfile == FZoneShapePoint::InheritLaneProfile || !Shape.GetPerPointLaneProfiles().IsValidIndex(Point.LaneProfile);
		FZoneRoadJunctionEntry& Entry = Junction.Entries.AddDefaulted_GetRef();
		Entry.Id = Junction.NextEntryId++;
		Entry.bOpening = true;
		Entry.Position = ToLevel.TransformPosition(Point.Position);
		Entry.Forward = ToLevel.TransformVectorNoScale(Point.Rotation.RotateVector(FVector::ForwardVector));
		Entry.Up = ToLevel.TransformVectorNoScale(Point.Rotation.RotateVector(FVector::UpVector));
		Entry.Profile = bInherit ? CommonProfile : Shape.GetPerPointLaneProfiles()[Point.LaneProfile];
		Entry.bReverseProfile = Point.bReverseLaneProfile != (bInherit && Shape.IsLaneProfileReversed());
		Entry.Restrictions = Point.LaneConnectionRestrictions;
		Entry.InnerTurnRadius = Point.InnerTurnRadius;

		// The road the editor connected here. Polygons that touch need nothing, their openings snap.
		const int32 Connector = Connectors.IndexOfByPredicate([PointIndex](const FZoneShapeConnector& Other) { return Other.PointIndex == PointIndex; });
		const UZoneShapeComponent* Other = Connections.IsValidIndex(Connector) ? Connections[Connector].ShapeComponent.Get() : nullptr;
		const FCapturedShape* OtherShape = Other && IsSpline(*Other) ? Shapes.FindByPredicate([Other](const FCapturedShape& Candidate) { return Candidate.Shape == Other; }) : nullptr;
		if (OtherShape && OtherShape->Road.IsValid())
		{
			const bool bStart = (Connections[Connector].ConnectorIndex == 0) != Other->IsLaneProfileReversed();
			Entry.Road = FZoneRoadEndRef(OtherShape->Road, bStart ? EZoneRoadEnd::Start : EZoneRoadEnd::End);
		}
	}
	return Junction;
}

FCapturedLevel CaptureLevel(const ULevel& Level, const FTransform& RelativeTo)
{
	FCapturedLevel Result;
	UZoneGraphSubsystem* ZoneGraph = UWorld::GetSubsystem<UZoneGraphSubsystem>(Level.OwningWorld);
	if (!ZoneGraph)
	{
		return Result;
	}

	TArray<FCapturedShape> Shapes;
	for (const FZoneGraphBuilderRegisteredComponent& Registered : ZoneGraph->GetBuilder().GetRegisteredZoneShapeComponents())
	{
		UZoneShapeComponent* Shape = Registered.Component;
		const AActor* Owner = Shape ? Shape->GetOwner() : nullptr;
		if (Owner && Shape->GetComponentLevel() == &Level)
		{
			Shape->UpdateConnectedShapes(); // only done by the engine when it builds
			Shapes.Add({FGuid::NewDeterministicGuid(Owner->GetActorInstanceGuid().ToString() + Shape->GetName()), Shape});
		}
	}

	// Always in the same order, so that the level does not change when nothing was edited
	Shapes.Sort([](const FCapturedShape& A, const FCapturedShape& B) { return A.Source < B.Source; });

	for (const bool bSplines : {true, false}) // junctions refer to roads
	{
		for (FCapturedShape& Captured : Shapes)
		{
			const UZoneShapeComponent& Shape = *Captured.Shape;
			if (IsSpline(Shape) != bSplines || Shape.GetNumPoints() < 2)
			{
				continue;
			}
			if (!Shape.GetComponentTransform().GetScale3D().Equals(FVector::OneVector, UE_KINDA_SMALL_NUMBER))
			{
				UE_LOGF(LogZoneGraphRegions, Warning, "'%ls' is scaled. In the game its lanes keep the width of the lane profile.", *Shape.GetPathName());
			}
			const FTransform ToLevel = Shape.GetComponentTransform() * RelativeTo.Inverse();
			const FZoneLaneProfileRef& Profile = const_cast<UZoneShapeComponent&>(Shape).GetCommonLaneProfile(); // not const in the engine
			FZoneRoad Road = bSplines ? CaptureSpline(Shape, ToLevel, Profile) : CapturePolygon(Shape, ToLevel, Profile, Shapes);
			Road.Tags = Shape.GetTags();
			Road.Source = Captured.Source;
			Captured.Road = Result.Roads.AddRoad(MoveTemp(Road));
			if (!Captured.Road.IsValid())
			{
				UE_LOGF(LogZoneGraphRegions, Warning, "'%ls' is too short to be a road in the game.", *Shape.GetPathName());
				continue;
			}
			AActor* Owner = Shape.GetOwner();
			if (!Owner->IsEditorOnly())
			{
				Result.Actors.Add(Captured.Source, Owner);
			}
		}
	}
	Result.Roads.TakeChanges();
	return Result;
}

AZoneRoadLevelData* FindLevelData(const ULevel& Level)
{
	for (AActor* Actor : Level.Actors)
	{
		AZoneRoadLevelData* Data = Cast<AZoneRoadLevelData>(Actor);
		if (IsValid(Data))
		{
			return Data;
		}
	}
	return nullptr;
}

void UpdateLevelData(ULevel& Level)
{
	AZoneRoadLevelData* Data = FindLevelData(Level);
	const FCapturedLevel Captured = CaptureLevel(Level, Data ? Data->GetActorTransform() : FTransform::Identity);
	if (!Data)
	{
		if (Captured.Roads.GetRoads().IsEmpty() || !Level.OwningWorld)
		{
			return;
		}
		FActorSpawnParameters SpawnParameters;
		SpawnParameters.OverrideLevel = &Level;
		Data = Level.OwningWorld->SpawnActor<AZoneRoadLevelData>(SpawnParameters);
	}
	if (Data && !Data->IsSame(Captured.Roads, Captured.Actors))
	{
		Data->SetRoads(Captured.Roads, Captured.Actors);
	}
}
}
