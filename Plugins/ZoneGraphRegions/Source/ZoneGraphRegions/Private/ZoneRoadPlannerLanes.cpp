#include "ZoneGraphRegionBuilder.h"
#include "ZoneGraphSettings.h"
#include "ZoneRoadPlannerTypes.h"

// One more lane for roads that are there. The lanes they have stay where they are.

namespace UE::ZoneGraphRegions
{
/** Where a point lies beside a road, in plan view. */
struct FPlaceBeside
{
	double Along = 0.0;
	double Distance = UE_DOUBLE_BIG_NUMBER;
	double Height = 0.0;
	FVector2D Direction = FVector2D::ZeroVector;
	bool bRight = false;

	/** False before the start and behind the end. */
	bool bBeside = false;
};

static FPlaceBeside FindPlaceBeside(const FZoneRoadPath& Path, const FVector& Point)
{
	FPlaceBeside Result;
	const FVector2D Place = To2D(Point);
	double BestSquared = UE_DOUBLE_BIG_NUMBER;
	const int32 LastChord = Path.Positions.Num() - 2;
	for (int32 Index = 0; Index <= LastChord; ++Index)
	{
		const FVector2D Start = To2D(Path.Positions[Index]);
		const FVector2D Chord = To2D(Path.Positions[Index + 1]) - Start;
		const double Time = FVector2D::DotProduct(Place - Start, Chord) / FMath::Max(Chord.SizeSquared(), UE_DOUBLE_SMALL_NUMBER);
		const double Clamped = FMath::Clamp(Time, 0.0, 1.0);
		const FVector2D Offset = Place - Start - Chord * Clamped;
		const double Squared = Offset.SizeSquared();
		if (Squared < BestSquared)
		{
			BestSquared = Squared;
			Result.Along = FMath::Lerp(Path.Distances[Index], Path.Distances[Index + 1], Clamped);
			Result.Height = Point.Z - FMath::Lerp(Path.Positions[Index].Z, Path.Positions[Index + 1].Z, Clamped);
			Result.Direction = Chord.GetSafeNormal();
			Result.bRight = FVector2D::CrossProduct(Chord, Offset) > 0.0;
			Result.bBeside = !(Index == 0 && Time < 0.0) && !(Index == LastChord && Time > 1.0);
		}
	}
	Result.Distance = FMath::Sqrt(BestSquared);
	return Result;
}

/** @return tags of the lanes that take up most of the width: of a street with pavements, those of the street. */
static FZoneGraphTagMask GetMainTraffic(const FZoneLaneProfile& Profile)
{
	FZoneGraphTagMask Best = FZoneGraphTagMask::None;
	double BestWidth = 0.0;
	for (const FZoneLaneDesc& Lane : Profile.Lanes)
	{
		double Width = 0.0;
		double FromMiddle = 0.0;
		for (int32 Index = 0; Index < Profile.Lanes.Num(); ++Index)
		{
			const FZoneLaneDesc& Other = Profile.Lanes[Index];
			if (Other.Direction != EZoneLaneDirection::None && Other.Tags == Lane.Tags)
			{
				Width += Other.Width;
				FromMiddle += FMath::Abs(Index - (Profile.Lanes.Num() - 1) * 0.5);
			}
		}
		Width -= FromMiddle * 0.1; // of two with the same width, the inner one
		if (Width > BestWidth)
		{
			BestWidth = Width;
			Best = Lane.Tags;
		}
	}
	return Best;
}

/** @return the outermost lane on that side for this traffic, or -1. Beside a pavement, a street lane goes between the pavement and the street. */
static int32 FindLaneToCopy(const FZoneLaneProfile& Profile, const FZoneGraphTagMask Traffic, const EZoneRoadSide Side)
{
	const int32 Num = Profile.Lanes.Num();
	for (int32 Step = 0; Step < Num; ++Step)
	{
		const int32 Index = Side == EZoneRoadSide::Right ? Step : Num - 1 - Step; // listed from the right edge to the left one
		const FZoneLaneDesc& Lane = Profile.Lanes[Index];
		if (Lane.Direction != EZoneLaneDirection::None && (Lane.Tags.ContainsAny(Traffic) || Lane.Tags == Traffic))
		{
			return Index;
		}
	}
	return INDEX_NONE;
}
}

