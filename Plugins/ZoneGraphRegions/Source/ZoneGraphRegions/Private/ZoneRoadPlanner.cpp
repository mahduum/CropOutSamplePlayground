#include "ZoneRoadPlanner.h"
#include "ZoneGraphRegionBuilder.h"
#include "ZoneGraphSettings.h"
#include "ZoneRoadPlannerTypes.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(ZoneRoadPlanner)

namespace UE::ZoneGraphRegions
{
/** Round a place where one road passes over another. */
struct FPassedPlace
{
	FVector2D Position;
	double Radius = 0.0;
};

/** @return true if the engine makes lanes from one road to another. Both directions lead into the junction. */
static bool CanTurn(const FVector& From, const FVector& To)
{
	constexpr double Margin = 0.1;
	return GetAngle(From, -To) < GetDefault<UZoneGraphSettings>()->GetBuildSettings().LaneConnectionAngle - Margin;
}

/** Calls the function for each place where two paths cross in plan view, with the index of the chord and the time on it for both, and the sine of the angle. */
template <typename FunctionType>
static void ForEachCrossing(const FZoneRoadPath& A, const FZoneRoadPath& B, FunctionType&& Function)
{
	if (!A.Bounds.IsValid || !B.Bounds.IsValid || !A.Bounds.IntersectXY(B.Bounds))
	{
		return;
	}
	for (int32 IndexA = 0; IndexA + 1 < A.Positions.Num(); ++IndexA)
	{
		const FVector2D StartA = To2D(A.Positions[IndexA]);
		const FVector2D AlongA = To2D(A.Positions[IndexA + 1]) - StartA;
		for (int32 IndexB = 0; IndexB + 1 < B.Positions.Num(); ++IndexB)
		{
			const FVector2D StartB = To2D(B.Positions[IndexB]);
			const FVector2D AlongB = To2D(B.Positions[IndexB + 1]) - StartB;
			const double Cross = FVector2D::CrossProduct(AlongA, AlongB);
			const double Sine = FMath::Abs(Cross) / FMath::Max(AlongA.Size() * AlongB.Size(), UE_DOUBLE_SMALL_NUMBER);
			if (Sine < UE_KINDA_SMALL_NUMBER)
			{
				continue;
			}
			const double TimeA = FVector2D::CrossProduct(StartB - StartA, AlongB) / Cross;
			const double TimeB = FVector2D::CrossProduct(StartB - StartA, AlongA) / Cross;
			if (TimeA >= 0.0 && TimeA <= 1.0 && TimeB >= 0.0 && TimeB <= 1.0)
			{
				Function(IndexA, TimeA, IndexB, TimeB, Sine);
			}
		}
	}
}

/** @param Skipped distances from the start of the road that do not count, for a point of the same road. */
static bool IsInside(const FBand& Band, const FVector& Point, const FZoneRoadConnectOptions& Options, const FDoubleInterval& Skipped = FDoubleInterval())
{
	const FZoneRoadPath& Path = *Band.Path;
	const double Reach = Band.HalfWidth - Options.OverlapTolerance;
	if (Reach <= 0.0 || Point.X < Path.Bounds.Min.X - Reach || Point.X > Path.Bounds.Max.X + Reach || Point.Y < Path.Bounds.Min.Y - Reach || Point.Y > Path.Bounds.Max.Y + Reach)
	{
		return false;
	}
	const FVector2D Place = To2D(Point);
	double BestSquared = FMath::Square(Reach);
	int32 Chord = INDEX_NONE;
	double ChordTime = 0.0;
	for (int32 Index = 0; Index + 1 < Path.Positions.Num(); ++Index)
	{
		if (Skipped.IsValid() && Path.Distances[Index + 1] > Skipped.Min && Path.Distances[Index] < Skipped.Max)
		{
			continue;
		}
		const FVector2D Start = To2D(Path.Positions[Index]);
		const FVector2D Along = To2D(Path.Positions[Index + 1]) - Start;
		const double Time = FMath::Clamp(FVector2D::DotProduct(Place - Start, Along) / FMath::Max(Along.SizeSquared(), UE_DOUBLE_SMALL_NUMBER), 0.0, 1.0);
		const double Squared = FVector2D::DistSquared(Place, Start + Along * Time);
		if (Squared < BestSquared)
		{
			BestSquared = Squared;
			Chord = Index;
			ChordTime = Time;
		}
	}
	if (Chord == INDEX_NONE)
	{
		return false;
	}

	// Not before the start or behind the end: roads that go on there only touch
	const FVector2D Direction = To2D(Path.Positions[Chord + 1] - Path.Positions[Chord]).GetSafeNormal();
	if ((Chord == 0 && FVector2D::DotProduct(Place - To2D(Path.Positions[0]), Direction) < Options.OverlapTolerance)
		|| (Chord == Path.Positions.Num() - 2 && FVector2D::DotProduct(Place - To2D(Path.Positions.Last()), Direction) > -Options.OverlapTolerance))
	{
		return false;
	}
	return FMath::Abs(Point.Z - FMath::Lerp(Path.Positions[Chord].Z, Path.Positions[Chord + 1].Z, ChordTime)) < Options.ClearHeight;
}

/** Tests points across the width of one road, all along it. The other one may be the same road. */
static bool HasPointInside(const FBand& Band, const FBand& Other, TConstArrayView<FPassedPlace> Ignored, const FZoneRoadConnectOptions& Options, FVector& OutPlace)
{
	constexpr double SampleDistance = 100.0;

	// A road may turn back as tightly as its width allows: half a circle, of which the radius is half the width
	const double SelfDistance = Band.HalfWidth * UE_DOUBLE_PI + Options.OverlapTolerance;
	const double Length = Band.Path->GetLength();
	const int32 Steps = FMath::Max(2, FMath::CeilToInt32(Length / SampleDistance));
	for (int32 Step = 0; Step <= Steps; ++Step)
	{
		const double Along = Length * Step / Steps;
		const FDoubleInterval Skipped = &Band == &Other ? FDoubleInterval(Along - SelfDistance, Along + SelfDistance) : FDoubleInterval();
		const FVector Center = Band.Path->GetPosition(Along);
		const FVector Right = GetRight(Band.Path->GetDirection(Along)) * Band.HalfWidth;
		for (const double Side : {-1.0, -0.5, 0.0, 0.5, 1.0})
		{
			const FVector Point = Center + Right * Side;
			if (IsInside(Other, Point, Options, Skipped)
				&& !Ignored.ContainsByPredicate([&Point](const FPassedPlace& Place) { return FVector2D::DistSquared(Place.Position, To2D(Point)) < FMath::Square(Place.Radius); }))
			{
				OutPlace = Point;
				return true;
			}
		}
	}
	return false;
}

static bool FindOverlapOf(const FBand& Road, const FBand& Other, const bool bPassesOver, const FZoneRoadConnectOptions& Options, FVector& OutPlace)
{
	const double Reach = Road.HalfWidth + Other.HalfWidth;
	if (!Road.Path->Bounds.ExpandBy(Reach).IntersectXY(Other.Path->Bounds))
	{
		return false;
	}
	TArray<FPassedPlace> Ignored;
	if (bPassesOver)
	{
		// Only where the new road comes out again on the other side
		ForEachCrossing(*Road.Path, *Other.Path, [&](const int32 Index, const double Time, int32, double, const double Sine)
		{
			if (Sine < FMath::Sin(FMath::DegreesToRadians(MinMeetingAngle)))
			{
				return;
			}
			const double Along = FMath::Lerp(Road.Path->Distances[Index], Road.Path->Distances[Index + 1], Time);
			const double Radius = Reach / Sine; // not less than the longer diagonal of the area both cover
			if (Along >= Radius && Road.Path->GetLength() - Along >= Radius)
			{
				Ignored.Add({To2D(FMath::Lerp(Road.Path->Positions[Index], Road.Path->Positions[Index + 1], Time)), Radius + Options.OverlapTolerance});
			}
		});
	}
	// Both ways: the corners of either road may be the only part inside the other one
	return HasPointInside(Road, Other, Ignored, Options, OutPlace) || HasPointInside(Other, Road, Ignored, Options, OutPlace);
}

static FZoneRoadPoint& GetEnd(TArray<FZoneRoadPoint>& Points, const EZoneRoadEnd End) { return End == EZoneRoadEnd::Start ? Points[0] : Points.Last(); }

/** Moves an end. The curve next to it follows, so a straight road stays straight. */
static void MoveEnd(TArray<FZoneRoadPoint>& Points, const EZoneRoadEnd End, const FVector& Position)
{
	const bool bStart = End == EZoneRoadEnd::Start;
	FZoneRoadPoint& Point = GetEnd(Points, End);
	const FVector Step = (Position - Point.Position) / 3.0;
	Point.Position = Position;
	(bStart ? Point.OutControl : Point.InControl) -= Step;
	if (Points.Num() == 2)
	{
		FZoneRoadPoint& Other = bStart ? Points[1] : Points[0];
		(bStart ? Other.InControl : Other.OutControl) += Step;
	}
}

static FVector GetOutward(const TArray<FZoneRoadPoint>& Points, const EZoneRoadEnd End)
{
	FZoneRoad Road;
	Road.Points = Points;
	return GetOutward(Road, End);
}
}

FZoneRoadPlanner::FZoneRoadPlanner(const FZoneRoadNetwork& Network, TConstArrayView<FVector> Places, const FZoneRoadConnectOptions& InOptions)
	: Options(InOptions)
{
	Options.MinPieceLength = FMath::Max(Options.MinPieceLength, UE::ZoneGraphRegions::MinRoadLength);
	FBox Box(ForceInit);
	for (const FVector& Place : Places)
	{
		Box += Place;
	}
	if (Box.IsValid)
	{
		// Curves may leave the box of their points, and junctions reach beyond the roads they cut
		constexpr double JunctionReach = 3000.0;
		Local = Network.CopyNearby(Box.ExpandBy(Options.MaxDistance * FZoneRoadConnectionChoice::KeepFactor + JunctionReach + Box.GetSize().Size() * 0.35));
	}
	for (const TPair<FZoneRoadId, FZoneRoad>& Road : Local.GetRoads())
	{
		Ids.Add(Road.Key);
		if (Road.Value.Type == EZoneRoadType::Road)
		{
			Paths.Emplace(Road.Key, MakeShared<const FZoneRoadPath>(Road.Value.Points));
		}
	}
	Ids.Sort(); // the same result in any order
}

