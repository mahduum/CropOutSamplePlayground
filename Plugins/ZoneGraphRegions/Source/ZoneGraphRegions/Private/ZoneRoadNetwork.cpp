#include "ZoneRoadNetwork.h"
#include "Algo/Reverse.h"
#include "Curves/BezierUtilities.h"
#include "ZoneGraphSettings.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(ZoneRoadNetwork)

namespace UE::ZoneGraphRegions
{
/** Shorter pieces of road have no usable direction. */
constexpr double MinRoadLength = 10.0;

/** Ends closer than this can be merged. */
constexpr double MergeDistance = 25.0;

constexpr int32 LengthSteps = 32;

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

static double GetCurveLength(TConstArrayView<FZoneRoadPoint> Points)
{
	double Length = 0.0;
	for (int32 Index = 0; Index + 1 < Points.Num(); ++Index)
	{
		const FCurve Curve(Points[Index], Points[Index + 1]);
		FVector Last = Curve.P0;
		for (int32 Step = 1; Step <= LengthSteps; ++Step)
		{
			const FVector Next = Curve.Eval(static_cast<float>(Step) / LengthSteps);
			Length += FVector::Dist(Last, Next);
			Last = Next;
		}
	}
	return Length;
}

static bool IsValidCurve(TConstArrayView<FZoneRoadPoint> Points)
{
	if (Points.Num() < 2)
	{
		return false;
	}
	for (const FZoneRoadPoint& Point : Points)
	{
		if (Point.Position.ContainsNaN() || Point.InControl.ContainsNaN() || Point.OutControl.ContainsNaN() || Point.Up.ContainsNaN() || Point.Up.IsNearlyZero())
		{
			return false;
		}
	}
	return GetCurveLength(Points) >= MinRoadLength;
}

/** Cuts the curve in two. Both parts get the point at the cut. */
static void Cut(TConstArrayView<FZoneRoadPoint> Points, const int32 Segment, const float Time, TArray<FZoneRoadPoint>& OutBefore, TArray<FZoneRoadPoint>& OutAfter)
{
	OutBefore = Points.Left(Segment + 1);
	OutAfter = Points.RightChop(Segment + 1);

	// Exactly on a point: nothing to divide
	if (Time < UE_KINDA_SMALL_NUMBER)
	{
		OutAfter.Insert(Points[Segment], 0);
		return;
	}
	if (Time > 1.0f - UE_KINDA_SMALL_NUMBER)
	{
		OutBefore.Add(Points[Segment + 1]);
		return;
	}

	const FCurve Curve(Points[Segment], Points[Segment + 1]);
	FVector Split[5];
	UE::CubicBezier::SplitAt(Curve.P0, Curve.P1, Curve.P2, Curve.P3, Time, Split);

	OutBefore.Last().OutControl = Split[0] - Curve.P0;
	OutAfter[0].InControl = Split[4] - Curve.P3;
	const FVector Up = FMath::Lerp(Points[Segment].Up, Points[Segment + 1].Up, Time).GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
	const FZoneRoadPoint Middle(Split[2], Split[1] - Split[2], Split[3] - Split[2], Up);
	OutBefore.Add(Middle);
	OutAfter.Insert(Middle, 0);
}

/** Removes a length from one end. @return false if less than a usable road would be left. */
static bool Trim(TArray<FZoneRoadPoint>& Points, const double Distance, const EZoneRoadEnd End)
{
	const double Length = GetCurveLength(Points);
	if (Length - Distance < MinRoadLength)
	{
		return false;
	}
	if (Distance <= 0.0)
	{
		return true;
	}

	double Left = End == EZoneRoadEnd::Start ? Distance : Length - Distance;
	for (int32 Segment = 0; Segment + 1 < Points.Num(); ++Segment)
	{
		const FCurve Curve(Points[Segment], Points[Segment + 1]);
		FVector Last = Curve.P0;
		for (int32 Step = 1; Step <= LengthSteps; ++Step)
		{
			const FVector Next = Curve.Eval(static_cast<float>(Step) / LengthSteps);
			const double StepLength = FVector::Dist(Last, Next);
			if (Left <= StepLength)
			{
				const float Time = static_cast<float>((Step - 1 + Left / FMath::Max(StepLength, UE_DOUBLE_SMALL_NUMBER)) / LengthSteps);
				TArray<FZoneRoadPoint> Before, After;
				Cut(Points, Segment, FMath::Clamp(Time, 0.0f, 1.0f), Before, After);
				Points = End == EZoneRoadEnd::Start ? MoveTemp(After) : MoveTemp(Before);
				return Points.Num() >= 2;
			}
			Left -= StepLength;
			Last = Next;
		}
	}
	return false;
}

static void ReversePoints(TArray<FZoneRoadPoint>& Points)
{
	Algo::Reverse(Points);
	for (FZoneRoadPoint& Point : Points)
	{
		Swap(Point.InControl, Point.OutControl);
	}
}

static FZoneRoadPoint JoinPoints(const FZoneRoadPoint& Last, const FZoneRoadPoint& First)
{
	return FZoneRoadPoint((Last.Position + First.Position) * 0.5, Last.InControl, First.OutControl, (Last.Up + First.Up).GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector));
}