TArray<FZoneRoadStretch> FZoneRoadPlanner::FindStretches(const FZoneRoadDrawing& Drawing) const
{
	using namespace UE::ZoneGraphRegions;
	constexpr double SampleDistance = 100.0;
	constexpr double MinLength = 800.0;

	/** So much of a drawing must run alongside roads or through their junctions. */
	constexpr double MinCovered = 0.8;

	/** At a corner that is drawn rounder than it is, the directions differ for a moment. */
	constexpr double CornerCos = 0.5;

	/** Between two roads the drawing belongs to the nearer one. In the middle it stays with the one it was at. */
	constexpr double ClearlyNearer = 50.0;

	const FZoneLaneProfile* Drawn = Local.FindProfile(Drawing.Profile);
	if (!Drawn || !IsValidCurve(Drawing.Points))
	{
		return {};
	}
	const FZoneRoadPath Path(Drawing.Points);
	const int32 Steps = FMath::Max(2, FMath::CeilToInt32(Path.GetLength() / SampleDistance));
	const double StepLength = Path.GetLength() / Steps;
	if (Path.GetLength() < MinLength)
	{
		return {};
	}
	const double Width = Drawn->GetLanesTotalWidth();
	const double MinCos = FMath::Cos(FMath::DegreesToRadians(MinMeetingAngle));

	struct FCandidate
	{
		FZoneRoadId Road;
		double Width = 0.0;
		TArray<FPlaceBeside> Places;
		TArray<bool> Near;
	};
	TArray<FVector> Points;
	TArray<FVector> Directions;
	for (int32 Step = 0; Step <= Steps; ++Step)
	{
		Points.Add(Path.GetPosition(StepLength * Step));
		Directions.Add(Path.GetDirection(StepLength * Step));
	}
	TArray<FCandidate> Candidates;
	TArray<bool> Covered;
	Covered.SetNumZeroed(Steps + 1);
	for (const FZoneRoadId Id : Ids)
	{
		const FZoneRoad& Road = *Local.FindRoad(Id);
		if (Road.Type == EZoneRoadType::Junction)
		{
			const FVector Center = Road.Entries.IsEmpty() ? FVector::ZeroVector : GetCenter(Road);
			for (const FZoneRoadJunctionEntry& Entry : Road.Entries)
			{
				const double HalfWidth = GetWidth(Local, Entry.Profile) * 0.5;
				const FVector Arm[] = {Center, Entry.Position};
				if (!FBox(Arm, UE_ARRAY_COUNT(Arm)).ExpandBy(HalfWidth).IntersectXY(Path.Bounds))
				{
					continue;
				}
				for (int32 Step = 0; Step <= Steps; ++Step)
				{
					const FVector& Point = Points[Step];
					Covered[Step] |= FMath::Abs(Point.Z - Center.Z) < Options.ClearHeight
						&& FMath::PointDistToSegment(FVector(To2D(Point), 0.0), FVector(To2D(Center), 0.0), FVector(To2D(Entry.Position), 0.0)) < HalfWidth;
				}
			}
			continue;
		}
		const FZoneRoadPath& Other = *Paths.FindChecked(Id);
		const double OtherWidth = GetWidth(Local, Road.Profile);
		const double Reach = (Width + OtherWidth) * 0.5 - Options.OverlapTolerance;
		if (Reach <= 0.0 || !Path.Bounds.ExpandBy(Reach).IntersectXY(Other.Bounds))
		{
			continue;
		}
		FCandidate Candidate;
		Candidate.Road = Id;
		Candidate.Width = OtherWidth;
		for (int32 Step = 0; Step <= Steps; ++Step)
		{
			const FPlaceBeside Place = FindPlaceBeside(Other, Points[Step]);
			const double Cos = FVector2D::DotProduct(Place.Direction, To2D(Directions[Step]));
			Candidate.Places.Add(Place);
			Candidate.Near.Add(Place.bBeside && Place.Distance < Reach && FMath::Abs(Cos) >= CornerCos && FMath::Abs(Place.Height) < Options.ClearHeight);
		}
		if (Candidate.Near.Contains(true))
		{
			Candidates.Add(MoveTemp(Candidate));
		}
	}

	TArray<int32> Nearest;
	for (int32 Step = 0; Step <= Steps; ++Step)
	{
		int32 Best = INDEX_NONE;
		double BestGap = UE_DOUBLE_BIG_NUMBER;
		for (int32 Index = 0; Index < Candidates.Num(); ++Index)
		{
			const FCandidate& Candidate = Candidates[Index];
			const double Gap = Candidate.Places[Step].Distance - Candidate.Width * 0.5 - (Step > 0 && Nearest[Step - 1] == Index ? ClearlyNearer : 0.0);
			if (Candidate.Near[Step] && Gap < BestGap)
			{
				BestGap = Gap;
				Best = Index;
			}
		}
		Nearest.Add(Best);
	}

	TArray<FZoneRoadStretch> Result;
	for (int32 Index = 0; Index < Candidates.Num(); ++Index)
	{
		// The longest part without a break
		struct FRun
		{
			int32 First = INDEX_NONE;
			int32 Last = INDEX_NONE;
			int32 NumRight = 0;
			int32 NumPlaces = 0;
			bool bForward = true;
		};
		const FCandidate& Candidate = Candidates[Index];
		const double MaxJump = Width + Candidate.Width;
		const int32 MaxGap = FMath::CeilToInt32(MaxJump / StepLength);
		FRun Run;
		FRun Best;
		for (int32 Step = 0; Step <= Steps; ++Step)
		{
			if (Nearest[Step] != Index)
			{
				Run = FRun();
				continue;
			}
			const FPlaceBeside& Place = Candidate.Places[Step];
			const double Cos = FVector2D::DotProduct(Place.Direction, To2D(Directions[Step]));
			if (FMath::Abs(Cos) < MinCos)
			{
				if (Run.Last != INDEX_NONE && Step - Run.Last > MaxGap)
				{
					Run = FRun();
				}
				continue;
			}
			const int32 Passed = Run.Last == INDEX_NONE ? 0 : Step - Run.Last;
			const bool bForward = Cos > 0.0;
			if (Run.Last != INDEX_NONE && (bForward != Run.bForward || FMath::Abs(Place.Along - Candidate.Places[Run.Last].Along) > MaxJump + Passed * StepLength * 1.5))
			{
				Run = FRun(); // from one side of a hairpin to the other
			}
			if (Run.First == INDEX_NONE)
			{
				Run.First = Step;
				Run.bForward = bForward;
			}
			for (int32 Between = Run.Last == INDEX_NONE ? Step : Run.Last + 1; Between <= Step; ++Between)
			{
				Covered[Between] = true;
			}
			Run.Last = Step;
			Run.NumRight += Place.bRight ? 1 : 0;
			++Run.NumPlaces;
			if (Best.First == INDEX_NONE || Run.Last - Run.First > Best.Last - Best.First)
			{
				Best = Run;
			}
		}
		if (Best.First == INDEX_NONE || (Best.Last - Best.First) * StepLength < MinLength)
		{
			continue;
		}
		const EZoneRoadSide Side = Best.NumRight * 2 >= Best.NumPlaces ? EZoneRoadSide::Right : EZoneRoadSide::Left;
		if (FindLaneToCopy(*Local.FindProfile(Local.FindRoad(Candidate.Road)->Profile), GetMainTraffic(*Drawn), Side) == INDEX_NONE)
		{
			continue;
		}
		FZoneRoadStretch& Stretch = Result.AddDefaulted_GetRef();
		Stretch.Road = Candidate.Road;
		Stretch.Side = Side;
		Stretch.From = FMath::Min(Candidate.Places[Best.First].Along, Candidate.Places[Best.Last].Along);
		Stretch.To = FMath::Max(Candidate.Places[Best.First].Along, Candidate.Places[Best.Last].Along);
	}
	int32 NumCovered = 0;
	for (const bool bCovered : Covered)
	{
		NumCovered += bCovered ? 1 : 0;
	}
	return NumCovered < MinCovered * Covered.Num() ? TArray<FZoneRoadStretch>() : Result;
}

