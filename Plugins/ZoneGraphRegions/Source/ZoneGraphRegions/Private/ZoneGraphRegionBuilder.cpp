#include "ZoneGraphRegionBuilder.h"
#include "Async/ParallelFor.h"
#include "Curves/BezierUtilities.h"
#include "Misc/Crc.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "ZoneGraphRegionStorage.h"
#include "ZoneGraphRegionsSettings.h"
#include "ZoneGraphSettings.h"
#include "ZoneRoadNetwork.h"

namespace UE::ZoneGraphRegions
{
/** Lanes closer than this are linked, the same value as in FZoneGraphBuilder::ConnectLanes. */
constexpr double ConnectionTolerance = 2.0;

constexpr double LaneEndCellSize = 100.0;

/** Points of a road closer than this are one point. */
constexpr double MinPointDistance = 0.1;

static FIntVector GetCell(const FVector& Position, const double CellSize)
{
	return FIntVector(FMath::FloorToInt32(Position.X / CellSize), FMath::FloorToInt32(Position.Y / CellSize), FMath::FloorToInt32(Position.Z / CellSize));
}

template <typename FunctionType>
static void ForEachCell(const FVector& Position, const double Distance, const double CellSize, FunctionType&& Function)
{
	const FIntVector Min = GetCell(Position - FVector(Distance), CellSize);
	const FIntVector Max = GetCell(Position + FVector(Distance), CellSize);
	for (int32 X = Min.X; X <= Max.X; ++X)
	{
		for (int32 Y = Min.Y; Y <= Max.Y; ++Y)
		{
			for (int32 Z = Min.Z; Z <= Max.Z; ++Z)
			{
				Function(FIntVector(X, Y, Z));
			}
		}
	}
}

/** The curve of a road as straight pieces. */
static TArray<FZoneShapePoint> Flatten(const FZoneRoad& Road, const float Tolerance)
{
	TArray<FVector> Positions = {Road.Points[0].Position};
	TArray<FVector> Ups = {Road.Points[0].Up};
	TArray<FVector> CurvePoints;
	for (int32 Index = 0; Index + 1 < Road.Points.Num(); ++Index)
	{
		const FZoneRoadPoint& Start = Road.Points[Index];
		const FZoneRoadPoint& End = Road.Points[Index + 1];
		CurvePoints.Reset();
		UE::CubicBezier::Tessellate(CurvePoints, Start.Position, Start.Position + Start.OutControl, End.Position + End.InControl, End.Position, Tolerance);

		double Length = 0.0;
		FVector Last = Start.Position;
		for (const FVector& Point : CurvePoints)
		{
			Length += FVector::Dist(Last, Point);
			Last = Point;
		}
		double Distance = 0.0;
		Last = Start.Position;
		for (const FVector& Point : CurvePoints)
		{
			Distance += FVector::Dist(Last, Point);
			Last = Point;
			if (FVector::DistSquared(Positions.Last(), Point) > FMath::Square(MinPointDistance))
			{
				Positions.Add(Point);
				Ups.Add(FMath::Lerp(Start.Up, End.Up, Distance / Length));
			}
		}
	}

	// The end must stay exactly where it is
	if (Positions.Num() > 1)
	{
		Positions.Last() = Road.Points.Last().Position;
		Ups.Last() = Road.Points.Last().Up;
	}

	TArray<FZoneShapePoint> Result;
	for (int32 Index = 0; Index < Positions.Num(); ++Index)
	{
		FVector Forward;
		if (Index == 0)
		{
			Forward = Road.GetForward(EZoneRoadEnd::Start);
		}
		else if (Index == Positions.Num() - 1)
		{
			Forward = Road.GetForward(EZoneRoadEnd::End);
		}
		else
		{
			Forward = Positions[Index + 1] - Positions[Index];
		}
		Result.Emplace_GetRef(Positions[Index]).SetRotationFromForwardAndUp(Forward, Ups[Index]);
	}
	return Result;
}

/** @return index in the profile of the lane that crosses the entry nearest to the position. */
static int32 FindProfileLane(const FZoneShapePoint& Entry, const FZoneLaneProfile& Profile, const EZoneLaneDirection Direction, const FVector& Position)
{
	const FVector Left = Entry.GetLaneProfileLeft();
	const FVector Right = Entry.GetLaneProfileRight();
	const double TotalWidth = Profile.GetLanesTotalWidth();
	int32 Best = 0;
	double BestSquared = UE_DOUBLE_BIG_NUMBER;
	double Width = 0.0;
	for (int32 Index = 0; Index < Profile.Lanes.Num(); ++Index)
	{
		const FZoneLaneDesc& Lane = Profile.Lanes[Index];
		if (Lane.Direction == Direction)
		{
			const double Squared = FVector::DistSquared(FMath::Lerp(Right, Left, (Width + Lane.Width * 0.5) / TotalWidth), Position);
			if (Squared < BestSquared)
			{
				BestSquared = Squared;
				Best = Index;
			}
		}
		Width += Lane.Width;
	}
	return Best;
}

static bool HasLanes(const FZoneLaneProfile* Profile)
{
	return Profile && Profile->GetLanesTotalWidth() > 0.0f
		&& Profile->Lanes.ContainsByPredicate([](const FZoneLaneDesc& Lane) { return Lane.Direction != EZoneLaneDirection::None; });
}

static bool IsFinite(const FZoneGraphStorage& Storage)
{
	const auto IsBad = [](const FVector& Vector) { return Vector.ContainsNaN(); };
	return !Storage.LanePoints.ContainsByPredicate(IsBad) && !Storage.LaneUpVectors.ContainsByPredicate(IsBad) && !Storage.LaneTangentVectors.ContainsByPredicate(IsBad)
		&& !Storage.BoundaryPoints.ContainsByPredicate(IsBad);
}
}