FZoneRoadPlanner::~FZoneRoadPlanner() = default;

double FZoneRoadPlanner::GetRoadLength(const FZoneRoadId Road) const
{
	const TSharedRef<const FZoneRoadPath>* Path = Paths.Find(Road);
	return Path ? (*Path)->GetLength() : -1.0;
}

double FZoneRoadPlanner::GetDistanceAlong(const FZoneRoadId Road, const FVector& Position) const
{
	const TSharedRef<const FZoneRoadPath>* Path = Paths.Find(Road);
	return Path ? (*Path)->FindNearest(Position) : -1.0;
}

// Options

static FZoneRoadConnection MakeLooseEnd(const FVector& Position)
{
	FZoneRoadConnection Connection;
	Connection.Position = Position;
	Connection.Score = UE_DOUBLE_BIG_NUMBER;
	return Connection;
}

FZoneLaneProfileRef FZoneRoadPlanner::AddProfile(const FZoneLaneProfile& Lanes)
{
	return Local.AddProfile(Lanes);
}

static int32 CountLanes(const FZoneLaneProfile& Profile)
{
	int32 Count = 0;
	for (const FZoneLaneDesc& Lane : Profile.Lanes)
	{
		Count += Lane.Direction != EZoneLaneDirection::None ? 1 : 0;
	}
	return Count;
}

/** @return the lanes a new road gets there, seen in its own direction. Empty if it keeps those that were drawn. */
FZoneLaneProfile FZoneRoadPlanner::GetInheritedLanes(const FZoneRoadConnection& Connection, const EZoneRoadEnd NewEnd) const
{
	FZoneLaneProfile Result;
	const FZoneRoad* Road = Local.FindRoad(Connection.Road);
	const FZoneLaneProfile* Lanes = nullptr;
	bool bSameDirection = true;
	if (Road && Connection.Type == EZoneRoadConnectionType::Continue)
	{
		Lanes = Local.FindProfile(Road->Profile);
		bSameDirection = Connection.End != NewEnd;
	}
	else if (Road && Connection.Type == EZoneRoadConnectionType::Opening)
	{
		const FZoneRoadJunctionEntry* Entry = Road->Entries.FindByPredicate([&Connection](const FZoneRoadJunctionEntry& Other) { return Other.Id == Connection.Entry; });
		Lanes = Entry ? Local.FindProfile(Entry->Profile) : nullptr;
		bSameDirection = Entry && Entry->bReverseProfile == (NewEnd == EZoneRoadEnd::Start);
	}
	if (!Lanes)
	{
		return Result;
	}
	Result = *Lanes;
	if (Connection.Type == EZoneRoadConnectionType::Continue)
	{
		if (Connection.FirstLane < 0 || Connection.NumLanes <= 0 || Connection.FirstLane + Connection.NumLanes > Lanes->Lanes.Num())
		{
			Result.Lanes.Reset();
			return Result;
		}
		Result.Lanes = TArray<FZoneLaneDesc>(&Lanes->Lanes[Connection.FirstLane], Connection.NumLanes);
	}
	return bSameDirection ? Result : UE::ZoneGraphRegions::MirrorProfile(Result);
}

/**
 * Fits lanes that were drawn to those they go on from, which all stay. If more were drawn, lanes with the same direction are doubled, towards the edge of the road.
 * So lanes that were drawn in a fitting order stay as they are. A direction that the other road does not have is replaced: the number of lanes always stays.
 * @param OutExtraWidth what is added at the right and at the left.
 */
static FZoneLaneProfile FitLanes(const FZoneLaneProfile& Drawn, const FZoneLaneProfile& Inherited, FVector2D& OutExtraWidth)
{
	OutExtraWidth = FVector2D::ZeroVector;
	FZoneLaneProfile Result = Inherited;
	const int32 NumExtra = CountLanes(Drawn) - CountLanes(Inherited);
	if (NumExtra <= 0 || CountLanes(Inherited) == 0)
	{
		return Result;
	}
	const auto Count = [](const FZoneLaneProfile& Profile, const EZoneLaneDirection Direction)
	{
		int32 Number = 0;
		for (const FZoneLaneDesc& Lane : Profile.Lanes)
		{
			Number += Lane.Direction == Direction ? 1 : 0;
		}
		return Number;
	};
	const int32 NumForward = Count(Inherited, EZoneLaneDirection::Forward);
	const int32 NumBackward = Count(Inherited, EZoneLaneDirection::Backward);
	const int32 ExtraForward = NumForward == 0 ? 0 : NumBackward == 0 ? NumExtra : FMath::Clamp(Count(Drawn, EZoneLaneDirection::Forward) - NumForward, 0, NumExtra);
	for (const EZoneLaneDirection Direction : {EZoneLaneDirection::Forward, EZoneLaneDirection::Backward})
	{
		for (int32 Left = Direction == EZoneLaneDirection::Forward ? ExtraForward : NumExtra - ExtraForward; Left > 0; --Left)
		{
			const auto HasDirection = [Direction](const FZoneLaneDesc& Lane) { return Lane.Direction == Direction; };
			const int32 First = Result.Lanes.IndexOfByPredicate(HasDirection);
			const int32 Last = Result.Lanes.FindLastByPredicate(HasDirection);
			const bool bRight = First <= Result.Lanes.Num() - 1 - Last; // listed from the right edge to the left one
			const FZoneLaneDesc Copy = Result.Lanes[bRight ? First : Last];
			Result.Lanes.Insert(Copy, bRight ? First : Last + 1);
			(bRight ? OutExtraWidth.X : OutExtraWidth.Y) += Copy.Width;
		}
	}
	return Result;
}

/** @return the lanes a new road gets there: always as many as were drawn, except at an opening. */
FZoneLaneProfile FZoneRoadPlanner::GetFittedLanes(const FZoneRoadConnection& Connection, const EZoneRoadEnd NewEnd, const FZoneLaneProfileRef& Profile, FVector2D& OutExtraWidth) const
{
	OutExtraWidth = FVector2D::ZeroVector;
	const FZoneLaneProfile Inherited = GetInheritedLanes(Connection, NewEnd);
	const FZoneLaneProfile* Drawn = Local.FindProfile(Profile);
	return Drawn && Connection.Type == EZoneRoadConnectionType::Continue ? FitLanes(*Drawn, Inherited, OutExtraWidth) : Inherited;
}

/** @return true if a road drawn with this profile can go on there: for the same traffic, and at an opening with as many lanes. */
bool FZoneRoadPlanner::CanInherit(const FZoneRoadConnection& Connection, const EZoneRoadEnd NewEnd, const FZoneLaneProfileRef& Profile, const bool bKeepLanes) const
{
	const FZoneLaneProfile* Drawn = Local.FindProfile(Profile);
	const FZoneLaneProfile Inherited = GetInheritedLanes(Connection, NewEnd);
	const int32 NumInherited = CountLanes(Inherited);
	if (!Drawn || NumInherited == 0)
	{
		return false;
	}
	FVector2D ExtraWidth;
	if (Drawn->Lanes == GetFittedLanes(Connection, NewEnd, Profile, ExtraWidth).Lanes)
	{
		return true;
	}
	const int32 NumDrawn = CountLanes(*Drawn);

	// A road can get wider where another one ends. An opening has to be used as a whole.
	const bool bFits = Connection.Type == EZoneRoadConnectionType::Continue ? NumInherited <= NumDrawn : NumInherited == NumDrawn;
	if (bKeepLanes || !bFits)
	{
		return false;
	}
	FZoneGraphTagMask Traffic = FZoneGraphTagMask::None;
	for (const FZoneLaneDesc& Lane : Drawn->Lanes)
	{
		Traffic = Lane.Direction != EZoneLaneDirection::None ? Traffic | Lane.Tags : Traffic;
	}
	return !Inherited.Lanes.ContainsByPredicate([Traffic](const FZoneLaneDesc& Lane)
		{ return Lane.Direction != EZoneLaneDirection::None && !Lane.Tags.ContainsAny(Traffic) && Lane.Tags != Traffic; });
}

/** Finds the lanes nearest to the place in which a new road can go on where a road ends. @param Connection has the road and its end, and gets the lanes. */
bool FZoneRoadPlanner::FindLanesToContinue(const FVector& Position, const EZoneRoadEnd NewEnd, const FZoneLaneProfileRef& Profile, const bool bKeepLanes, FZoneRoadConnection& Connection) const
{
	const FZoneRoadEndRef End(Connection.Road, Connection.End);
	const FZoneRoad& Road = *Local.FindRoad(End.Road);
	const FZoneLaneProfile* Lanes = Local.FindProfile(Road.Profile);
	const FZoneLaneProfile* Drawn = Local.FindProfile(Profile);
	if (!Lanes || !Drawn || Local.IsAtJunction(End))
	{
		return false;
	}
	TArray<int32> Indices;
	for (int32 Index = 0; Index < Lanes->Lanes.Num(); ++Index)
	{
		if (Lanes->Lanes[Index].Direction != EZoneLaneDirection::None)
		{
			Indices.Add(Index);
		}
	}
	const TArray<FZoneRoadId> Users = Local.FindRoadsOfLanes(End);
	const int32 Num = FMath::Min(Indices.Num(), CountLanes(*Drawn));
	Connection.NumExtraLanes = CountLanes(*Drawn) - Num;
	bool bFound = false;
	for (int32 Begin = 0; Num > 0 && Begin + Num <= Indices.Num(); ++Begin)
	{
		FZoneRoadConnection Option = Connection;
		Option.Type = EZoneRoadConnectionType::Continue;
		Option.bAllLanes = Num == Indices.Num();
		Option.FirstLane = Option.bAllLanes ? 0 : Indices[Begin];
		Option.NumLanes = Option.bAllLanes ? Lanes->Lanes.Num() : Indices[Begin + Num - 1] - Option.FirstLane + 1;
		bool bFree = true;
		for (int32 Index = Option.FirstLane; Index < Option.FirstLane + Option.NumLanes; ++Index)
		{
			bFree &= !Users[Index].IsValid();
		}
		if (!bFree || !CanInherit(Option, NewEnd, Profile, bKeepLanes))
		{
			continue;
		}
		Option.Position = UE::ZoneGraphRegions::GetLanePlace(Road, End.End, *Lanes, Option.FirstLane, Option.NumLanes);
		Option.Distance = FVector::Dist(Option.Position, Position);
		if (!bFound || Option.Distance < Connection.Distance)
		{
			Connection = Option;
			bFound = true;
		}
	}
	return bFound;
}