bool FZoneRoadPlanner::FindLaneOption(const FZoneRoadDrawing& Drawing, FZoneRoadConnection& OutOption) const
{
	const TArray<FZoneRoadStretch> Stretches = Options.bAddLanes ? FindStretches(Drawing) : TArray<FZoneRoadStretch>();
	if (Stretches.IsEmpty())
	{
		return false;
	}
	const FZoneRoadStretch* Longest = &Stretches[0];
	for (const FZoneRoadStretch& Stretch : Stretches)
	{
		Longest = Stretch.To - Stretch.From > Longest->To - Longest->From ? &Stretch : Longest;
	}
	OutOption.Type = EZoneRoadConnectionType::AddLane;
	OutOption.Road = Longest->Road;
	OutOption.Side = Longest->Side;
	OutOption.Position = Drawing.Points.Last().Position;
	OutOption.Score = -UE_DOUBLE_BIG_NUMBER;
	return true;
}

FZoneRoadPlan FZoneRoadPlanner::MakeLanePlan(const FZoneRoadDrawing& Drawing) const
{
	return MakeLanePlan(FindStretches(Drawing), Drawing.Profile);
}

FZoneRoadPlan FZoneRoadPlanner::MakeLanePlan(TConstArrayView<FZoneRoadStretch> Stretches, const FZoneLaneProfileRef& Traffic) const
{
	using namespace UE::ZoneGraphRegions;
	FZoneRoadPlan Plan;
	Plan.bAddsLane = true;
	const FZoneLaneProfile* Wanted = Local.FindProfile(Traffic);
	if (Stretches.IsEmpty() || !Wanted)
	{
		return Plan;
	}
	TArray<FLaneChange> Lanes;
	for (const FZoneRoadStretch& Stretch : Stretches)
	{
		const FZoneRoad* Road = Local.FindRoad(Stretch.Road);
		const FZoneLaneProfile* Profile = Road && Road->Type == EZoneRoadType::Road ? Local.FindProfile(Road->Profile) : nullptr;
		FLaneChange Lane;
		Lane.Stretch = Stretch;
		Lane.Lane = Profile ? FindLaneToCopy(*Profile, GetMainTraffic(*Wanted), Stretch.Side) : INDEX_NONE;
		if (Lane.Lane == INDEX_NONE || !FMath::IsFinite(Stretch.From) || !FMath::IsFinite(Stretch.To) || Stretch.From >= Stretch.To
			|| Lanes.ContainsByPredicate([&Stretch](const FLaneChange& Other) { return Other.Stretch.Road == Stretch.Road; }))
		{
			Plan.ProblemPosition = Road && !Road->Points.IsEmpty() ? Road->Points[0].Position : FVector::ZeroVector;
			return Plan;
		}
		Lane.Width = Profile->Lanes[Lane.Lane].Width;
		Lanes.Add(Lane);
	}
	Plan.Problem = ChangeLanes(Lanes, Plan, Plan.ProblemPosition);
	Plan.Before = Local;
	return Plan;
}