/** Lanes of one road, not linked to others. */
struct FZoneGraphRegionBuilder::FGeometry
{
	FZoneGraphStorage Storage;
	TArray<FZoneShapeLaneInternalLink> Links;
	TArray<FZoneLaneKey> Keys;
	TArray<uint32> Hashes;

	const FVector& GetLaneEnd(const int32 Lane, const bool bStart) const
	{
		return Storage.LanePoints[bStart ? Storage.Lanes[Lane].PointsBegin : Storage.Lanes[Lane].GetLastPoint()];
	}
};

FZoneGraphRegionBuildInput FZoneGraphRegionBuildInput::Take(FZoneRoadNetwork& Network)
{
	check(IsInGameThread());
	FZoneGraphRegionBuildInput Input;
	for (const FZoneRoadId Id : Network.TakeChanges())
	{
		FChangedRoad& Change = Input.Changes.AddDefaulted_GetRef();
		Change.Id = Id;
		if (const FZoneRoad* Road = Network.FindRoad(Id))
		{
			Change.Road = *Road;
			if (const TMap<FZoneLaneKey, FZoneLaneTagChange>* LaneTags = Network.FindLaneTags(Id))
			{
				Change.LaneTags = *LaneTags;
			}
		}
	}

	const UZoneGraphSettings& GraphSettings = *GetDefault<UZoneGraphSettings>();
	for (const FZoneLaneProfile& Profile : GraphSettings.GetLaneProfiles())
	{
		Input.Profiles.Add(Profile.ID, Profile);
	}
	for (const TPair<FGuid, FZoneRoadProfile>& Made : Network.GetMadeProfiles())
	{
		Input.Profiles.Add(Made.Key, Made.Value.Profile);
		Input.LaneIds.Add(Made.Key, Made.Value.LaneIds);
	}
	const FZoneGraphBuildSettings& BuildSettings = GraphSettings.GetBuildSettings();
	Input.LaneConnectionMask = BuildSettings.LaneConnectionMask;
	Input.SnapDistance = BuildSettings.ConnectionSnapDistance;
	Input.SnapAngle = BuildSettings.ConnectionSnapAngle;

	const UZoneGraphRegionsSettings& Settings = *GetDefault<UZoneGraphRegionsSettings>();
	Input.PortalTag = Settings.PortalTag;
	Input.RegionSize = Settings.RegionSize;
	Input.PortalLength = Settings.PortalLength;
	Input.bLanesToUnusedOpenings = Settings.bLanesToUnusedOpenings;
	return Input;
}

FZoneGraphRegionBuilder::FZoneGraphRegionBuilder() = default;
FZoneGraphRegionBuilder::~FZoneGraphRegionBuilder() = default;

TArray<FZoneGraphRegionBuilder::FConnector> FZoneGraphRegionBuilder::GetConnectors(const FZoneRoadId Id, const FZoneRoad& Road)
{
	TArray<FConnector> Connectors;
	if (Road.Type == EZoneRoadType::Road)
	{
		for (const EZoneRoadEnd End : {EZoneRoadEnd::Start, EZoneRoadEnd::End})
		{
			const bool bStart = End == EZoneRoadEnd::Start;
			FConnector& Connector = Connectors.AddDefaulted_GetRef();
			Connector.Id = {Id, static_cast<int32>(End)};
			Connector.Position = Road.GetEndPoint(End).Position;
			Connector.Outward = bStart ? -Road.GetForward(End) : Road.GetForward(End);
			Connector.Up = Road.GetEndPoint(End).Up;
			Connector.Profile = Road.Profile.ID;
			Connector.bMirrored = bStart;
		}
	}
	for (const FZoneRoadJunctionEntry& Entry : Road.Entries)
	{
		FConnector& Connector = Connectors.AddDefaulted_GetRef();
		Connector.Id = {Id, Entry.Id};
		Connector.Position = Entry.Position;
		Connector.Outward = -Entry.Forward;
		Connector.Up = Entry.Up;
		Connector.Profile = Entry.Profile.ID;
		Connector.bMirrored = !Entry.bReverseProfile;
		Connector.bJunction = true;
	}
	return Connectors;
}