static bool Meet(const FZoneRoadPoint& A, const FZoneRoadPoint& B)
{
	return FVector::DistSquared(A.Position, B.Position) < FMath::Square(MergeDistance);
}
}

FZoneRoadId FZoneRoadNetwork::CreateRoad(const FZoneLaneProfileRef& Profile, TConstArrayView<FZoneRoadPoint> Points, const FZoneGraphTagMask Tags)
{
	if (!UE::ZoneGraphRegions::IsValidCurve(Points))
	{
		return FZoneRoadId();
	}
	const FZoneRoadId Id(++LastRoadId);
	FZoneRoad& Road = Roads.Add(Id);
	Road.Type = EZoneRoadType::Road;
	Road.Profile = Profile;
	Road.Points = Points;
	Road.Tags = Tags;
	Changed.Add(Id);
	return Id;
}

bool FZoneRoadNetwork::DestroyRoad(const FZoneRoadId Id)
{
	if (Roads.Remove(Id) == 0)
	{
		return false;
	}
	LaneTags.Remove(Id);
	Changed.Add(Id);
	UpdateJunctionsOf(Id);
	return true;
}

bool FZoneRoadNetwork::SetRoadPoints(const FZoneRoadId Id, TConstArrayView<FZoneRoadPoint> Points)
{
	FZoneRoad* Road = Roads.Find(Id);
	if (!Road || Road->Type != EZoneRoadType::Road || !UE::ZoneGraphRegions::IsValidCurve(Points))
	{
		return false;
	}
	Road->Points = Points;
	Changed.Add(Id);
	UpdateJunctionsOf(Id);
	return true;
}

bool FZoneRoadNetwork::SetRoadProfile(const FZoneRoadId Id, const FZoneLaneProfileRef& Profile)
{
	FZoneRoad* Road = Roads.Find(Id);
	if (!Road || Road->Type != EZoneRoadType::Road)
	{
		return false;
	}
	if (!(Road->Profile == Profile))
	{
		Road->Profile = Profile;
		LaneTags.Remove(Id);
		Changed.Add(Id);
		UpdateJunctionsOf(Id);
	}
	return true;
}

bool FZoneRoadNetwork::SetRoadTags(const FZoneRoadId Id, const FZoneGraphTagMask Tags)
{
	FZoneRoad* Road = Roads.Find(Id);
	if (!Road)
	{
		return false;
	}
	Road->Tags = Tags;
	Changed.Add(Id);
	return true;
}

bool FZoneRoadNetwork::SetRegionAnchor(const FZoneRoadId Id, const FVector& Anchor)
{
	FZoneRoad* Road = Roads.Find(Id);
	if (!Road || Anchor.ContainsNaN())
	{
		return false;
	}
	Road->bHasRegionAnchor = true;
	Road->RegionAnchor = Anchor;
	Changed.Add(Id);
	return true;
}