double FZoneRoadPlanner::GetMinLaneRest() const
{
	return FMath::Max(Options.LaneTaper * 0.5, 0.0) + Options.MinPieceLength * 2.0;
}

/** Joins two roads with the same lanes that a junction only leads straight on between. Not if the junction or only one of the roads is from a designer. */
static bool JoinRoadsOf(FZoneRoadNetwork& Network, const FZoneRoadId JunctionId, const double MaxBend)
{
	using namespace UE::ZoneGraphRegions;
	const FZoneRoad* Junction = Network.FindRoad(JunctionId);
	if (!Junction || Junction->Source.IsValid() || Junction->bHasRegionAnchor || Junction->Entries.Num() != 2)
	{
		return false;
	}
	// The older road stays
	const bool bSwap = Junction->Entries[1].Road.Road < Junction->Entries[0].Road.Road;
	const FZoneRoadJunctionEntry Kept = Junction->Entries[bSwap ? 1 : 0];
	const FZoneRoadJunctionEntry Other = Junction->Entries[bSwap ? 0 : 1];
	const FZoneRoad* KeptRoad = Network.FindRoad(Kept.Road.Road);
	const FZoneRoad* OtherRoad = Network.FindRoad(Other.Road.Road);
	const FVector Across = Other.Position - Kept.Position;
	if (!KeptRoad || !OtherRoad || KeptRoad == OtherRoad || KeptRoad->Source != OtherRoad->Source || !(KeptRoad->Profile == OtherRoad->Profile)
		|| KeptRoad->Tags != OtherRoad->Tags || GetAngle(Kept.Forward, Across) > MaxBend || GetAngle(-Other.Forward, Across) > MaxBend)
	{
		return false;
	}
	TArray<FZoneRoadPoint> Points = KeptRoad->Points;
	const FVector Leaving = Kept.Forward * (Across.Size() / 3.0);
	const FVector Arriving = Other.Forward * (Across.Size() / 3.0);
	if (Kept.Road.End == EZoneRoadEnd::End)
	{
		Points.Last().OutControl = Leaving;
		Points.Emplace(Other.Position, Arriving, FVector::ZeroVector, Other.Up);
	}
	else
	{
		Points[0].InControl = Leaving;
		Points.Insert(FZoneRoadPoint(Other.Position, FVector::ZeroVector, Arriving, Other.Up), 0);
	}
	FZoneRoadNetwork Joined = Network;
	Joined.DestroyRoad(JunctionId);
	if (!Joined.SetRoadPoints(Kept.Road.Road, Points) || !Joined.MergeRoads(Kept.Road.Road, Other.Road.Road))
	{
		return false; // other tags on their lanes
	}
	Network = MoveTemp(Joined);
	return true;
}

/** A lane that ends at a junction: junction, entry and lane id. They stay the same when the road is cut. */
using FZoneLaneEnd = TTuple<FZoneRoadId, int32, int32>;