bool FZoneGraphRegionBuilder::FindConnector(const FConnectorId& Id, FConnector& OutConnector) const
{
	const FBuiltRoad* Road = Roads.Find(Id.Road);
	if (Road)
	{
		for (const FConnector& Connector : GetConnectors(Id.Road, Road->Drawn))
		{
			if (Connector.Id == Id)
			{
				OutConnector = Connector;
				return true;
			}
		}
	}
	return false;
}

void FZoneGraphRegionBuilder::AddConnectors(const FZoneRoadId Id, const FZoneRoad& Road, TArray<FVector>& OutPlaces)
{
	for (const FConnector& Connector : GetConnectors(Id, Road))
	{
		ConnectorGrid.Add(UE::ZoneGraphRegions::GetCell(Connector.Position, ConnectorCellSize), Connector.Id);
		OutPlaces.Add(Connector.Position);
	}
}

void FZoneGraphRegionBuilder::RemoveConnectors(const FZoneRoadId Id, const FZoneRoad& Road, TArray<FVector>& OutPlaces)
{
	for (const FConnector& Connector : GetConnectors(Id, Road))
	{
		ConnectorGrid.RemoveSingle(UE::ZoneGraphRegions::GetCell(Connector.Position, ConnectorCellSize), Connector.Id);
		OutPlaces.Add(Connector.Position);
	}
}

void FZoneGraphRegionBuilder::FindRoadsNear(const FVector& Position, const double Distance, TSet<FZoneRoadId>& OutRoads) const
{
	UE::ZoneGraphRegions::ForEachCell(Position, Distance, ConnectorCellSize, [this, &OutRoads](const FIntVector& Cell)
	{
		for (auto It = ConnectorGrid.CreateConstKeyIterator(Cell); It; ++It)
		{
			OutRoads.Add(It.Value().Road);
		}
	});
}

bool FZoneGraphRegionBuilder::FindBestMatch(const FZoneGraphRegionBuildInput& Input, const FConnector& Connector, FConnector& OutMatch) const
{
	const FZoneLaneProfile* Profile = Input.Profiles.Find(Connector.Profile);
	if (!Profile)
	{
		return false;
	}
	const bool bSymmetrical = UE::ZoneGraphRegions::IsMirrorSymmetrical(*Profile);
	const auto IsMade = [&Input](const FGuid& Id) { return Input.LaneIds.Contains(Id); };

	bool bFound = false;
	int64 BestDistance = 0;
	double BestAngle = 0.0;
	UE::ZoneGraphRegions::ForEachCell(Connector.Position, Input.SnapDistance, ConnectorCellSize, [&](const FIntVector& Cell)
	{
		for (auto It = ConnectorGrid.CreateConstKeyIterator(Cell); It; ++It)
		{
			FConnector Other;
			if (It.Value().Road == Connector.Id.Road || !FindConnector(It.Value(), Other)
				|| !UE::ZoneGraphRegions::HaveSameLanes(Connector.Profile, Profile, Other.Profile, Input.Profiles.Find(Other.Profile), IsMade)
				|| (Other.bMirrored == Connector.bMirrored && !bSymmetrical))
			{
				continue;
			}
			const double Distance = FVector::Dist(Connector.Position, Other.Position);
			const double Angle = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(-FVector::DotProduct(Connector.Outward, Other.Outward), -1.0, 1.0)));
			if (Distance > Input.SnapDistance || Angle > Input.SnapAngle)
			{
				continue;
			}

			// Nearest to a centimetre, then straightest, then a fixed order
			const int64 RoundedDistance = FMath::RoundToInt64(Distance);
			const bool bBetter = !bFound || RoundedDistance < BestDistance
				|| (RoundedDistance == BestDistance && (Angle < BestAngle || (Angle == BestAngle && Other.Id < OutMatch.Id)));
			if (bBetter)
			{
				bFound = true;
				BestDistance = RoundedDistance;
				BestAngle = Angle;
				OutMatch = Other;
			}
		}
	});
	return bFound;
}