void FZoneRoadPlanner::InheritLanes(FZoneRoadDrawing& Drawing, const FZoneRoadConnection& Connection, const EZoneRoadEnd NewEnd) const
{
	FVector2D ExtraWidth;
	const FZoneLaneProfile Lanes = GetFittedLanes(Connection, NewEnd, Drawing.Profile, ExtraWidth);
	if (Lanes.Lanes.IsEmpty())
	{
		return;
	}
	Drawing.bKeepLanes = true;

	// The profile of the other road itself if possible, so that they can be joined later
	const FZoneRoad& Road = *Local.FindRoad(Connection.Road);
	if (Connection.Type == EZoneRoadConnectionType::Continue && Local.FindProfile(Road.Profile)->Lanes == Lanes.Lanes)
	{
		Drawing.Profile = Road.Profile;
	}
	else if (const FZoneLaneProfile* Drawn = Local.FindProfile(Drawing.Profile); !Drawn || Drawn->Lanes != Lanes.Lanes)
	{
		Drawing.Profile = Local.AddProfile(Lanes);
	}
}

TArray<FZoneRoadConnection> FZoneRoadPlanner::FindConnections(const FVector& Position, const EZoneRoadEnd NewEnd, const FZoneLaneProfileRef& Profile, const bool bKeepLanes) const
{
	using namespace UE::ZoneGraphRegions;

	// Ends, openings and junctions count as nearer by the width of their road, because the road itself is always at least as near as its end
	constexpr double Preferred = 50.0;
	const double MaxDistance = Options.MaxDistance * FZoneRoadConnectionChoice::KeepFactor;
	TArray<FZoneRoadConnection> Result;
	const auto Add = [&Result](const EZoneRoadConnectionType Type, const FZoneRoadId Road, const FVector& Place, const double Distance, const double Score) -> FZoneRoadConnection&
	{
		FZoneRoadConnection& Connection = Result.AddDefaulted_GetRef();
		Connection.Type = Type;
		Connection.Road = Road;
		Connection.Position = Place;
		Connection.Distance = Distance;
		Connection.Score = Score;
		return Connection;
	};

	for (const FZoneRoadId Id : Ids)
	{
		const FZoneRoad& Road = *Local.FindRoad(Id);
		if (Road.Type == EZoneRoadType::Junction)
		{
			if (Road.Entries.IsEmpty())
			{
				continue;
			}
			const FVector Center = GetCenter(Road);
			double Nearest = FVector::Dist(Center, Position);
			double Width = 0.0;
			for (const FZoneRoadJunctionEntry& Entry : Road.Entries)
			{
				const double Distance = FVector::Dist(Entry.Position, Position);
				const double EntryWidth = GetWidth(Local, Entry.Profile);
				Nearest = FMath::Min(Nearest, Distance);
				Width = FMath::Max(Width, EntryWidth);
				FZoneRoadConnection Opening;
				Opening.Type = EZoneRoadConnectionType::Opening;
				Opening.Road = Id;
				Opening.Entry = Entry.Id;
				if (Distance <= MaxDistance && CanInherit(Opening, NewEnd, Profile, bKeepLanes) && Local.IsOpeningFree(Id, Entry))
				{
					Add(EZoneRoadConnectionType::Opening, Id, Entry.Position, Distance, Distance - EntryWidth - Preferred).Entry = Entry.Id;
				}
			}
			if (Nearest <= MaxDistance)
			{
				Add(EZoneRoadConnectionType::Junction, Id, Center, Nearest, Nearest - Width);
			}
			continue;
		}

		const double Width = GetWidth(Local, Road.Profile);
		for (const EZoneRoadEnd End : {EZoneRoadEnd::Start, EZoneRoadEnd::End})
		{
			const FVector& Place = Road.GetEndPoint(End).Position;
			const double Distance = FVector::Dist(Place, Position);
			FZoneRoadConnection Lanes;
			Lanes.Road = Id;
			Lanes.End = End;
			if (Distance <= MaxDistance + Width * 0.5 && FindLanesToContinue(Position, NewEnd, Profile, bKeepLanes, Lanes) && Lanes.Distance <= MaxDistance)
			{
				Lanes.Score = Lanes.Distance - Width - Preferred;
				Result.Add(Lanes);
			}
			if (Distance > MaxDistance)
			{
				continue;
			}
			const TArray<FZoneRoadEndRef> Ends = Local.FindLooseEnds(Place);
			if (Ends.IsEmpty() || !(Ends[0] == FZoneRoadEndRef(Id, End)))
			{
				continue; // in a junction, or several ends at one place, which are one option
			}
			// A junction would cut off roads that go on in some of the lanes
			const bool bGoesOn = Local.FindRoadsOfLanes(Ends[0]).ContainsByPredicate([&Ends](const FZoneRoadId User)
				{ return User.IsValid() && !Ends.ContainsByPredicate([User](const FZoneRoadEndRef& Other) { return Other.Road == User; }); });
			if (!bGoesOn)
			{
				Add(EZoneRoadConnectionType::RoadEnd, Id, Place, Distance, Distance - Width).End = End;
			}
		}

		// One option each time the road comes by
		const FZoneRoadPath& Path = *Paths.FindChecked(Id);
		if (Path.Bounds.ComputeSquaredDistanceToPoint(Position) > FMath::Square(MaxDistance))
		{
			continue;
		}
		double BestDistance = UE_DOUBLE_BIG_NUMBER;
		double BestAlong = 0.0;
		FVector BestPlace = FVector::ZeroVector;
		for (int32 Index = 0; Index < Path.Positions.Num(); ++Index)
		{
			double Distance = UE_DOUBLE_BIG_NUMBER;
			FVector Closest = FVector::ZeroVector;
			if (Index + 1 < Path.Positions.Num())
			{
				Closest = FMath::ClosestPointOnSegment(Position, Path.Positions[Index], Path.Positions[Index + 1]);
				Distance = FVector::Dist(Closest, Position);
			}
			if (Distance <= MaxDistance)
			{
				if (Distance < BestDistance)
				{
					BestDistance = Distance;
					BestAlong = Path.Distances[Index] + FVector::Dist(Path.Positions[Index], Closest);
					BestPlace = Closest;
				}
			}
			else if (BestDistance < UE_DOUBLE_BIG_NUMBER)
			{
				// So close to its end the end itself is the option
				if (BestAlong >= Width * 0.5 && Path.GetLength() - BestAlong >= Width * 0.5)
				{
					Add(EZoneRoadConnectionType::RoadMiddle, Id, BestPlace, BestDistance, BestDistance).Along = BestAlong;
				}
				BestDistance = UE_DOUBLE_BIG_NUMBER;
			}
		}
	}
	Result.StableSort([](const FZoneRoadConnection& A, const FZoneRoadConnection& B) { return A.Score < B.Score || (A.Score == B.Score && A.Type < B.Type); });
	Result.Add(MakeLooseEnd(Position));
	return Result;
}

/** @return true if both connect to the same end of a road, or to the same opening. */
static bool IsSamePlace(const FZoneRoadConnection& A, const FZoneRoadConnection& B)
{
	const auto IsAtEnd = [](const FZoneRoadConnection& Connection) { return Connection.Type == EZoneRoadConnectionType::Continue || Connection.Type == EZoneRoadConnectionType::RoadEnd; };
	const bool bOpenings = A.Type == EZoneRoadConnectionType::Opening && B.Type == EZoneRoadConnectionType::Opening;
	return A.Road == B.Road && ((IsAtEnd(A) && IsAtEnd(B) && A.End == B.End) || (bOpenings && A.Entry == B.Entry));
}

TArray<FZoneRoadConnection> FZoneRoadPlanner::FindConnections(const FZoneRoadDrawing& Drawing, const EZoneRoadEnd NewEnd) const
{
	if (Drawing.Points.Num() < 2)
	{
		return {};
	}
	const bool bStart = NewEnd == EZoneRoadEnd::Start;
	TArray<FZoneRoadConnection> Result = FindConnections((bStart ? Drawing.Points[0] : Drawing.Points.Last()).Position, NewEnd, Drawing.Profile, Drawing.bKeepLanes);
	FZoneRoadDrawing Alone = Drawing;
	Alone.Start = MakeLooseEnd(Drawing.Points[0].Position);
	Alone.End = MakeLooseEnd(Drawing.Points.Last().Position);

	// While a road is short, its end is still near the place where it starts. It cannot go back there.
	const FZoneRoadConnection& Other = bStart ? Drawing.End : Drawing.Start;
	Result.RemoveAll([&Other](const FZoneRoadConnection& Connection) { return IsSamePlace(Connection, Other); });

	// A junction that would only take the road through one of its openings is the same as that opening
	Result.RemoveAll([&](const FZoneRoadConnection& Connection)
	{
		const FZoneRoadConnection Opening = ResolveJunction(Connection, Drawing, NewEnd);
		return Connection.Type == EZoneRoadConnectionType::Junction && Opening.Type == EZoneRoadConnectionType::Opening
			&& Result.ContainsByPredicate([&Opening](const FZoneRoadConnection& Other) { return Other.IsSameAs(Opening); });
	});
	for (FZoneRoadConnection& Connection : Result)
	{
		if (Connection.Type == EZoneRoadConnectionType::None)
		{
			Connection.Problem = IsOnRoad(Drawing, NewEnd) ? EZoneRoadProblem::Overlap : EZoneRoadProblem::None;
			continue;
		}
		(bStart ? Alone.Start : Alone.End) = Connection;
		Connection.Problem = MakePlan(Alone, false, false).Problem;
	}
	FZoneRoadConnection AddedLane;
	if (!bStart && FindLaneOption(Drawing, AddedLane))
	{
		AddedLane.Problem = MakeLanePlan(Drawing).Problem;
		Result.Insert(AddedLane, 0);
	}
	return Result;
}