/** @return lanes of roads that end at one of these junctions without a way on, and where. */
static TMap<FZoneLaneEnd, FVector> FindLanesWithoutWayOn(const FZoneRoadNetwork& Network, const TSet<FZoneRoadId>& Junctions)
{
	TMap<FZoneLaneEnd, FVector> Result;
	FZoneRoadPlanner::BuildLanes(Network.CopyRoads(Junctions), [&](const FZoneGraphStorage& Storage, const FZoneGraphRegionTable& Table)
	{
		for (int32 Index = 0; Index < Table.LaneKeys.Num(); ++Index)
		{
			const FZoneLaneKey& Key = Table.LaneKeys[Index];
			const FZoneLaneData& Lane = Storage.Lanes[Index];
			if (Network.FindRoad(Key.Road)->Type != EZoneRoadType::Road)
			{
				continue;
			}
			const FZoneRoadEndRef End(Key.Road, static_cast<EZoneRoadEnd>(Key.EndEntry));
			const FZoneRoadId Junction = Network.FindJunctionOf(End);
			bool bWayOn = !Junctions.Contains(Junction);
			for (int32 Link = Lane.LinksBegin; Link < Lane.LinksEnd; ++Link)
			{
				bWayOn |= Storage.LaneLinks[Link].Type == EZoneLaneLinkType::Outgoing;
			}
			if (!bWayOn)
			{
				const FZoneRoadJunctionEntry* Entry = Network.FindRoad(Junction)->Entries.FindByPredicate([&End](const FZoneRoadJunctionEntry& Other) { return Other.Road == End; });
				Result.Add(FZoneLaneEnd(Junction, Entry->Id, Key.Lane), Storage.LanePoints[Lane.GetLastPoint()]);
			}
		}
	});
	return Result;
}

int32 FZoneRoadPlanner::FindLaneAt(const FZoneRoadId Id, const FVector& Position) const
{
	using namespace UE::ZoneGraphRegions;
	const TSharedRef<const FZoneRoadPath>* Path = Paths.Find(Id);
	const FZoneLaneProfile* Profile = Path ? Local.FindProfile(Local.FindRoad(Id)->Profile) : nullptr;
	if (!Profile)
	{
		return INDEX_NONE;
	}
	const FPlaceBeside Place = FindPlaceBeside(**Path, Position);
	const double FromRight = Profile->GetLanesTotalWidth() * 0.5 - (Place.bRight ? Place.Distance : -Place.Distance);
	int32 Best = INDEX_NONE;
	double BestDistance = UE_DOUBLE_BIG_NUMBER;
	double Passed = 0.0;
	for (int32 Index = 0; Index < Profile->Lanes.Num(); ++Index)
	{
		const FZoneLaneDesc& Lane = Profile->Lanes[Index];
		const double Distance = FMath::Max(0.0, FMath::Abs(FromRight - Passed - Lane.Width * 0.5) - Lane.Width * 0.5);
		if (Lane.Direction != EZoneLaneDirection::None && Distance < BestDistance)
		{
			BestDistance = Distance;
			Best = Index;
		}
		Passed += Lane.Width;
	}
	return Local.GetLaneId(Local.FindRoad(Id)->Profile, Best);
}