FZoneRoad FZoneGraphRegionBuilder::Snap(const FZoneGraphRegionBuildInput& Input, const FZoneRoadId Id, const FZoneRoad& Road) const
{
	FZoneRoad Result = Road;
	for (const FConnector& Connector : GetConnectors(Id, Road))
	{
		// Only two ends that are the best for each other snap, so the order in which roads are built does not matter
		FConnector Match, MatchOfMatch;
		if (!FindBestMatch(Input, Connector, Match) || !FindBestMatch(Input, Match, MatchOfMatch) || !(MatchOfMatch.Id == Connector.Id))
		{
			if (!Input.bLanesToUnusedOpenings)
			{
				Result.Entries.RemoveAll([&Connector](const FZoneRoadJunctionEntry& Entry) { return Entry.IsOpen() && Entry.Id == Connector.Id.Entry; });
			}
			continue;
		}

		FVector Position, Outward, Up;
		if (Connector.bJunction == Match.bJunction)
		{
			// Both move to the middle. Computed in the same order for both, so they get exactly the same numbers.
			const bool bFirst = Connector.Id < Match.Id;
			const FConnector& First = bFirst ? Connector : Match;
			const FConnector& Second = bFirst ? Match : Connector;
			Position = (First.Position + Second.Position) * 0.5;
			Outward = (First.Outward - Second.Outward).GetSafeNormal() * (bFirst ? 1.0 : -1.0);
			Up = (First.Up + Second.Up).GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
		}
		else if (Connector.bJunction)
		{
			Position = Match.Position;
			Outward = -Match.Outward;
			Up = Match.Up;
		}
		else
		{
			continue; // the junction comes to the road
		}

		if (Connector.bJunction)
		{
			FZoneRoadJunctionEntry* Entry = Result.Entries.FindByPredicate([&Connector](const FZoneRoadJunctionEntry& Other) { return Other.Id == Connector.Id.Entry; });
			check(Entry);
			Entry->Position = Position;
			Entry->Forward = -Outward;
			Entry->Up = Up;
		}
		else
		{
			// A sharp end gets a short control, because its direction would otherwise be that of the next point
			constexpr double MinControlLength = 1.0;
			const bool bStart = Connector.Id.Entry == static_cast<int32>(EZoneRoadEnd::Start);
			FZoneRoadPoint& Point = bStart ? Result.Points[0] : Result.Points.Last();
			FVector& Control = bStart ? Point.OutControl : Point.InControl;
			Control = -Outward * FMath::Max(MinControlLength, Control.Size());
			Point.Position = Position;
			Point.Up = Up;
		}
	}
	return Result;
}