FZoneRoadConnection FZoneRoadPlanner::ResolveJunction(const FZoneRoadConnection& Connection, const FZoneRoadDrawing& Drawing, const EZoneRoadEnd NewEnd) const
{
	using namespace UE::ZoneGraphRegions;
	FZoneRoadConnection Result = Connection;
	const FZoneRoad* Junction = Connection.Type == EZoneRoadConnectionType::Junction ? Local.FindRoad(Connection.Road) : nullptr;
	if (!Junction)
	{
		return Result;
	}
	const FZoneRoadPoint& Next = NewEnd == EZoneRoadEnd::Start ? Drawing.Points[1] : Drawing.Points.Last(1);
	double BestAngle = Options.MaxBend;
	for (const FZoneRoadJunctionEntry& Entry : Junction->Entries)
	{
		const double Angle = GetAngle(Entry.Position - Next.Position, Entry.Forward);
		FZoneRoadConnection Opening = Connection;
		Opening.Type = EZoneRoadConnectionType::Opening;
		Opening.Entry = Entry.Id;
		Opening.Position = Entry.Position;
		if (Angle <= BestAngle && CanInherit(Opening, NewEnd, Drawing.Profile, Drawing.bKeepLanes) && Local.IsOpeningFree(Connection.Road, Entry))
		{
			BestAngle = Angle;
			Result = Opening;
		}
	}
	return Result;
}

// Plan

bool FZoneRoadPlanner::GetPlace(const FZoneRoadConnection& Connection, FVector& OutPlace) const
{
	if (Connection.Type == EZoneRoadConnectionType::None)
	{
		return true;
	}
	const FZoneRoad* Road = Local.FindRoad(Connection.Road);
	if (Connection.Type == EZoneRoadConnectionType::AddLane)
	{
		return false; // not a road, so nothing to connect
	}
	const bool bNeedsJunction = Connection.Type == EZoneRoadConnectionType::Opening || Connection.Type == EZoneRoadConnectionType::Junction;
	if (!Road || (Road->Type == EZoneRoadType::Junction) != bNeedsJunction)
	{
		return false;
	}
	switch (Connection.Type)
	{
	case EZoneRoadConnectionType::Opening:
		{
			const FZoneRoadJunctionEntry* Entry = Road->Entries.FindByPredicate([&Connection](const FZoneRoadJunctionEntry& Other) { return Other.Id == Connection.Entry; });
			if (!Entry || !Local.IsOpeningFree(Connection.Road, *Entry))
			{
				return false;
			}
			OutPlace = Entry->Position;
			return true;
		}
	case EZoneRoadConnectionType::Junction:
		OutPlace = UE::ZoneGraphRegions::GetCenter(*Road);
		return !Road->Entries.IsEmpty();
	case EZoneRoadConnectionType::RoadMiddle:
		OutPlace = Paths.FindChecked(Connection.Road)->GetPosition(Connection.Along);
		return FMath::IsFinite(Connection.Along);
	case EZoneRoadConnectionType::Continue:
		{
			const FZoneRoadEndRef End(Connection.Road, Connection.End);
			const FZoneLaneProfile* Lanes = Local.FindProfile(Road->Profile);
			if (!Lanes || Connection.FirstLane < 0 || Connection.NumLanes <= 0 || Connection.FirstLane + Connection.NumLanes > Lanes->Lanes.Num() || Local.IsAtJunction(End))
			{
				return false;
			}
			const TArray<FZoneRoadId> Users = Local.FindRoadsOfLanes(End);
			for (int32 Index = Connection.FirstLane; Index < Connection.FirstLane + Connection.NumLanes; ++Index)
			{
				if (Users[Index].IsValid())
				{
					return false;
				}
			}
			OutPlace = UE::ZoneGraphRegions::GetLanePlace(*Road, Connection.End, *Lanes, Connection.FirstLane, Connection.NumLanes);
			return true;
		}
	default:
		OutPlace = Road->GetEndPoint(Connection.End).Position;
		return !Local.IsAtJunction(FZoneRoadEndRef(Connection.Road, Connection.End));
	}
}

/** Makes the curve leave or arrive in this direction. */
static void SetEndDirection(TArray<FZoneRoadPoint>& Points, const EZoneRoadEnd End, const FVector& Away)
{
	using namespace UE::ZoneGraphRegions;
	const bool bStart = End == EZoneRoadEnd::Start;
	const FVector Next = (bStart ? Points[1] : Points.Last(1)).Position;
	FZoneRoadPoint& Point = GetEnd(Points, End);
	(bStart ? Point.OutControl : Point.InControl) = Away * (FVector::Dist(Next, Point.Position) / 3.0);
}

/** Moves the end of an aligned road away from the road it goes on from, so that a piece that gets wider fits between them. Lanes that both have stay in line. */
EZoneRoadProblem FZoneRoadPlanner::MakeRoomToWiden(TArray<FZoneRoadPoint>& Points, const EZoneRoadEnd NewEnd, const FZoneRoadConnection& Connection, const FVector2D& ExtraWidth) const
{
	using namespace UE::ZoneGraphRegions;

	/** Of the way ahead, so that the road itself does not get lost. */
	constexpr double MaxShare = 0.5;

	const FVector Away = GetOutward(*Local.FindRoad(Connection.Road), Connection.End);
	const FZoneRoadPoint End = GetEnd(Points, NewEnd);
	const FVector Next = (NewEnd == EZoneRoadEnd::Start ? Points[1] : Points.Last(1)).Position;

	// Not steeper than 45 degrees for the lanes at the edge
	const double MinLength = FMath::Max3(Options.MinPieceLength, ExtraWidth.X, ExtraWidth.Y);
	const double Length = FMath::Min(FMath::Max(Options.LaneTaper, MinLength), FVector::DotProduct(Next - End.Position, Away) * MaxShare);
	if (Length < MinLength)
	{
		return EZoneRoadProblem::TooShort;
	}
	const FVector Forward = NewEnd == EZoneRoadEnd::Start ? Away : -Away;
	const FVector Right = FVector::CrossProduct(End.Up, Forward).GetSafeNormal();
	MoveEnd(Points, NewEnd, End.Position + Away * Length + Right * ((ExtraWidth.X - ExtraWidth.Y) * 0.5));
	SetEndDirection(Points, NewEnd, Away);
	return EZoneRoadProblem::None;
}

/** @return true if something lies where a road gets wider. */
bool FZoneRoadPlanner::IsWideningBlocked(const FZoneRoadPlan& Plan, const FZoneRoadId Junction, FVector& OutPlace) const
{
	using namespace UE::ZoneGraphRegions;
	const TArray<FZoneRoadJunctionEntry>& Entries = Plan.After.FindRoad(Junction)->Entries;
	double Width = 0.0;
	FZoneRoadPath Piece;
	Piece.Positions = {Entries[0].Position, Entries[1].Position};
	Piece.Distances = {0.0, FVector::Dist(Entries[0].Position, Entries[1].Position)};
	Piece.Bounds = FBox(Piece.Positions);
	for (const FZoneRoadJunctionEntry& Entry : Entries)
	{
		Width = FMath::Max(Width, GetWidth(Plan.After, Entry.Profile));
	}
	for (const TPair<FZoneRoadId, FZoneRoad>& Road : Plan.After.GetRoads())
	{
		if (Road.Key == Junction || Entries.ContainsByPredicate([&Road](const FZoneRoadJunctionEntry& Entry) { return Entry.Road.Road == Road.Key; }))
		{
			continue;
		}
		if (Road.Value.Type == EZoneRoadType::Junction)
		{
			OutPlace = Piece.Positions[0];
			if (IsThroughJunction(Road.Value, Piece, Width))
			{
				return true;
			}
			continue;
		}
		const FZoneRoadPath Path(Road.Value.Points);
		if (FindOverlapOf({&Piece, Width * 0.5}, {&Path, GetWidth(Plan.After, Road.Value.Profile) * 0.5}, false, Options, OutPlace))
		{
			return true;
		}
	}
	return false;
}

EZoneRoadProblem FZoneRoadPlanner::AlignEnd(TArray<FZoneRoadPoint>& Points, const EZoneRoadEnd NewEnd, const FZoneRoadConnection& Connection) const
{
	using namespace UE::ZoneGraphRegions;
	FVector Outward;
	FVector Up;
	const FZoneRoad* Road = Local.FindRoad(Connection.Road);
	if (Connection.Type == EZoneRoadConnectionType::Continue)
	{
		Outward = -GetOutward(*Road, Connection.End);
		Up = Road->GetEndPoint(Connection.End).Up;
	}
	else if (Connection.Type == EZoneRoadConnectionType::Opening)
	{
		const FZoneRoadJunctionEntry* Entry = Road->Entries.FindByPredicate([&Connection](const FZoneRoadJunctionEntry& Other) { return Other.Id == Connection.Entry; });
		Outward = Entry->Forward;
		Up = Entry->Up;
	}
	else
	{
		return EZoneRoadProblem::None;
	}
	if (GetAngle(GetOutward(Points, NewEnd), Outward) > Options.MaxBend)
	{
		return EZoneRoadProblem::TurnTooSharp;
	}
	GetEnd(Points, NewEnd).Up = Up;
	SetEndDirection(Points, NewEnd, -Outward);
	return EZoneRoadProblem::None;
}

int32 FZoneRoadPlanner::FindOrAddPart(const FZoneRoadId Id, TArray<FPart>& Parts) const
{
	int32 Index = Parts.IndexOfByPredicate([Id](const FPart& Part) { return Part.Road == Id; });
	if (Index == INDEX_NONE)
	{
		Index = Parts.AddDefaulted();
		Parts[Index].Road = Id;
		Parts[Index].Path = &*Paths.FindChecked(Id);
		Parts[Index].Width = UE::ZoneGraphRegions::GetWidth(Local, Local.FindRoad(Id)->Profile);
	}
	return Index;
}