FZoneRoadPlan FZoneRoadPlanner::MakeLaneRemoval(const FZoneRoadId Id, const int32 LaneId, double From, double To) const
{
	using namespace UE::ZoneGraphRegions;
	FZoneRoadPlan Plan;
	const TSharedRef<const FZoneRoadPath>* Path = Paths.Find(Id);
	const FZoneLaneProfile* Profile = Path ? Local.FindProfile(Local.FindRoad(Id)->Profile) : nullptr;
	FLaneChange Lane;
	Lane.Lane = Profile ? Local.FindLaneIndex(Local.FindRoad(Id)->Profile, LaneId) : INDEX_NONE;
	if (Lane.Lane == INDEX_NONE || !FMath::IsFinite(From) || !FMath::IsFinite(To))
	{
		return Plan;
	}
	if (From > To)
	{
		Swap(From, To);
	}
	const double Length = (*Path)->GetLength();
	From = From < GetMinLaneRest() ? 0.0 : From;
	To = Length - To < GetMinLaneRest() ? Length : To;
	Plan.ProblemPosition = (*Path)->GetPosition(From);
	Plan.Problem = EZoneRoadProblem::TooShort;

	// What will be gone
	FZoneRoad Shown = *Local.FindRoad(Id);
	if (!Trim(Shown.Points, Length - To, EZoneRoadEnd::End) || !Trim(Shown.Points, From, EZoneRoadEnd::Start))
	{
		return Plan;
	}
	ShowAlone(Shown, LaneId, Plan.Preview);
	if (!Profile->Lanes.ContainsByPredicate([&](const FZoneLaneDesc& Other) { return &Other != &Profile->Lanes[Lane.Lane] && Other.Direction != EZoneLaneDirection::None; }))
	{
		Plan.Problem = EZoneRoadProblem::OnlyLane;
		return Plan;
	}
	Lane.bRemove = true;
	Lane.Width = Profile->Lanes[Lane.Lane].Width;
	Lane.Stretch.Road = Id;
	Lane.Stretch.From = From;
	Lane.Stretch.To = To;
	TArray<FLaneChange> Lanes = {Lane};
	Plan.Problem = ChangeLanes(Lanes, Plan, Plan.ProblemPosition);
	if (!Plan.IsPossible())
	{
		return Plan;
	}
	for (const FZoneRoadId Junction : Plan.Junctions)
	{
		JoinRoadsOf(Plan.After, Junction, Options.MaxBend);
	}
	const auto IsGone = [&Plan](const FZoneRoadId Road) { return !Plan.After.FindRoad(Road); };
	Plan.NewRoads.RemoveAll(IsGone);
	Plan.Junctions.RemoveAll(IsGone);

	// Traffic of a lane that is left must not run into a dead end that was none before
	const TSet<FZoneRoadId> Junctions(Plan.Junctions);
	const TMap<FZoneLaneEnd, FVector> Before = FindLanesWithoutWayOn(Local, Junctions);
	for (const TPair<FZoneLaneEnd, FVector>& End : FindLanesWithoutWayOn(Plan.After, Junctions))
	{
		if (!Before.Contains(End.Key))
		{
			Plan.Problem = EZoneRoadProblem::NoWayOn;
			Plan.ProblemPosition = End.Value;
			return Plan;
		}
	}
	Plan.Before = Local;
	return Plan;
}

/**
 * Whether roads that went on in only some lanes of this one still do after its lanes were changed. No junction keeps them together, only that the lanes meet.
 * @param OldEnd before the change, `NewEnd` the same place after it.
 */
bool FZoneRoadPlanner::KeepsLanesOf(const FZoneRoadNetwork& After, const FZoneRoadEndRef& OldEnd, const FZoneRoadEndRef& NewEnd) const
{
	const FZoneLaneProfileRef& OldProfile = Local.FindRoad(OldEnd.Road)->Profile;
	const TArray<FZoneRoadId> Users = Local.FindRoadsOfLanes(OldEnd);
	const TArray<FZoneRoadId> NewUsers = After.FindRoadsOfLanes(NewEnd);
	const FZoneLaneProfileRef& NewProfile = After.FindRoad(NewEnd.Road)->Profile;
	const TArray<FZoneLaneDesc>& NewLanes = After.FindProfile(NewProfile)->Lanes;
	bool bAny = false;
	for (int32 Index = 0; Index < Users.Num(); ++Index)
	{
		if (!Users[Index].IsValid())
		{
			continue;
		}
		bAny = true;
		const int32 NewIndex = After.FindLaneIndex(NewProfile, Local.GetLaneId(OldProfile, Index));
		if (!NewUsers.IsValidIndex(NewIndex) || !NewUsers[NewIndex].IsValid())
		{
			return false;
		}
	}

	// A new lane that leads out here needs a lane to go on in as well, if the others have one
	const int32 NumOld = Local.FindProfile(OldProfile)->Lanes.Num();
	const EZoneLaneDirection Out = NewEnd.End == EZoneRoadEnd::End ? EZoneLaneDirection::Forward : EZoneLaneDirection::Backward;
	for (int32 Index = 0; bAny && NewLanes.Num() > NumOld && Index < NewLanes.Num(); ++Index)
	{
		if (NewLanes[Index].Direction == Out && !NewUsers[Index].IsValid() && Local.FindLaneIndex(OldProfile, After.GetLaneId(NewProfile, Index)) == INDEX_NONE)
		{
			return false;
		}
	}
	return true;
}