bool FZoneRoadNetwork::ClearRegionAnchor(const FZoneRoadId Id)
{
	FZoneRoad* Road = Roads.Find(Id);
	if (!Road)
	{
		return false;
	}
	Road->bHasRegionAnchor = false;
	Changed.Add(Id);
	return true;
}

FZoneRoadId FZoneRoadNetwork::SplitRoad(const FZoneRoadId Id, const int32 Segment, const float Time, const float Setback)
{
	const FZoneRoad* Road = Roads.Find(Id);
	if (!Road || Road->Type != EZoneRoadType::Road || Segment < 0 || Segment + 1 >= Road->Points.Num() || !FMath::IsFinite(Time) || !FMath::IsFinite(Setback))
	{
		return FZoneRoadId();
	}

	TArray<FZoneRoadPoint> Before, After;
	UE::ZoneGraphRegions::Cut(Road->Points, Segment, FMath::Clamp(Time, 0.0f, 1.0f), Before, After);
	if (Before.Num() < 2 || After.Num() < 2
		|| !UE::ZoneGraphRegions::Trim(Before, Setback, EZoneRoadEnd::End) || !UE::ZoneGraphRegions::Trim(After, Setback, EZoneRoadEnd::Start))
	{
		return FZoneRoadId();
	}

	FZoneRoad SecondRoad = *Road;
	SecondRoad.Points = MoveTemp(After);
	const FZoneRoadId Second(++LastRoadId);
	Roads.Add(Second, MoveTemp(SecondRoad)); // moves the roads in memory
	Roads[Id].Points = MoveTemp(Before);

	if (const FZoneRoadLaneTags* Tags = LaneTags.Find(Id))
	{
		FZoneRoadLaneTags SecondTags;
		for (const TPair<FZoneLaneKey, FZoneLaneTagChange>& Tag : Tags->Lanes)
		{
			FZoneLaneKey Key = Tag.Key;
			Key.Road = Second;
			SecondTags.Lanes.Add(Key, Tag.Value);
		}
		LaneTags.Add(Second, MoveTemp(SecondTags));
	}

	Changed.Add(Id);
	Changed.Add(Second);
	ReplaceEnd(FZoneRoadEndRef(Id, EZoneRoadEnd::End), FZoneRoadEndRef(Second, EZoneRoadEnd::End));
	UpdateJunctionsOf(Second);
	return Second;
}