TSharedPtr<const FZoneGraphRegionBuilder::FGeometry> FZoneGraphRegionBuilder::Tessellate(const FZoneGraphRegionBuildInput& Input, const FZoneRoadId Id, const FZoneRoad& Road)
{
	using namespace UE::ZoneGraphRegions;

	const TSharedPtr<FGeometry> Geometry = MakeShared<FGeometry>();
	FZoneGraphStorage& Storage = Geometry->Storage;
	const auto GetLaneId = [&Input](const FGuid& Profile, const int32 Index)
	{
		const TArray<int32>* LaneIds = Input.LaneIds.Find(Profile);
		return LaneIds ? (*LaneIds)[Index] : Index;
	};

	if (Road.Type == EZoneRoadType::Road)
	{
		const FZoneLaneProfile* Profile = Input.Profiles.Find(Road.Profile.ID);
		if (!HasLanes(Profile))
		{
			UE_LOGF(LogZoneGraphRegions, Warning, "Road %lld has no lanes: its lane profile '%ls' is missing or empty.", Id.Value, *Road.Profile.Name.ToString());
			return nullptr;
		}

		// The engine reads the same settings while it tessellates
		const FZoneGraphBuildSettings& BuildSettings = GetDefault<UZoneGraphSettings>()->GetBuildSettings();
		float Tolerance = UE_MAX_FLT;
		for (const FZoneLaneDesc& Lane : Profile->Lanes)
		{
			Tolerance = FMath::Min(Tolerance, BuildSettings.GetLaneTessellationTolerance(Lane.Tags | Road.Tags));
		}
		const TArray<FZoneShapePoint> Points = Flatten(Road, Tolerance);
		if (Points.Num() < 2)
		{
			return nullptr;
		}
		UE::ZoneShape::Utilities::TessellateSplineShape(Points, *Profile, Road.Tags, FMatrix::Identity, Storage, Geometry->Links);

		for (int32 Index = 0; Index < Profile->Lanes.Num(); ++Index)
		{
			const EZoneLaneDirection Direction = Profile->Lanes[Index].Direction;
			if (Direction == EZoneLaneDirection::None)
			{
				continue;
			}
			const bool bForward = Direction == EZoneLaneDirection::Forward;
			FZoneLaneData& Lane = Storage.Lanes[Geometry->Keys.Num()];
			Lane.StartEntryId = static_cast<uint16>(bForward ? EZoneRoadEnd::Start : EZoneRoadEnd::End);
			Lane.EndEntryId = static_cast<uint16>(bForward ? EZoneRoadEnd::End : EZoneRoadEnd::Start);
			FZoneLaneKey& Key = Geometry->Keys.AddDefaulted_GetRef();
			Key.Road = Id;
			Key.StartEntry = Lane.StartEntryId;
			Key.EndEntry = Lane.EndEntryId;
			Key.Lane = GetLaneId(Road.Profile.ID, Index);
		}
	}
	else
	{
		TArray<FZoneRoadJunctionEntry> Entries = Road.Entries.FilterByPredicate([&Input](const FZoneRoadJunctionEntry& Entry) { return HasLanes(Input.Profiles.Find(Entry.Profile.ID)); });
		if (Entries.Num() < 2)
		{
			return nullptr;
		}

		// The engine expects the entries in the order in which they lie around the junction
		FVector Center = FVector::ZeroVector;
		for (const FZoneRoadJunctionEntry& Entry : Entries)
		{
			Center += Entry.Position / Entries.Num();
		}
		Entries.Sort([&Center](const FZoneRoadJunctionEntry& A, const FZoneRoadJunctionEntry& B)
		{
			const double AngleA = FMath::Atan2(A.Position.Y - Center.Y, A.Position.X - Center.X);
			const double AngleB = FMath::Atan2(B.Position.Y - Center.Y, B.Position.X - Center.X);
			return AngleA == AngleB ? A.Id < B.Id : AngleA < AngleB;
		});

		TArray<FZoneShapePoint> Points;
		TArray<FZoneLaneProfile> Profiles;
		for (const FZoneRoadJunctionEntry& Entry : Entries)
		{
			const FZoneLaneProfile& Profile = Input.Profiles[Entry.Profile.ID];
			Profiles.Add(Entry.bReverseProfile ? MirrorProfile(Profile) : Profile);
			FZoneShapePoint& Point = Points.Emplace_GetRef(Entry.Position);
			Point.Type = FZoneShapePointType::LaneProfile;
			Point.SetRotationFromForwardAndUp(Entry.Forward, Entry.Up);
			Point.TangentLength = Profile.GetLanesTotalWidth() * 0.5f;
			Point.InnerTurnRadius = Entry.InnerTurnRadius;
			Point.SetLaneConnectionRestrictions(static_cast<EZoneShapeLaneConnectionRestrictions>(Entry.Restrictions));
		}
		UE::ZoneShape::Utilities::TessellatePolygonShape(Points, Road.Routing, Profiles, Road.Tags, FMatrix::Identity, Storage, Geometry->Links);

		const auto GetPermanentLane = [&](const int32 Index, const EZoneLaneDirection Direction, const FVector& Position)
		{
			const int32 Lane = FindProfileLane(Points[Index], Profiles[Index], Direction, Position);
			return GetLaneId(Entries[Index].Profile.ID, Entries[Index].bReverseProfile ? Profiles[Index].Lanes.Num() - 1 - Lane : Lane);
		};
		for (int32 Index = 0; Index < Storage.Lanes.Num(); ++Index)
		{
			const FZoneLaneData& Lane = Storage.Lanes[Index];
			const int32 SourceLane = GetPermanentLane(Lane.StartEntryId, EZoneLaneDirection::Forward, Geometry->GetLaneEnd(Index, true));
			const int32 DestLane = GetPermanentLane(Lane.EndEntryId, EZoneLaneDirection::Backward, Geometry->GetLaneEnd(Index, false));
			FZoneLaneKey& Key = Geometry->Keys.AddDefaulted_GetRef();
			Key.Road = Id;
			Key.StartEntry = Entries[Lane.StartEntryId].Id;
			Key.EndEntry = Entries[Lane.EndEntryId].Id;
			Key.Lane = (SourceLane << 16) | DestLane;
		}
	}

	if (Storage.Lanes.IsEmpty())
	{
		return nullptr;
	}
	if (!IsFinite(Storage))
	{
		UE_LOGF(LogZoneGraphRegions, Warning, "Road %lld is left out: its shape cannot be turned into lanes.", Id.Value);
		return nullptr;
	}
	check(Geometry->Keys.Num() == Storage.Lanes.Num());

	for (const FZoneLaneData& Lane : Storage.Lanes)
	{
		uint32 Hash = FCrc::MemCrc32(&Storage.LanePoints[Lane.PointsBegin], Lane.GetNumPoints() * sizeof(FVector));
		Hash = HashCombineFast(Hash, GetTypeHash(Lane.Width));
		Geometry->Hashes.Add(HashCombineFast(Hash, Lane.Tags.GetValue()));
	}
	return Geometry;
}