EZoneRoadProblem FZoneRoadPlanner::ChangeLanes(TArray<FLaneChange>& Lanes, FZoneRoadPlan& Plan, FVector& OutPlace) const
{
	using namespace UE::ZoneGraphRegions;
	const auto Fail = [&OutPlace](const EZoneRoadProblem Problem, const FVector& Position)
	{
		OutPlace = Position;
		return Problem;
	};

	// All lanes first: the junctions between these roads need all the widths
	TArray<FPart> Parts;
	TArray<FNode> Nodes;
	for (FLaneChange& Lane : Lanes)
	{
		Lane.Part = FindOrAddPart(Lane.Stretch.Road, Parts);
		Parts[Lane.Part].Width += Lane.bRemove ? -Lane.Width : Lane.Width;
	}

	// Roads that only lie at an opening have to belong to it, so that it moves with them
	Plan.After = Local;
	const double SnapDistance = GetDefault<UZoneGraphSettings>()->GetBuildSettings().ConnectionSnapDistance;
	for (const FZoneRoadId Id : Ids)
	{
		if (Local.FindRoad(Id)->Entries.ContainsByPredicate([&](const FZoneRoadJunctionEntry& Entry)
			{
				return Entry.IsOpen() && Lanes.ContainsByPredicate([&](const FLaneChange& Lane)
				{
					const FZoneRoad& Road = *Local.FindRoad(Lane.Stretch.Road);
					return FVector::Dist(Road.Points[0].Position, Entry.Position) <= SnapDistance || FVector::Dist(Road.Points.Last().Position, Entry.Position) <= SnapDistance;
				});
			}))
		{
			Plan.After.BindOpenings(Id);
		}
	}

	// The road is cut where the change begins and ends. If the rest would be too short, it goes on to the end of the road.
	const double TaperSetback = FMath::Max(Options.LaneTaper * 0.5, 0.0);
	const double MinRest = GetMinLaneRest();
	for (int32 Index = 0; Index < Lanes.Num(); ++Index)
	{
		for (const EZoneRoadEnd End : {EZoneRoadEnd::Start, EZoneRoadEnd::End})
		{
			const bool bStart = End == EZoneRoadEnd::Start;
			const double Along = bStart ? Lanes[Index].Stretch.From : Lanes[Index].Stretch.To;
			const int32 PartIndex = Lanes[Index].Part;
			const FZoneRoadPath& Path = *Parts[PartIndex].Path;
			if ((bStart ? Along : Path.GetLength() - Along) >= MinRest)
			{
				Lanes[Index].Piece = bStart ? 1 : Lanes[Index].Piece;
				Parts[PartIndex].Cuts.Emplace(Along, Nodes.Num());
				FNode& Node = Nodes.AddDefaulted_GetRef();
				Node.Position = Path.GetPosition(Along);
				Node.Setback = TaperSetback;
				continue;
			}
			const FZoneRoadEndRef Ref(Lanes[Index].Stretch.Road, End);
			const TArray<FZoneRoadEndRef> Ends = Local.FindLooseEnds(Local.FindRoad(Ref.Road)->GetEndPoint(End).Position);
			if ((bStart ? Parts[PartIndex].StartNode : Parts[PartIndex].EndNode) != INDEX_NONE || Plan.After.FindJunctionOf(Ref).IsValid() || Ends.Num() < 2)
			{
				continue; // junctions follow their roads
			}

			if (Local.FindRoadsOfLanes(Ref).ContainsByPredicate([&](const FZoneRoadId User)
				{ return User.IsValid() && !Local.HaveSameLanes(Local.FindRoad(User)->Profile, Local.FindRoad(Ref.Road)->Profile); }))
			{
				continue; // goes on in some of its lanes only: checked below
			}

			// The road went on here without a junction. Now the lanes differ, so it needs one.
			const int32 NodeIndex = Nodes.AddDefaulted();
			Nodes[NodeIndex].Position = Local.FindRoad(Ref.Road)->GetEndPoint(End).Position;
			for (const FZoneRoadEndRef& Other : Ends)
			{
				FPart& Part = Parts[FindOrAddPart(Other.Road, Parts)];
				(Other.End == EZoneRoadEnd::Start ? Part.StartNode : Part.EndNode) = NodeIndex;
				Nodes[NodeIndex].Arms.Add({-GetOutward(*Local.FindRoad(Other.Road), Other.End), Part.Width});
			}
			if (!UpdateSetback(Nodes[NodeIndex], 0.0))
			{
				return Fail(EZoneRoadProblem::AngleTooSmall, Nodes[NodeIndex].Position);
			}
			Nodes[NodeIndex].Setback = FMath::Max(Nodes[NodeIndex].Setback, TaperSetback);
		}
	}
	for (FPart& Part : Parts)
	{
		FVector Place;
		const EZoneRoadProblem Problem = Cut(Plan.After, Part, Nodes, Place);
		if (Problem != EZoneRoadProblem::None)
		{
			return Fail(Problem, Place);
		}
	}

	// At a junction the roads on the side of the new lane end further back
	TMap<FZoneRoadEndRef, double> Rooms;
	for (const FLaneChange& Lane : Lanes)
	{
		const FZoneRoadId Piece = Parts[Lane.Part].Pieces[Lane.Piece];
		Plan.NewRoads.Add(Piece);
		for (const EZoneRoadEnd End : {EZoneRoadEnd::Start, EZoneRoadEnd::End})
		{
			const FZoneRoadEndRef Ref(Piece, End);
			const FZoneRoadId JunctionId = Plan.After.FindJunctionOf(Ref);
			if (!JunctionId.IsValid())
			{
				continue;
			}
			Plan.Junctions.AddUnique(JunctionId);
			if (Lane.bRemove)
			{
				continue;
			}
			const FVector ToSide = GetRight(Plan.After.FindRoad(Piece)->GetForward(End)) * (Lane.Stretch.Side == EZoneRoadSide::Right ? 1.0 : -1.0);
			for (const FZoneRoadJunctionEntry& Entry : Plan.After.FindRoad(JunctionId)->Entries)
			{
				const double Sine = FVector::DotProduct(-Entry.Forward, ToSide);
				if (Entry.Road.Road.IsValid() && !(Entry.Road == Ref) && Sine > FMath::Sin(FMath::DegreesToRadians(MinMeetingAngle)))
				{
					double& Room = Rooms.FindOrAdd(Entry.Road);
					Room = FMath::Max(Room, Lane.Width / FMath::Max(0.5, Sine));
				}
			}
		}
	}
	for (int32 Index = 0; Index < Lanes.Num(); ++Index)
	{
		const FLaneChange& Lane = Lanes[Index];
		if (!(Lane.bRemove ? Plan.After.RemoveLane(Plan.NewRoads[Index], Lane.Lane) : Plan.After.AddLane(Plan.NewRoads[Index], Lane.Lane, Lane.Stretch.Side)))
		{
			return Fail(EZoneRoadProblem::OtherTooShort, Plan.After.FindRoad(Plan.NewRoads[Index])->Points[0].Position);
		}
	}
	for (const TPair<FZoneRoadEndRef, double>& Room : Rooms)
	{
		TArray<FZoneRoadPoint> Points = Plan.After.FindRoad(Room.Key.Road)->Points;
		const FVector Place = Plan.After.FindRoad(Room.Key.Road)->GetEndPoint(Room.Key.End).Position;
		if (!Trim(Points, Room.Value, Room.Key.End) || GetCurveLength(Points) < Options.MinPieceLength || !Plan.After.SetRoadPoints(Room.Key.Road, Points))
		{
			return Fail(EZoneRoadProblem::OtherTooShort, Place);
		}
	}
	for (const FNode& Node : Nodes)
	{
		Plan.Junctions.Add(Plan.After.CreateJunction(Node.Ends, Options.JunctionTags, Options.Routing));
	}
	for (int32 Index = 0; Index < Lanes.Num(); ++Index)
	{
		const FPart& Part = Parts[Lanes[Index].Part];
		for (const EZoneRoadEnd End : {EZoneRoadEnd::Start, EZoneRoadEnd::End})
		{
			const FZoneRoadEndRef NewEnd(Plan.NewRoads[Index], End);
			const bool bReached = Lanes[Index].Piece == (End == EZoneRoadEnd::Start ? 0 : Part.Pieces.Num() - 1);
			if (bReached && !Plan.After.FindJunctionOf(NewEnd).IsValid() && !KeepsLanesOf(Plan.After, FZoneRoadEndRef(Lanes[Index].Stretch.Road, End), NewEnd))
			{
				return Fail(EZoneRoadProblem::NoWayOn, Plan.After.FindRoad(NewEnd.Road)->GetEndPoint(End).Position);
			}
		}
	}

	if (!Lanes.ContainsByPredicate([](const FLaneChange& Lane) { return !Lane.bRemove; }))
	{
		return EZoneRoadProblem::None; // narrower roads get in nobody's way
	}
	for (const FZoneRoadId Road : Plan.NewRoads)
	{
		const FZoneRoad& Wider = *Plan.After.FindRoad(Road);
		const FZoneRoadPath Path(Wider.Points);
		for (const FZoneRoadId Id : Ids)
		{
			const FZoneRoad& Junction = *Local.FindRoad(Id);
			if (Junction.Type == EZoneRoadType::Junction && !Plan.Junctions.Contains(Id) && IsThroughJunction(Junction, Path, GetWidth(Plan.After, Wider.Profile)))
			{
				return Fail(EZoneRoadProblem::ThroughJunction, GetCenter(Junction));
			}
		}
	}
	FVector Place;
	if (FindOverlap(Plan.After, Plan.NewRoads, true, Place))
	{
		return Fail(EZoneRoadProblem::Overlap, Place);
	}
	return EZoneRoadProblem::None;
}