bool FZoneRoadNetwork::MergeRoads(const FZoneRoadId Id, const FZoneRoadId Other)
{
	using namespace UE::ZoneGraphRegions;

	const FZoneRoad* A = Roads.Find(Id);
	const FZoneRoad* B = Roads.Find(Other);
	if (!A || !B || Id == Other || A->Type != EZoneRoadType::Road || B->Type != EZoneRoadType::Road || A->Tags != B->Tags || !(A->Profile == B->Profile))
	{
		return false;
	}

	bool bAppend = true;
	bool bReversed = false;
	if (Meet(A->Points.Last(), B->Points[0]))
	{
		// `Other` goes on where this road ends
	}
	else if (Meet(A->Points.Last(), B->Points.Last()))
	{
		bReversed = true;
	}
	else if (Meet(B->Points.Last(), A->Points[0]))
	{
		bAppend = false;
	}
	else if (Meet(B->Points[0], A->Points[0]))
	{
		bAppend = false;
		bReversed = true;
	}
	else
	{
		return false;
	}

	int32 NumLanes = 0;
	if (bReversed)
	{
		const FZoneLaneProfile* Profile = GetDefault<UZoneGraphSettings>()->GetLaneProfileByRef(A->Profile);
		if (!Profile || !IsMirrorSymmetrical(*Profile))
		{
			return false;
		}
		NumLanes = Profile->Lanes.Num();
	}

	// The tag changes must be the same on both sides of the joint
	const FZoneRoadLaneTags* TagsA = LaneTags.Find(Id);
	const FZoneRoadLaneTags* TagsB = LaneTags.Find(Other);
	if ((TagsA ? TagsA->Lanes.Num() : 0) != (TagsB ? TagsB->Lanes.Num() : 0))
	{
		return false;
	}
	if (TagsB)
	{
		for (const TPair<FZoneLaneKey, FZoneLaneTagChange>& Tag : TagsB->Lanes)
		{
			FZoneLaneKey Key = Tag.Key;
			Key.Road = Id;
			if (bReversed)
			{
				Swap(Key.StartEntry, Key.EndEntry);
				Key.Lane = NumLanes - 1 - Key.Lane;
			}
			const FZoneLaneTagChange* Same = TagsA->Lanes.Find(Key);
			if (!Same || !(*Same == Tag.Value))
			{
				return false;
			}
		}
	}

	TArray<FZoneRoadPoint> Added = B->Points;
	if (bReversed)
	{
		ReversePoints(Added);
	}
	TArray<FZoneRoadPoint> Points = bAppend ? A->Points : Added;
	const TArray<FZoneRoadPoint>& Rest = bAppend ? Added : A->Points;
	Points.Last() = JoinPoints(Points.Last(), Rest[0]);
	Points.Append(Rest.GetData() + 1, Rest.Num() - 1);
	if (Meet(Points[0], Points.Last()) && Points.Num() > 2)
	{
		// The other ends meet as well: a ring. Its two ends never snap, so they have to be the same.
		Points[0].Position = Points.Last().Position = (Points[0].Position + Points.Last().Position) * 0.5;
	}

	// What was connected to the far end of `Other` is now connected to this road
	const EZoneRoadEnd FarEnd = (bAppend != bReversed) ? EZoneRoadEnd::End : EZoneRoadEnd::Start;
	const FZoneRoadEndRef JoinedEnd(Id, bAppend ? EZoneRoadEnd::End : EZoneRoadEnd::Start);
	for (TPair<FZoneRoadId, FZoneRoad>& Junction : Roads)
	{
		// The joint is no end any more
		if (Junction.Value.Entries.RemoveAll([&JoinedEnd](const FZoneRoadJunctionEntry& Entry) { return Entry.Road == JoinedEnd; }) > 0)
		{
			Changed.Add(Junction.Key);
		}
	}
	ReplaceEnd(FZoneRoadEndRef(Other, FarEnd), JoinedEnd);

	Roads[Id].Points = MoveTemp(Points);
	Changed.Add(Id);
	UpdateJunctionsOf(Id);
	return DestroyRoad(Other);
}

FZoneRoadId FZoneRoadNetwork::CreateJunction(TConstArrayView<FZoneRoadEndRef> Ends, const FZoneGraphTagMask Tags, const EZoneShapePolygonRoutingType Routing)
{
	const FZoneRoadId Id(++LastRoadId);
	FZoneRoad& Junction = Roads.Add(Id);
	Junction.Type = EZoneRoadType::Junction;
	Junction.Tags = Tags;
	Junction.Routing = Routing;
	SetJunctionEnds(Id, Ends);
	return Id;
}

bool FZoneRoadNetwork::SetJunctionEnds(const FZoneRoadId Junction, TConstArrayView<FZoneRoadEndRef> Ends)
{
	FZoneRoad* Road = Roads.Find(Junction);
	if (!Road || Road->Type != EZoneRoadType::Junction)
	{
		return false;
	}

	TArray<FZoneRoadJunctionEntry> Entries;
	for (const FZoneRoadEndRef& End : Ends)
	{
		if (Entries.ContainsByPredicate([&End](const FZoneRoadJunctionEntry& Entry) { return Entry.Road == End; }))
		{
			continue;
		}
		FZoneRoadJunctionEntry Entry;
		if (const FZoneRoadJunctionEntry* Known = Road->Entries.FindByPredicate([&End](const FZoneRoadJunctionEntry& Old) { return Old.Road == End; }))
		{
			Entry = *Known;
		}
		else
		{
			Entry.Road = End;
			Entry.Id = Road->NextEntryId++;
		}
		if (UpdateEntry(Entry))
		{
			Entries.Add(Entry);
		}
	}
	Road->Entries = MoveTemp(Entries);
	Changed.Add(Junction);
	return true;
}