bool FZoneRoadPlanner::IsThroughJunction(const FZoneRoad& Junction, const FZoneRoadPath& Path, const double Width) const
{
	using namespace UE::ZoneGraphRegions;
	if (Junction.Entries.Num() < 2)
	{
		return false;
	}
	// Along its arms: junctions of roads that meet at a sharp angle are long, with free space between the arms
	const FVector Center = GetCenter(Junction);
	for (const FZoneRoadJunctionEntry& Entry : Junction.Entries)
	{
		FZoneRoadPath Arm;
		Arm.Positions = {Center, Entry.Position};
		Arm.Distances = {0.0, FVector::Dist(Center, Entry.Position)};
		Arm.Bounds = FBox(Arm.Positions);
		if (Arm.GetLength() < UE_KINDA_SMALL_NUMBER)
		{
			continue;
		}
		bool bThrough = false;
		ForEachCrossing(Path, Arm, [&](const int32 Index, const double Time, int32, double, double)
		{
			bThrough |= FMath::Abs(FMath::Lerp(Path.Positions[Index].Z, Path.Positions[Index + 1].Z, Time) - Center.Z) < Options.ClearHeight;
		});
		FVector Place;
		if (bThrough || FindOverlapOf({&Path, Width * 0.5}, {&Arm, GetWidth(Local, Entry.Profile) * 0.5}, false, Options, Place))
		{
			return true;
		}
	}
	return false;
}

EZoneRoadProblem FZoneRoadPlanner::CheckAngles(const FNode& Node) const
{
	using namespace UE::ZoneGraphRegions;
	const double MinAngle = FMath::Clamp(90.0 - Options.MaxSkew, MinMeetingAngle, 90.0);
	TArray<FVector> Others;
	for (const FZoneRoadArm& Arm : Node.Arms)
	{
		if (!Arm.bNew)
		{
			Others.Add(Arm.Direction);
		}
	}
	if (const FZoneRoad* Junction = Local.FindRoad(Node.Junction))
	{
		for (const FZoneRoadJunctionEntry& Entry : Junction->Entries)
		{
			if (!Local.IsOpeningFree(Node.Junction, Entry))
			{
				Others.Add(-Entry.Forward);
			}
		}
	}
	for (const FZoneRoadArm& Arm : Node.Arms)
	{
		for (const FVector& Other : Others)
		{
			const double Angle = GetAngle(Arm.Direction, Other);
			if (Arm.bNew && Angle < MinAngle)
			{
				return Angle < MinMeetingAngle ? EZoneRoadProblem::AngleTooSmall : EZoneRoadProblem::NotSquare;
			}

			// Straight on from a single road its lanes go on one by one. A junction would mix them.
			if (Arm.bNew && !Node.Junction.IsValid() && Others.Num() == 1 && Angle > 180.0 - MinAngle)
			{
				return EZoneRoadProblem::NotSquare;
			}
		}
	}
	return EZoneRoadProblem::None;
}

EZoneRoadProblem FZoneRoadPlanner::AddEndNode(const FZoneRoadConnection& Connection, const EZoneRoadEnd NewEnd, TArray<FPart>& Parts, TArray<FNode>& Nodes) const
{
	using namespace UE::ZoneGraphRegions;
	if (Connection.Type != EZoneRoadConnectionType::Junction && Connection.Type != EZoneRoadConnectionType::RoadEnd && Connection.Type != EZoneRoadConnectionType::RoadMiddle)
	{
		return EZoneRoadProblem::None;
	}
	const FZoneRoadPath& NewPath = *Parts[0].Path;
	const bool bStart = NewEnd == EZoneRoadEnd::Start;
	const FVector Away = bStart ? NewPath.GetDirection(0.0) : -NewPath.GetDirection(NewPath.GetLength());
	const int32 NodeIndex = Nodes.AddDefaulted();
	FNode& Node = Nodes[NodeIndex];
	Node.Position = bStart ? NewPath.Positions[0] : NewPath.Positions.Last();
	if (Connection.Type == EZoneRoadConnectionType::Junction)
	{
		Node.Junction = Connection.Road;
		for (const FZoneRoadJunctionEntry& Entry : Local.FindRoad(Connection.Road)->Entries)
		{
			if (!Local.IsOpeningFree(Connection.Road, Entry) && GetAngle(-Entry.Forward, Away) < MinMeetingAngle)
			{
				return EZoneRoadProblem::AngleTooSmall;
			}
		}
	}
	else if (Connection.Type == EZoneRoadConnectionType::RoadEnd)
	{
		// Everything that meets here has to come into the junction
		for (const FZoneRoadEndRef& End : Local.FindLooseEnds(Node.Position))
		{
			FPart& Part = Parts[FindOrAddPart(End.Road, Parts)];
			int32& PartNode = End.End == EZoneRoadEnd::Start ? Part.StartNode : Part.EndNode;
			if (PartNode != INDEX_NONE)
			{
				return EZoneRoadProblem::TooShort; // both ends of the new road at one place
			}
			PartNode = NodeIndex;
			Node.Arms.Add({-GetOutward(*Local.FindRoad(End.Road), End.End), Part.Width});
		}
	}
	else
	{
		FPart& Part = Parts[FindOrAddPart(Connection.Road, Parts)];
		const FVector Direction = Part.Path->GetDirection(Connection.Along);
		Part.Cuts.Emplace(Connection.Along, NodeIndex);
		Node.Arms.Add({Direction, Part.Width});
		Node.Arms.Add({-Direction, Part.Width});
	}
	Node.Arms.Add({Away, Parts[0].Width, true});
	(bStart ? Parts[0].StartNode : Parts[0].EndNode) = NodeIndex;
	return EZoneRoadProblem::None;
}

EZoneRoadProblem FZoneRoadPlanner::AddCrossings(const FZoneRoadConnection& Start, const FZoneRoadConnection& End, TArray<FPart>& Parts, TArray<FNode>& Nodes, FVector& OutPlace) const
{
	using namespace UE::ZoneGraphRegions;
	const FZoneRoadPath& NewPath = *Parts[0].Path;
	const double NewWidth = Parts[0].Width;

	// Whether a crossing this far from an end of the new road is where that end is connected anyway, or a loose end that comes too close to a road
	const auto IsCoveredByEnd = [&](const FZoneRoadConnection& Connection, const int32 NodeIndex, const FZoneRoadId Road, const double Distance, const double Room)
	{
		if (Connection.Type == EZoneRoadConnectionType::None)
		{
			return Distance < Room;
		}
		if (NodeIndex == INDEX_NONE)
		{
			return Connection.Road == Road && Distance < 100.0; // the roads touch
		}
		if (Nodes[NodeIndex].Junction.IsValid() || Distance > FMath::Max(Nodes[NodeIndex].Setback, Room))
		{
			return false;
		}
		const FPart* Part = Parts.FindByPredicate([Road](const FPart& Other) { return Other.Road == Road; });
		return Part && (Part->StartNode == NodeIndex || Part->EndNode == NodeIndex
			|| Part->Cuts.ContainsByPredicate([NodeIndex](const TPair<double, int32>& Cut) { return Cut.Value == NodeIndex; }));
	};

	for (const FZoneRoadId Id : Ids)
	{
		const FZoneRoad& Road = *Local.FindRoad(Id);
		if (Road.Type == EZoneRoadType::Junction)
		{
			if (Id != Start.Road && Id != End.Road && IsThroughJunction(Road, NewPath, NewWidth))
			{
				OutPlace = GetCenter(Road);
				return EZoneRoadProblem::ThroughJunction;
			}
			continue;
		}

		const FZoneRoadPath& Path = *Paths.FindChecked(Id);
		const double Width = GetWidth(Local, Road.Profile);
		double LastAlong = -UE_DOUBLE_BIG_NUMBER;
		ForEachCrossing(NewPath, Path, [&](const int32 Index, const double Time, const int32 OtherIndex, const double OtherTime, const double Sine)
		{
			const FVector Position = FMath::Lerp(NewPath.Positions[Index], NewPath.Positions[Index + 1], Time);
			if (FMath::Abs(Position.Z - FMath::Lerp(Path.Positions[OtherIndex].Z, Path.Positions[OtherIndex + 1].Z, OtherTime)) >= Options.ClearHeight)
			{
				return;
			}
			const double Along = FMath::Lerp(NewPath.Distances[Index], NewPath.Distances[Index + 1], Time);
			if (FMath::Abs(Along - LastAlong) < 10.0)
			{
				return; // the point between two chords belongs to both
			}
			const double Room = Width * 0.5 / FMath::Max(0.3, Sine) + NewWidth * 0.5 + Options.MinPieceLength;
			if (IsCoveredByEnd(Start, Parts[0].StartNode, Id, Along, Room) || IsCoveredByEnd(End, Parts[0].EndNode, Id, NewPath.GetLength() - Along, Room))
			{
				return;
			}
			LastAlong = Along;
			FPart* Part = Parts.FindByPredicate([Id](const FPart& Other) { return Other.Road == Id; });
			if (!Part)
			{
				Part = &Parts.AddDefaulted_GetRef();
				Part->Road = Id;
				Part->Path = &Path;
				Part->Width = Width;
			}
			const int32 NodeIndex = Nodes.AddDefaulted();
			FNode& Node = Nodes[NodeIndex];
			Node.Position = Position;
			Node.bCrossing = true;
			Part->Cuts.Emplace(FMath::Lerp(Path.Distances[OtherIndex], Path.Distances[OtherIndex + 1], OtherTime), NodeIndex);
			Parts[0].Cuts.Emplace(Along, NodeIndex);
			const FVector Direction = NewPath.GetDirection(Along);
			const FVector OtherDirection = (Path.Positions[OtherIndex + 1] - Path.Positions[OtherIndex]).GetSafeNormal();
			Node.Arms = {{Direction, NewWidth, true}, {-Direction, NewWidth, true}, {OtherDirection, Width}, {-OtherDirection, Width}};
		});
	}
	return EZoneRoadProblem::None;
}