template <typename FunctionType>
void FZoneGraphRegionBuilder::ForEachLaneEndNear(const FVector& Position, FunctionType&& Function) const
{
	using namespace UE::ZoneGraphRegions;
	ForEachCell(Position, ConnectionTolerance, LaneEndCellSize, [&](const FIntVector& Cell)
	{
		for (auto It = LaneEndGrid.CreateConstKeyIterator(Cell); It; ++It)
		{
			const FLaneEnd& End = It.Value();
			const FBuiltRoad& Road = Roads[End.Road];
			if (FVector::DistSquared(Road.Geometry->GetLaneEnd(End.Lane, End.bStart), Position) < FMath::Square(ConnectionTolerance))
			{
				Function(End, Road);
			}
		}
	});
}

void FZoneGraphRegionBuilder::AddLaneEnds(const FZoneRoadId Id, const FGeometry& Geometry)
{
	for (int32 Lane = 0; Lane < Geometry.Keys.Num(); ++Lane)
	{
		for (const bool bStart : {true, false})
		{
			LaneEndGrid.Add(UE::ZoneGraphRegions::GetCell(Geometry.GetLaneEnd(Lane, bStart), UE::ZoneGraphRegions::LaneEndCellSize), {Id, Lane, bStart});
		}
	}
}

void FZoneGraphRegionBuilder::RemoveLaneEnds(const FZoneRoadId Id, const FGeometry& Geometry)
{
	for (int32 Lane = 0; Lane < Geometry.Keys.Num(); ++Lane)
	{
		for (const bool bStart : {true, false})
		{
			LaneEndGrid.RemoveSingle(UE::ZoneGraphRegions::GetCell(Geometry.GetLaneEnd(Lane, bStart), UE::ZoneGraphRegions::LaneEndCellSize), {Id, Lane, bStart});
		}
	}
}

void FZoneGraphRegionBuilder::MarkDirty(const FBuiltRoad& Road, TSet<int32>& DirtyRegions) const
{
	if (Road.Region == INDEX_NONE)
	{
		return;
	}
	DirtyRegions.Add(Road.Region);

	// Regions that hold copies of these lanes
	for (int32 Lane = 0; Lane < Road.Geometry->Keys.Num(); ++Lane)
	{
		for (const bool bStart : {true, false})
		{
			ForEachLaneEndNear(Road.Geometry->GetLaneEnd(Lane, bStart), [&DirtyRegions, bStart](const FLaneEnd& End, const FBuiltRoad& Other)
			{
				if (End.bStart != bStart)
				{
					DirtyRegions.Add(Other.Region);
				}
			});
		}
	}
}

void FZoneGraphRegionBuilder::MoveToRegion(const FZoneGraphRegionBuildInput& Input, const FZoneRoadId Id, FBuiltRoad& Road)
{
	int32 NewRegion = INDEX_NONE;
	if (Road.Geometry)
	{
		FIntPoint Cell = FIntPoint::ZeroValue;
		if (Input.RegionSize > 0.0)
		{
			const FVector Place = Road.Snapped.bHasRegionAnchor ? Road.Snapped.RegionAnchor : Road.Geometry->Storage.Zones[0].Bounds.GetCenter();
			Cell = FIntPoint(FMath::FloorToInt32(Place.X / Input.RegionSize), FMath::FloorToInt32(Place.Y / Input.RegionSize));
		}
		if (const int32* Known = RegionOfCell.Find(Cell))
		{
			NewRegion = *Known;
		}
		else
		{
			NewRegion = FreeRegions.IsEmpty() ? Regions.AddDefaulted() : FreeRegions.Pop();
			Regions[NewRegion].Cell = Cell;
			RegionOfCell.Add(Cell, NewRegion);
		}
	}

	if (NewRegion != Road.Region)
	{
		if (Road.Region != INDEX_NONE)
		{
			Regions[Road.Region].Roads.Remove(Id);
		}
		if (NewRegion != INDEX_NONE)
		{
			Regions[NewRegion].Roads.Add(Id);
		}
		Road.Region = NewRegion;
	}
}