bool FZoneRoadNetwork::SetTurnRestrictions(const FZoneRoadId Junction, const FZoneRoadEndRef& End, const EZoneShapeLaneConnectionRestrictions Restrictions, const float InnerTurnRadius)
{
	FZoneRoad* Road = Roads.Find(Junction);
	FZoneRoadJunctionEntry* Entry = Road ? Road->Entries.FindByPredicate([&End](const FZoneRoadJunctionEntry& Other) { return Other.Road == End; }) : nullptr;
	if (!Entry || !FMath::IsFinite(InnerTurnRadius))
	{
		return false;
	}
	Entry->Restrictions = static_cast<int32>(Restrictions);
	Entry->InnerTurnRadius = FMath::Max(0.0f, InnerTurnRadius);
	Changed.Add(Junction);
	return true;
}

void FZoneRoadNetwork::SetLaneTags(const FZoneLaneKey& Lane, const FZoneLaneTagChange& Change)
{
	if (!Roads.Contains(Lane.Road) || GetLaneTags(Lane) == Change)
	{
		return;
	}
	FZoneRoadLaneTags& Tags = LaneTags.FindOrAdd(Lane.Road);
	if (Change.IsEmpty())
	{
		Tags.Lanes.Remove(Lane);
		if (Tags.Lanes.IsEmpty())
		{
			LaneTags.Remove(Lane.Road);
		}
	}
	else
	{
		Tags.Lanes.Add(Lane, Change);
	}
	Changed.Add(Lane.Road);
}

FZoneLaneTagChange FZoneRoadNetwork::GetLaneTags(const FZoneLaneKey& Lane) const
{
	const FZoneRoadLaneTags* Tags = LaneTags.Find(Lane.Road);
	const FZoneLaneTagChange* Change = Tags ? Tags->Lanes.Find(Lane) : nullptr;
	return Change ? *Change : FZoneLaneTagChange();
}

const TMap<FZoneLaneKey, FZoneLaneTagChange>* FZoneRoadNetwork::FindLaneTags(const FZoneRoadId Id) const
{
	const FZoneRoadLaneTags* Tags = LaneTags.Find(Id);
	return Tags ? &Tags->Lanes : nullptr;
}

bool FZoneRoadNetwork::FindNearestRoad(const FVector& Position, const double MaxDistance, FZoneRoadId& OutRoad, int32& OutSegment, float& OutTime, FVector& OutPosition) const
{
	double BestSquared = FMath::Square(MaxDistance);
	bool bFound = false;
	for (const TPair<FZoneRoadId, FZoneRoad>& Road : Roads)
	{
		for (int32 Segment = 0; Segment + 1 < Road.Value.Points.Num(); ++Segment)
		{
			// The curve lies within its control points
			const UE::ZoneGraphRegions::FCurve Curve(Road.Value.Points[Segment], Road.Value.Points[Segment + 1]);
			const FVector Controls[] = {Curve.P0, Curve.P1, Curve.P2, Curve.P3};
			if (FBox(Controls, UE_ARRAY_COUNT(Controls)).ComputeSquaredDistanceToPoint(Position) > BestSquared)
			{
				continue;
			}
			FVector Closest;
			float Time = 0.0f;
			UE::CubicBezier::ClosestPointApproximate(Position, Curve.P0, Curve.P1, Curve.P2, Curve.P3, Closest, Time);
			const double Squared = FVector::DistSquared(Position, Closest);
			if (Squared <= BestSquared)
			{
				BestSquared = Squared;
				OutRoad = Road.Key;
				OutSegment = Segment;
				OutTime = Time;
				OutPosition = Closest;
				bFound = true;
			}
		}
	}
	return bFound;
}

TArray<FZoneRoadId> FZoneRoadNetwork::TakeChanges()
{
	TArray<FZoneRoadId> Result = Changed.Array();
	Result.Sort();
	Changed.Reset();
	return Result;
}