bool FZoneRoadPlanner::UpdateSetback(FNode& Node, const double CornerRadius) const
{
	using namespace UE::ZoneGraphRegions;
	Node.Setback = 0.0;
	if (Node.Junction.IsValid())
	{
		const FZoneRoad& Junction = *Local.FindRoad(Node.Junction);
		const FVector Center = GetCenter(Junction);
		Node.Setback = Node.Arms[0].Width * 0.5;
		for (const FZoneRoadJunctionEntry& Entry : Junction.Entries)
		{
			Node.Setback = FMath::Max(Node.Setback, FVector::Dist(Entry.Position, Center));
			if (!Local.IsOpeningFree(Node.Junction, Entry))
			{
				// Further out beside a road that comes in at a small angle
				const double Angle = GetAngle(Node.Arms[0].Direction, -Entry.Forward);
				Node.Setback = FMath::Max<double>(Node.Setback, FZoneRoadNetwork::GetSetback(Node.Arms[0].Width, GetWidth(Local, Entry.Profile), Angle, CornerRadius));
			}
		}
		return true;
	}
	for (int32 A = 0; A < Node.Arms.Num(); ++A)
	{
		Node.Setback = FMath::Max(Node.Setback, Node.Arms[A].Width * 0.5);
		for (int32 B = 0; B < Node.Arms.Num(); ++B)
		{
			if (A == B)
			{
				continue;
			}
			const double Angle = GetAngle(Node.Arms[A].Direction, Node.Arms[B].Direction);
			if (Angle < MinMeetingAngle)
			{
				return false;
			}
			Node.Setback = FMath::Max<double>(Node.Setback, FZoneRoadNetwork::GetSetback(Node.Arms[A].Width, Node.Arms[B].Width, Angle, CornerRadius));
		}
	}
	return true;
}

EZoneRoadProblem FZoneRoadPlanner::Cut(FZoneRoadNetwork& After, FPart& Part, TArray<FNode>& Nodes, FVector& OutPlace) const
{
	using namespace UE::ZoneGraphRegions;
	const bool bNewRoad = !Local.FindRoad(Part.Road);
	const EZoneRoadProblem TooShort = !bNewRoad ? EZoneRoadProblem::OtherTooShort : Part.Cuts.IsEmpty() ? EZoneRoadProblem::TooShort : EZoneRoadProblem::CrossingsTooClose;
	Part.Cuts.Sort([](const TPair<double, int32>& A, const TPair<double, int32>& B) { return A.Key < B.Key; });
	Part.Pieces = {Part.Road};
	double Passed = 0.0;
	for (const TPair<double, int32>& CutPlace : Part.Cuts)
	{
		FNode& Node = Nodes[CutPlace.Value];
		OutPlace = Node.Position;

		// Measured again after each cut: the curve that was cut has other times now
		const FZoneRoadPath Path(After.FindRoad(Part.Pieces.Last())->Points);
		const double Along = CutPlace.Key - Passed;
		if (Along - Node.Setback < Options.MinPieceLength || Path.GetLength() - Along - Node.Setback < Options.MinPieceLength)
		{
			return TooShort;
		}
		int32 Segment;
		float Time;
		Path.FindCurve(Along, Segment, Time);
		const FZoneRoadId Second = After.SplitRoad(Part.Pieces.Last(), Segment, Time, static_cast<float>(Node.Setback));
		if (!Second.IsValid())
		{
			return TooShort;
		}
		Node.Ends.Emplace(Part.Pieces.Last(), EZoneRoadEnd::End);
		Node.Ends.Emplace(Second, EZoneRoadEnd::Start);
		Part.Pieces.Add(Second);
		Passed = CutPlace.Key + Node.Setback;
	}
	for (const EZoneRoadEnd End : {EZoneRoadEnd::Start, EZoneRoadEnd::End})
	{
		const bool bStart = End == EZoneRoadEnd::Start;
		const int32 NodeIndex = bStart ? Part.StartNode : Part.EndNode;
		if (NodeIndex == INDEX_NONE)
		{
			continue;
		}
		FNode& Node = Nodes[NodeIndex];
		OutPlace = Node.Position;
		const FZoneRoadId Piece = bStart ? Part.Pieces[0] : Part.Pieces.Last();
		TArray<FZoneRoadPoint> Points = After.FindRoad(Piece)->Points;
		GetEnd(Points, End).Position = Node.Position; // several loose ends are only near each other
		if (!Trim(Points, Node.Setback, End) || GetCurveLength(Points) < Options.MinPieceLength || !After.SetRoadPoints(Piece, Points))
		{
			return TooShort;
		}
		Node.Ends.Emplace(Piece, End);
	}
	return EZoneRoadProblem::None;
}

FZoneRoadPlan FZoneRoadPlanner::MakePlan(const FZoneRoadDrawing& Drawing) const
{
	if (Drawing.End.Type == EZoneRoadConnectionType::AddLane)
	{
		return MakeLanePlan(Drawing);
	}
	return MakePlan(Drawing, Options.bConnectCrossings, true);
}

FZoneRoadPlan FZoneRoadPlanner::MakePlan(const FZoneRoadDrawing& Drawing, const bool bConnectCrossings, const bool bCheckOverlaps) const
{
	using namespace UE::ZoneGraphRegions;
	FZoneRoadPlan Plan;
	const auto Fail = [&Plan](const EZoneRoadProblem Problem, const FVector& Position)
	{
		Plan.Problem = Problem;
		Plan.ProblemPosition = Position;
		return Plan;
	};
	TArray<FZoneRoadPoint> Points = Drawing.Points;
	if (!IsValidCurve(Points) || GetCurveLength(Points) < Options.MinPieceLength)
	{
		return Fail(EZoneRoadProblem::TooShort, Points.IsEmpty() ? FVector::ZeroVector : Points.Last().Position);
	}

	const FZoneRoadConnection Connections[] = {ResolveJunction(Drawing.Start, Drawing, EZoneRoadEnd::Start), ResolveJunction(Drawing.End, Drawing, EZoneRoadEnd::End)};
	FZoneRoadDrawing Lanes;
	Lanes.Profile = Drawing.Profile;
	Lanes.bKeepLanes = Drawing.bKeepLanes;
	FVector2D ExtraWidths[2] = {FVector2D::ZeroVector, FVector2D::ZeroVector};
	for (const EZoneRoadEnd End : {EZoneRoadEnd::Start, EZoneRoadEnd::End})
	{
		FVector Place = GetEnd(Points, End).Position;
		const FZoneRoadConnection& Connection = Connections[static_cast<int32>(End)];
		if (!GetPlace(Connection, Place))
		{
			return Fail(EZoneRoadProblem::Gone, Connection.Position);
		}
		if (Connection.Type == EZoneRoadConnectionType::Continue || Connection.Type == EZoneRoadConnectionType::Opening)
		{
			if (!CanInherit(Connection, End, Lanes.Profile, Lanes.bKeepLanes))
			{
				return Fail(EZoneRoadProblem::LanesDoNotFit, Place);
			}
			GetFittedLanes(Connection, End, Lanes.Profile, ExtraWidths[static_cast<int32>(End)]);
			InheritLanes(Lanes, Connection, End);
		}
		MoveEnd(Points, End, Place);
	}
	if (!IsValidCurve(Points) || GetCurveLength(Points) < Options.MinPieceLength)
	{
		return Fail(EZoneRoadProblem::TooShort, Points.Last().Position);
	}

	// An opening and the end of a road to continue only bend the new road. Everything else makes or changes a junction.
	for (const EZoneRoadEnd End : {EZoneRoadEnd::Start, EZoneRoadEnd::End})
	{
		const EZoneRoadProblem Problem = AlignEnd(Points, End, Connections[static_cast<int32>(End)]);
		if (Problem != EZoneRoadProblem::None)
		{
			return Fail(Problem, GetEnd(Points, End).Position);
		}
	}
	for (const EZoneRoadEnd End : {EZoneRoadEnd::Start, EZoneRoadEnd::End})
	{
		const FVector2D& ExtraWidth = ExtraWidths[static_cast<int32>(End)];
		const EZoneRoadProblem Problem = ExtraWidth.IsZero() ? EZoneRoadProblem::None : MakeRoomToWiden(Points, End, Connections[static_cast<int32>(End)], ExtraWidth);
		if (Problem != EZoneRoadProblem::None)
		{
			return Fail(Problem, GetEnd(Points, End).Position);
		}
	}
	if (IsSamePlace(Connections[0], Connections[1]) || !IsValidCurve(Points) || GetCurveLength(Points) < Options.MinPieceLength)
	{
		return Fail(EZoneRoadProblem::TooShort, Points.Last().Position); // measured again: the ends have moved and turned
	}
	const FZoneRoadPath NewPath(Points);
	TArray<FPart> Parts;
	TArray<FNode> Nodes;
	Parts.AddDefaulted();
	Parts[0].Path = &NewPath;
	Parts[0].Width = GetWidth(Local, Lanes.Profile);
	for (const EZoneRoadEnd End : {EZoneRoadEnd::Start, EZoneRoadEnd::End})
	{
		const EZoneRoadProblem Problem = AddEndNode(Connections[static_cast<int32>(End)], End, Parts, Nodes);
		if (Problem != EZoneRoadProblem::None)
		{
			return Fail(Problem, GetEnd(Points, End).Position);
		}
	}
	const auto UpdateSetbacks = [&](const double CornerRadius)
	{
		for (FNode& Node : Nodes)
		{
			if (!UpdateSetback(Node, CornerRadius))
			{
				Fail(EZoneRoadProblem::AngleTooSmall, Node.Position);
				return false;
			}
		}
		return true;
	};
	if (bConnectCrossings)
	{
		FVector Place;
		if (!UpdateSetbacks(0.0))
		{
			return Plan;
		}
		const EZoneRoadProblem Problem = AddCrossings(Connections[0], Connections[1], Parts, Nodes, Place);
		if (Problem != EZoneRoadProblem::None)
		{
			return Fail(Problem, Place);
		}
	}
	for (const FNode& Node : Nodes)
	{
		const EZoneRoadProblem Problem = CheckAngles(Node);
		if (Problem != EZoneRoadProblem::None)
		{
			return Fail(Problem, Node.Position);
		}
	}

	// First with the corners that were asked for, then with smaller ones
	for (const double Scale : {1.0, 0.5, 0.0})
	{
		if (!UpdateSetbacks(Options.CornerRadius * Scale))
		{
			return Plan;
		}
		for (FNode& Node : Nodes)
		{
			Node.Ends.Reset();
		}
		Plan.After = Local;
		Parts[0].Road = Plan.After.CreateRoad(Lanes.Profile, Points, Drawing.Tags);
		Fail(EZoneRoadProblem::None, FVector::ZeroVector);
		for (FPart& Part : Parts)
		{
			FVector Place;
			const EZoneRoadProblem Problem = Cut(Plan.After, Part, Nodes, Place);
			if (Problem != EZoneRoadProblem::None)
			{
				Fail(Problem, Place);
				break;
			}
		}
		if (Plan.IsPossible())
		{
			break;
		}
	}
	if (!Plan.IsPossible())
	{
		return Plan;
	}

	Plan.NewRoads = Parts[0].Pieces;
	for (const FNode& Node : Nodes)
	{
		const FZoneRoad* Junction = Local.FindRoad(Node.Junction);
		for (const FZoneRoadEndRef& End : Node.Ends)
		{
			if (!Plan.NewRoads.Contains(End.Road))
			{
				continue;
			}
			// With the directions after cutting: curves have turned on by then
			const FVector Outward = GetOutward(*Plan.After.FindRoad(End.Road), End.End);
			bool bCanTurn = Node.Ends.ContainsByPredicate([&](const FZoneRoadEndRef& Other)
				{ return !(Other == End) && CanTurn(Outward, GetOutward(*Plan.After.FindRoad(Other.Road), Other.End)); });
			int32 NumUsed = 0;
			for (const FZoneRoadJunctionEntry& Entry : Junction ? Junction->Entries : TArray<FZoneRoadJunctionEntry>())
			{
				if (!Local.IsOpeningFree(Node.Junction, Entry))
				{
					++NumUsed;
					bCanTurn |= CanTurn(Outward, Entry.Forward);
				}
			}
			if (!bCanTurn && !(Junction && NumUsed == 0))
			{
				return Fail(EZoneRoadProblem::TurnTooSharp, Node.Position);
			}
		}
	}

	for (const FNode& Node : Nodes)
	{
		Plan.NumCrossings += Node.bCrossing ? 1 : 0;
		if (!Node.Junction.IsValid())
		{
			Plan.Junctions.Add(Plan.After.CreateJunction(Node.Ends, Options.JunctionTags, Options.Routing));
			continue;
		}
		Plan.After.BindOpenings(Node.Junction);
		TArray<FZoneRoadEndRef> Ends;
		for (const FZoneRoadJunctionEntry& Entry : Plan.After.FindRoad(Node.Junction)->Entries)
		{
			if (Entry.Road.Road.IsValid())
			{
				Ends.Add(Entry.Road);
			}
		}
		Ends.Append(Node.Ends);
		Plan.After.SetJunctionEnds(Node.Junction, Ends);
		Plan.Junctions.Add(Node.Junction);
	}
	for (const EZoneRoadEnd End : {EZoneRoadEnd::Start, EZoneRoadEnd::End})
	{
		const FZoneRoadConnection& Connection = Connections[static_cast<int32>(End)];
		if (Connection.Type == EZoneRoadConnectionType::Opening)
		{
			if (!Plan.After.UseOpening(Connection.Road, Connection.Entry, FZoneRoadEndRef(End == EZoneRoadEnd::Start ? Plan.NewRoads[0] : Plan.NewRoads.Last(), End)))
			{
				return Fail(EZoneRoadProblem::Gone, Connection.Position); // both ends into one opening
			}
			Plan.After.BindOpenings(Connection.Road);
			Plan.Junctions.AddUnique(Connection.Road);
		}
		if (!ExtraWidths[static_cast<int32>(End)].IsZero())
		{
			// The new road may have cut the other one somewhere else
			const FPart* Part = Parts.FindByPredicate([&Connection](const FPart& Other) { return Other.Road == Connection.Road; });
			const FZoneRoadId Other = Part && Connection.End == EZoneRoadEnd::End ? Part->Pieces.Last() : Connection.Road;
			const FZoneRoadEndRef NewEnd(End == EZoneRoadEnd::Start ? Plan.NewRoads[0] : Plan.NewRoads.Last(), End);
			const FZoneRoadId Widening = Plan.After.CreateJunction({FZoneRoadEndRef(Other, Connection.End), NewEnd}, Options.JunctionTags, Options.Routing);
			if (Plan.After.FindRoad(Widening)->Entries.Num() != 2)
			{
				return Fail(EZoneRoadProblem::LanesDoNotFit, Connection.Position);
			}
			Plan.Junctions.Add(Widening);
			FVector Blocked;
			if (bCheckOverlaps && IsWideningBlocked(Plan, Widening, Blocked))
			{
				return Fail(EZoneRoadProblem::Overlap, Blocked);
			}
		}
	}
	Plan.bStartConnected = Connections[0].Type != EZoneRoadConnectionType::None;
	Plan.bEndConnected = Connections[1].Type != EZoneRoadConnectionType::None;

	FVector Place;
	if (bCheckOverlaps && FindOverlap(Plan.After, Plan.NewRoads, !bConnectCrossings, Place))
	{
		return Fail(EZoneRoadProblem::Overlap, Place);
	}
	Plan.Before = Local;
	return Plan;
}