FZoneGraphBuiltRegion FZoneGraphRegionBuilder::BuildRegion(const FZoneGraphRegionBuildInput& Input, const int32 RegionIndex) const
{
	using namespace UE::ZoneGraphRegions;
	TRACE_CPUPROFILER_EVENT_SCOPE(ZoneGraphRegions_BuildRegion);

	FZoneGraphBuiltRegion Result;
	Result.Region = RegionIndex;
	FZoneGraphStorage& Storage = Result.Storage;
	FZoneGraphRegionTable& Table = Result.Table;
	TArray<FZoneShapeLaneInternalLink> Links;

	TArray<FZoneRoadId> Members = Regions[RegionIndex].Roads.Array();
	Members.Sort();
	for (const FZoneRoadId Id : Members)
	{
		const FGeometry& Geometry = *Roads[Id].Geometry;
		AppendStorage(Geometry.Storage, Geometry.Links, Storage, Links);
		Table.LaneKeys.Append(Geometry.Keys);
		Table.LaneHashes.Append(Geometry.Hashes);
	}
	const int32 NumLanes = Storage.Lanes.Num();
	for (const FZoneLaneData& Lane : Storage.Lanes)
	{
		Table.LaneTags.Add(Lane.Tags);
	}

	// Copy every lane of another region that continues one of these
	TArray<FLaneEnd> PortalEnds;
	for (int32 LaneIndex = 0; LaneIndex < NumLanes; ++LaneIndex)
	{
		const FZoneLaneData& Lane = Storage.Lanes[LaneIndex];
		const FZoneRoadId RoadId = Table.LaneKeys[LaneIndex].Road;
		for (const bool bStart : {true, false})
		{
			ForEachLaneEndNear(Storage.LanePoints[bStart ? Lane.PointsBegin : Lane.GetLastPoint()], [&](const FLaneEnd& End, const FBuiltRoad& Other)
			{
				// A lane cannot be linked to its own road either, so a ring goes on through a copy of itself
				const bool bRing = End.Road == RoadId && Other.Snapped.Type == EZoneRoadType::Road;
				if (End.bStart != bStart && (Other.Region != RegionIndex || bRing)
					&& Lane.Tags.ContainsAny(Other.Geometry->Storage.Lanes[End.Lane].Tags & Input.LaneConnectionMask))
				{
					PortalEnds.AddUnique(End);
				}
			});
		}
	}
	PortalEnds.Sort([](const FLaneEnd& A, const FLaneEnd& B)
	{
		if (A.Road != B.Road)
		{
			return A.Road < B.Road;
		}
		return A.Lane == B.Lane ? A.bStart && !B.bStart : A.Lane < B.Lane;
	});
	for (const FLaneEnd& End : PortalEnds)
	{
		const FGeometry& Geometry = *Roads[End.Road].Geometry;
		FZoneLanePortal& Portal = Table.Portals.AddDefaulted_GetRef();
		Portal.Target = Geometry.Keys[End.Lane];
		Portal.bAtStart = End.bStart;
		Portal.StartDistance = AppendLanePart(Geometry.Storage, End.Lane, End.bStart, Input.PortalLength, Storage);
	}

	ConnectLanes(Storage, Links);

	// Tags of the game come last: a tag that marks closed lanes must not connect them
	for (int32 LaneIndex = 0; LaneIndex < Storage.Lanes.Num(); ++LaneIndex)
	{
		const bool bPortal = LaneIndex >= NumLanes;
		const FZoneLaneKey& Key = bPortal ? Table.Portals[LaneIndex - NumLanes].Target : Table.LaneKeys[LaneIndex];
		FZoneGraphTagMask& Tags = Storage.Lanes[LaneIndex].Tags;
		if (const FZoneLaneTagChange* Change = Roads[Key.Road].LaneTags.Find(Key))
		{
			Tags = Change->Apply(Tags);
		}
		if (bPortal)
		{
			Tags.Add(Input.PortalTag);
		}
	}

	BuildBounds(Storage);
	return Result;
}