void FZoneRoadNetwork::MarkAllChanged()
{
	for (const TPair<FZoneRoadId, FZoneRoad>& Road : Roads)
	{
		Changed.Add(Road.Key);
	}
}

float FZoneRoadNetwork::GetSetback(const float Width, const float NextWidth, const float Angle, const float Radius)
{
	constexpr float MinAngle = 20.0f;
	constexpr float MaxCornerAngle = 160.0f; // nearly parallel edges meet far away or never
	const float Radians = FMath::DegreesToRadians(FMath::Clamp(Angle, MinAngle, 180.0f));
	const float Corner = Radians < FMath::DegreesToRadians(MaxCornerAngle) ? (NextWidth + Width * FMath::Cos(Radians)) * 0.5f / FMath::Sin(Radians) : 0.0f;
	return FMath::Max(0.0f, Corner + Radius / FMath::Tan(Radians * 0.5f));
}

TArray<FZoneRoadPoint> FZoneRoadNetwork::MakeSmoothPoints(TConstArrayView<FVector> Positions)
{
	TArray<FZoneRoadPoint> Points;
	for (const FVector& Position : Positions)
	{
		Points.Emplace_GetRef().Position = Position;
	}
	for (int32 Index = 1; Index + 1 < Points.Num(); ++Index)
	{
		const FVector Direction = (Positions[Index + 1] - Positions[Index - 1]).GetSafeNormal();
		Points[Index].InControl = -Direction * FVector::Dist(Positions[Index - 1], Positions[Index]) / 3.0;
		Points[Index].OutControl = Direction * FVector::Dist(Positions[Index], Positions[Index + 1]) / 3.0;
	}
	if (Points.Num() >= 2)
	{
		const int32 Last = Points.Num() - 1;
		Points[0].OutControl = (Points[1].Position + Points[1].InControl - Points[0].Position) * 0.5;
		Points[Last].InControl = (Points[Last - 1].Position + Points[Last - 1].OutControl - Points[Last].Position) * 0.5;
	}
	return Points;
}

bool FZoneRoadNetwork::UpdateEntry(FZoneRoadJunctionEntry& Entry) const
{
	const FZoneRoad* Road = Roads.Find(Entry.Road.Road);
	if (!Road || Road->Type != EZoneRoadType::Road)
	{
		return false;
	}
	const bool bStart = Entry.Road.End == EZoneRoadEnd::Start;
	const FZoneRoadPoint& Point = Road->GetEndPoint(Entry.Road.End);
	Entry.Position = Point.Position;
	Entry.Forward = bStart ? -Road->GetForward(Entry.Road.End) : Road->GetForward(Entry.Road.End);
	Entry.Up = Point.Up;
	Entry.Profile = Road->Profile;
	Entry.bReverseProfile = bStart;
	return true;
}

void FZoneRoadNetwork::UpdateJunctionsOf(const FZoneRoadId Road)
{
	for (TPair<FZoneRoadId, FZoneRoad>& Junction : Roads)
	{
		TArray<FZoneRoadJunctionEntry>& Entries = Junction.Value.Entries;
		if (!Entries.ContainsByPredicate([Road](const FZoneRoadJunctionEntry& Entry) { return Entry.Road.Road == Road; }))
		{
			continue;
		}
		Entries.RemoveAll([this, Road](FZoneRoadJunctionEntry& Entry) { return Entry.Road.Road == Road && !UpdateEntry(Entry); });
		Changed.Add(Junction.Key);
	}
}

void FZoneRoadNetwork::ReplaceEnd(const FZoneRoadEndRef& From, const FZoneRoadEndRef& To)
{
	for (TPair<FZoneRoadId, FZoneRoad>& Junction : Roads)
	{
		for (FZoneRoadJunctionEntry& Entry : Junction.Value.Entries)
		{
			if (Entry.Road == From)
			{
				Entry.Road = To;
				Changed.Add(Junction.Key);
			}
		}
	}
}