FZoneRoadPlan FZoneRoadPlanner::MakeBestPlan(FZoneRoadDrawing Drawing) const
{
	const auto FindBest = [](TConstArrayView<FZoneRoadConnection> Found)
	{
		const FZoneRoadConnection* Best = Found.FindByPredicate([](const FZoneRoadConnection& Connection)
			{ return Connection.Problem == EZoneRoadProblem::None && Connection.Type != EZoneRoadConnectionType::None && Connection.Type != EZoneRoadConnectionType::AddLane; });
		return Best ? *Best : FZoneRoadConnection();
	};
	const FZoneRoadConnection Start = FindBest(FindConnections(Drawing, EZoneRoadEnd::Start));
	const FZoneRoadConnection End = FindBest(FindConnections(Drawing, EZoneRoadEnd::End));

	// With the lanes the road has if its start is connected
	FZoneRoadDrawing Inherited = Drawing;
	InheritLanes(Inherited, Start, EZoneRoadEnd::Start);
	const FZoneRoadConnection EndAfterStart = Inherited.bKeepLanes != Drawing.bKeepLanes ? FindBest(FindConnections(Inherited, EZoneRoadEnd::End)) : End;
	const FZoneRoadConnection Loose;
	FZoneRoadPlan First;
	bool bFirst = true;
	for (const TPair<FZoneRoadConnection, FZoneRoadConnection>& Pair : {MakeTuple(Start, EndAfterStart), MakeTuple(Loose, End), MakeTuple(Start, Loose), MakeTuple(Loose, Loose)})
	{
		Drawing.Start = Pair.Key;
		Drawing.End = Pair.Value;
		FZoneRoadPlan Plan = MakePlan(Drawing);
		if (Plan.IsPossible())
		{
			BuildPreview(Plan);
		}
		if (Plan.IsPossible())
		{
			return Plan;
		}
		if (bFirst)
		{
			First = MoveTemp(Plan);
			bFirst = false;
		}
	}
	return First;
}

FZoneRoadId FZoneRoadNetwork::CreateConnectedRoad(const FZoneLaneProfileRef& Profile, TConstArrayView<FZoneRoadPoint> Points, const FZoneGraphTagMask Tags,
	const FZoneRoadConnectOptions& Options, bool& bOutStartConnected, bool& bOutEndConnected)
{
	FZoneRoadDrawing Drawing;
	Drawing.Points = Points;
	Drawing.Profile = Profile;
	Drawing.Tags = Tags;
	TArray<FVector> Places;
	for (const FZoneRoadPoint& Point : Points)
	{
		Places.Add(Point.Position);
	}
	const FZoneRoadPlan Plan = FZoneRoadPlanner(*this, Places, Options).MakeBestPlan(Drawing);
	const bool bBuilt = Plan.IsPossible() && ApplyChanges(Plan.Before, Plan.After);
	bOutStartConnected = bBuilt && Plan.bStartConnected;
	bOutEndConnected = bBuilt && Plan.bEndConnected;
	return bBuilt ? Plan.NewRoads[0] : FZoneRoadId();
}

// Overlap

bool FZoneRoadPlanner::FindOverlap(const FZoneRoadNetwork& After, TConstArrayView<FZoneRoadId> NewRoads, const bool bPassesOver, FVector& OutPlace) const
{
	using namespace UE::ZoneGraphRegions;
	TMap<FZoneRoadId, TSharedRef<const FZoneRoadPath>> AfterPaths;
	for (const TPair<FZoneRoadId, FZoneRoad>& Road : After.GetRoads())
	{
		if (Road.Value.Type == EZoneRoadType::Road)
		{
			const FZoneRoad* Old = Local.FindRoad(Road.Key);
			AfterPaths.Add(Road.Key, Old && Old->Points == Road.Value.Points ? Paths.FindChecked(Road.Key) : MakeShared<const FZoneRoadPath>(Road.Value.Points));
		}
	}
	for (int32 Index = 0; Index < NewRoads.Num(); ++Index)
	{
		const FBand Band{&*AfterPaths.FindChecked(NewRoads[Index]), GetWidth(After, After.FindRoad(NewRoads[Index])->Profile) * 0.5};
		if (HasPointInside(Band, Band, {}, Options, OutPlace))
		{
			return true;
		}
		for (const TPair<FZoneRoadId, TSharedRef<const FZoneRoadPath>>& Other : AfterPaths)
		{
			const int32 OtherIndex = NewRoads.Find(Other.Key);
			if (OtherIndex != INDEX_NONE && OtherIndex <= Index)
			{
				continue;
			}
			if (FindOverlapOf(Band, {&*Other.Value, GetWidth(After, After.FindRoad(Other.Key)->Profile) * 0.5}, bPassesOver && OtherIndex == INDEX_NONE, Options, OutPlace))
			{
				return true;
			}
		}
	}
	return false;
}