FZoneGraphRegionBuildResult FZoneGraphRegionBuilder::Build(const FZoneGraphRegionBuildInput& Input)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(ZoneGraphRegions_Build);
	const double StartTime = FPlatformTime::Seconds();

	TSet<int32> DirtyRegions;
	TSet<FZoneRoadId> Candidates;
	TArray<FVector> Places;

	if (Input.bRebuildAll)
	{
		for (TPair<FZoneRoadId, FBuiltRoad>& Road : Roads)
		{
			Road.Value.Geometry.Reset();
			Road.Value.Region = INDEX_NONE;
			Candidates.Add(Road.Key);
		}
		for (const TPair<FIntPoint, int32>& Region : RegionOfCell)
		{
			Regions[Region.Value].Roads.Reset();
			DirtyRegions.Add(Region.Value);
		}
		RegionOfCell.Reset();
		LaneEndGrid.Reset();
		ConnectorGrid.Reset();
		ConnectorCellSize = 0.0;
	}
	if (ConnectorCellSize == 0.0)
	{
		ConnectorCellSize = FMath::Max(10.0, Input.SnapDistance * 2.0);
		for (const TPair<FZoneRoadId, FBuiltRoad>& Road : Roads)
		{
			AddConnectors(Road.Key, Road.Value.Drawn, Places);
		}
		Places.Reset();
	}

	// Take over the changes. Roads that are gone tell their neighbours before they go.
	TSet<FZoneRoadId> Retagged;
	for (const FZoneGraphRegionBuildInput::FChangedRoad& Change : Input.Changes)
	{
		if (const FBuiltRoad* Old = Roads.Find(Change.Id))
		{
			RemoveConnectors(Change.Id, Old->Drawn, Places);
		}
		if (Change.Road.IsSet())
		{
			FBuiltRoad& Road = Roads.FindOrAdd(Change.Id);
			Road.Drawn = Change.Road.GetValue();
			AddConnectors(Change.Id, Road.Drawn, Places);
			Candidates.Add(Change.Id);
			if (!Road.LaneTags.OrderIndependentCompareEqual(Change.LaneTags))
			{
				Road.LaneTags = Change.LaneTags;
				Retagged.Add(Change.Id);
			}
		}
		else if (const FBuiltRoad* Old = Roads.Find(Change.Id))
		{
			MarkDirty(*Old, DirtyRegions);
			if (Old->Geometry)
			{
				RemoveLaneEnds(Change.Id, *Old->Geometry);
				Regions[Old->Region].Roads.Remove(Change.Id);
			}
			Roads.Remove(Change.Id);
		}
	}

	// An end can lose or win its partner when something changes near it or near the partner
	constexpr double RoundingMargin = 1.0;
	for (const FVector& Place : Places)
	{
		FindRoadsNear(Place, Input.SnapDistance * 2.0 + RoundingMargin, Candidates);
	}

	struct FWork
	{
		FZoneRoadId Id;
		FZoneRoad Snapped;
		TSharedPtr<const FGeometry> Geometry;
	};
	TArray<FWork> Work;
	TArray<FZoneRoadId> SortedCandidates = Candidates.Array();
	SortedCandidates.Sort(); // regions get their numbers in this order
	for (const FZoneRoadId Id : SortedCandidates)
	{
		const FBuiltRoad& Road = Roads[Id];
		FZoneRoad Snapped = Snap(Input, Id, Road.Drawn);
		if (!Road.Geometry || !(Snapped == Road.Snapped))
		{
			Work.Add({Id, MoveTemp(Snapped)});
		}
	}

	ParallelFor(TEXT("ZoneGraphRegions.Tessellate"), Work.Num(), 4, [&Work, &Input](const int32 Index)
	{
		Work[Index].Geometry = Tessellate(Input, Work[Index].Id, Work[Index].Snapped);
	});

	// First all regions the old lanes touched, then those the new ones touch
	for (const FWork& Item : Work)
	{
		MarkDirty(Roads[Item.Id], DirtyRegions);
	}
	for (FWork& Item : Work)
	{
		FBuiltRoad& Road = Roads[Item.Id];
		if (Road.Geometry)
		{
			RemoveLaneEnds(Item.Id, *Road.Geometry);
		}
		Road.Snapped = MoveTemp(Item.Snapped);
		Road.Geometry = Item.Geometry;
		MoveToRegion(Input, Item.Id, Road);
		if (Road.Geometry)
		{
			AddLaneEnds(Item.Id, *Road.Geometry);
		}
	}
	for (const FWork& Item : Work)
	{
		MarkDirty(Roads[Item.Id], DirtyRegions);
	}
	for (const FZoneRoadId Id : Retagged)
	{
		MarkDirty(Roads[Id], DirtyRegions);
	}

	FZoneGraphRegionBuildResult Result;
	TArray<int32> SortedRegions = DirtyRegions.Array();
	SortedRegions.Sort();
	Result.Regions.SetNum(SortedRegions.Num());
	ParallelFor(TEXT("ZoneGraphRegions.Regions"), SortedRegions.Num(), 1, [this, &Input, &Result, &SortedRegions](const int32 Index)
	{
		Result.Regions[Index] = BuildRegion(Input, SortedRegions[Index]);
	});

	for (const int32 Region : SortedRegions)
	{
		if (Regions[Region].Roads.IsEmpty())
		{
			// After a full rebuild the cell can already belong to another region
			const int32* Current = RegionOfCell.Find(Regions[Region].Cell);
			if (Current && *Current == Region)
			{
				RegionOfCell.Remove(Regions[Region].Cell);
			}
			FreeRegions.Add(Region);
		}
	}

	Result.Stats.ChangedRoads = Input.Changes.Num();
	Result.Stats.TessellatedRoads = Work.Num();
	Result.Stats.BuiltRegions = SortedRegions.Num();
	Result.Stats.Milliseconds = (FPlatformTime::Seconds() - StartTime) * 1000.0;
	return Result;
}