bool FZoneRoadPlanner::IsOnRoad(const FZoneRoadDrawing& Drawing, const EZoneRoadEnd NewEnd) const
{
	using namespace UE::ZoneGraphRegions;
	const FZoneRoadPath Path(Drawing.Points);
	const double HalfWidth = GetWidth(Local, Drawing.Profile) * 0.5;
	for (const double Distance : {0.0, 100.0})
	{
		const double Along = NewEnd == EZoneRoadEnd::Start ? Distance : Path.GetLength() - Distance;
		const FVector Center = Path.GetPosition(Along);
		const FVector Right = GetRight(Path.GetDirection(Along)) * HalfWidth;
		for (const double Side : {-1.0, -0.5, 0.0, 0.5, 1.0})
		{
			for (const TPair<FZoneRoadId, TSharedRef<const FZoneRoadPath>>& Road : Paths)
			{
				if (IsInside({&*Road.Value, GetWidth(Local, Local.FindRoad(Road.Key)->Profile) * 0.5}, Center + Right * Side, Options))
				{
					return true;
				}
			}
		}
	}
	return false;
}

// Removal and preview

void FZoneRoadPlanner::BuildLanes(FZoneRoadNetwork Network, TFunctionRef<void(const FZoneGraphStorage&, const FZoneGraphRegionTable&)> Function)
{
	Network.TakeChanges();
	Network.MarkAllChanged();
	FZoneGraphRegionBuildInput Input = FZoneGraphRegionBuildInput::Take(Network);
	Input.RegionSize = 0.0;
	FZoneGraphRegionBuilder Builder;
	const FZoneGraphRegionBuildResult Result = Builder.Build(Input);
	for (const FZoneGraphBuiltRegion& Region : Result.Regions)
	{
		Function(Region.Storage, Region.Table);
	}
}

static void AddPreviewLanes(FZoneRoadNetwork Network, TConstArrayView<FZoneRoadId> Shown, TConstArrayView<FZoneRoadId> Highlighted, TArray<FZoneRoadPreviewLane>& OutLanes,
	TFunctionRef<void(const FZoneGraphStorage&, const FZoneGraphRegionTable&)> Check, const int32 OnlyLane = INDEX_NONE)
{
	FZoneRoadPlanner::BuildLanes(MoveTemp(Network), [&](const FZoneGraphStorage& Storage, const FZoneGraphRegionTable& Table)
	{
		for (int32 Index = 0; Index < Table.LaneKeys.Num(); ++Index)
		{
			const FZoneRoadId Road = Table.LaneKeys[Index].Road;
			if (!Shown.Contains(Road) || (OnlyLane != INDEX_NONE && Table.LaneKeys[Index].Lane != OnlyLane))
			{
				continue;
			}
			const FZoneLaneData& Lane = Storage.Lanes[Index];
			FZoneRoadPreviewLane& Preview = OutLanes.AddDefaulted_GetRef();
			Preview.Road = Road;
			Preview.Width = Lane.Width;
			Preview.bHighlight = Highlighted.Contains(Road);
			Preview.Points.Append(&Storage.LanePoints[Lane.PointsBegin], Lane.PointsEnd - Lane.PointsBegin);
			Preview.Ups.Append(&Storage.LaneUpVectors[Lane.PointsBegin], Lane.PointsEnd - Lane.PointsBegin);
		}
		Check(Storage, Table);
	});
}

void FZoneRoadPlanner::ShowAlone(const FZoneRoad& Road, const int32 OnlyLane, TArray<FZoneRoadPreviewLane>& OutLanes) const
{
	FZoneRoadNetwork Alone = Local.CopyRoads({}); // no roads, but the lanes of widened ones
	const FZoneRoadId Shown = Alone.AddRoad(Road);
	AddPreviewLanes(MoveTemp(Alone), {Shown}, {Shown}, OutLanes, [](const FZoneGraphStorage&, const FZoneGraphRegionTable&) {}, OnlyLane);
}

void FZoneRoadPlanner::BuildPreview(FZoneRoadPlan& Plan)
{
	if (!Plan.IsPossible() || Plan.NewRoads.IsEmpty())
	{
		return;
	}
	Plan.Preview.Reset();
	FZoneRoadNetwork Edited = Plan.After;
	const TArray<FZoneRoadId> Changed = Edited.TakeChanges();
	TArray<FZoneRoadId> Highlighted = Plan.NewRoads;
	Highlighted.Append(Plan.Junctions);

	// What changes, the roads it belongs together with and those that go on at its ends
	TSet<FZoneRoadId> Shown(Changed);
	const double SnapDistance = GetDefault<UZoneGraphSettings>()->GetBuildSettings().ConnectionSnapDistance;
	for (const FZoneRoadId Id : Plan.NewRoads)
	{
		for (const EZoneRoadEnd End : {EZoneRoadEnd::Start, EZoneRoadEnd::End})
		{
			const FVector Position = Edited.FindRoad(Id)->GetEndPoint(End).Position;
			for (const TPair<FZoneRoadId, FZoneRoad>& Road : Edited.GetRoads())
			{
				// Roads that go on in some of the lanes have their middle elsewhere
				const double Reach = SnapDistance + (UE::ZoneGraphRegions::GetWidth(Edited, Road.Value.Profile) + UE::ZoneGraphRegions::GetWidth(Edited, Edited.FindRoad(Id)->Profile)) * 0.5;
				if (Road.Value.Type == EZoneRoadType::Road && (FVector::Dist(Road.Value.Points[0].Position, Position) <= Reach
					|| FVector::Dist(Road.Value.Points.Last().Position, Position) <= Reach))
				{
					Shown.Add(Road.Key);
				}
			}
		}
	}

	TSet<FZoneRoadEndRef> Linked;
	AddPreviewLanes(Edited.CopyRoads(MoveTemp(Shown)), Changed, Highlighted, Plan.Preview, [&](const FZoneGraphStorage& Storage, const FZoneGraphRegionTable& Table)
	{
		for (int32 Index = 0; Index < Table.LaneKeys.Num(); ++Index)
		{
			const FZoneLaneKey& Key = Table.LaneKeys[Index];
			if (!Plan.NewRoads.Contains(Key.Road))
			{
				continue;
			}
			for (int32 Link = Storage.Lanes[Index].LinksBegin; Link < Storage.Lanes[Index].LinksEnd; ++Link)
			{
				const FZoneLaneLinkData& Data = Storage.LaneLinks[Link];
				if (Table.LaneKeys.IsValidIndex(Data.DestLaneIndex) && Table.LaneKeys[Data.DestLaneIndex].Road != Key.Road && Data.Type != EZoneLaneLinkType::Adjacent)
				{
					Linked.Add(FZoneRoadEndRef(Key.Road, static_cast<EZoneRoadEnd>(Data.Type == EZoneLaneLinkType::Outgoing ? Key.EndEntry : Key.StartEntry)));
				}
			}
		}
	});

	// An opening of a crossing that no other road uses has no lanes to go on to yet
	const auto HasOtherRoads = [&Plan](const FZoneRoadEndRef& End)
	{
		const FZoneRoad* Junction = Plan.After.FindRoad(Plan.After.FindJunctionOf(End));
		return !Junction || Junction->Entries.ContainsByPredicate([&](const FZoneRoadJunctionEntry& Entry) { return Entry.Road.Road.IsValid() && !(Entry.Road == End); });
	};
	for (int32 Index = 0; Index < Plan.NewRoads.Num(); ++Index)
	{
		for (const EZoneRoadEnd End : {EZoneRoadEnd::Start, EZoneRoadEnd::End})
		{
			const FZoneRoadEndRef Ref(Plan.NewRoads[Index], End);
			const bool bConnected = Plan.bAddsLane ? Plan.After.FindJunctionOf(Ref).IsValid()
				: End == EZoneRoadEnd::Start ? Index > 0 || Plan.bStartConnected : Index + 1 < Plan.NewRoads.Num() || Plan.bEndConnected;
			if (bConnected && !Linked.Contains(Ref) && HasOtherRoads(Ref))
			{
				Plan.Problem = EZoneRoadProblem::LanesDoNotFit;
				Plan.ProblemPosition = Plan.After.FindRoad(Ref.Road)->GetEndPoint(End).Position;
				return;
			}
		}
	}
}

FZoneRoadPlan FZoneRoadPlanner::MakeRemoval(const FZoneRoadId Id, double From, double To) const
{
	using namespace UE::ZoneGraphRegions;
	FZoneRoadPlan Plan;
	const TSharedRef<const FZoneRoadPath>* Found = Paths.Find(Id);
	if (!Found || !FMath::IsFinite(From) || !FMath::IsFinite(To))
	{
		return Plan;
	}
	const FZoneRoadPath* Path = &**Found;
	const double Length = Path->GetLength();
	if (From > To)
	{
		Swap(From, To);
	}
	From = From < Options.MinPieceLength ? 0.0 : From;
	To = Length - To < Options.MinPieceLength ? Length : To;
	Plan.Problem = EZoneRoadProblem::TooShort;
	Plan.ProblemPosition = Path->GetPosition(From);
	if (To - From < MinRoadLength)
	{
		return Plan;
	}

	Plan.After = Local;
	FZoneRoadId Removed = Id;
	int32 Segment;
	float Time;
	if (To < Length)
	{
		Path->FindCurve(To, Segment, Time);
		if (!Plan.After.SplitRoad(Id, Segment, Time, 0.0f).IsValid())
		{
			return Plan;
		}
	}
	if (From > 0.0)
	{
		FZoneRoadPath(Plan.After.FindRoad(Id)->Points).FindCurve(From, Segment, Time);
		Removed = Plan.After.SplitRoad(Id, Segment, Time, 0.0f);
		if (!Removed.IsValid())
		{
			return Plan;
		}
	}

	ShowAlone(*Plan.After.FindRoad(Removed), INDEX_NONE, Plan.Preview);

	const FZoneRoadId Junctions[] = {Plan.After.FindJunctionOf(FZoneRoadEndRef(Removed, EZoneRoadEnd::Start)), Plan.After.FindJunctionOf(FZoneRoadEndRef(Removed, EZoneRoadEnd::End))};
	Plan.After.DestroyRoad(Removed);
	for (const FZoneRoadId Junction : Junctions)
	{
		const FZoneRoad* Left = Plan.After.FindRoad(Junction);
		if (Left && !Left->Source.IsValid() && Left->Entries.Num() < 2)
		{
			Plan.After.DestroyRoad(Junction);
		}
	}
	Plan.Before = Local;
	Plan.Problem = EZoneRoadProblem::None;
	return Plan;
}
