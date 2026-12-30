#include "ZoneRoadCurve.h"
#include "Algo/BinarySearch.h"
#include "Algo/Reverse.h"

namespace UE::ZoneGraphRegions
{
constexpr int32 LengthSteps = 32;

double GetCurveLength(TConstArrayView<FZoneRoadPoint> Points)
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

bool IsValidCurve(TConstArrayView<FZoneRoadPoint> Points)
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

void Cut(TConstArrayView<FZoneRoadPoint> Points, const int32 Segment, const float Time, TArray<FZoneRoadPoint>& OutBefore, TArray<FZoneRoadPoint>& OutAfter)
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

bool Trim(TArray<FZoneRoadPoint>& Points, const double Distance, const EZoneRoadEnd End)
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

void ReversePoints(TArray<FZoneRoadPoint>& Points)
{
	Algo::Reverse(Points);
	for (FZoneRoadPoint& Point : Points)
	{
		Swap(Point.InControl, Point.OutControl);
	}
}

static TArray<FZoneRoadPoint> MovePointsSideways(const TArray<FZoneRoadPoint>& Points, const double Distance)
{
	TArray<FZoneRoadPoint> Result = Points;
	const int32 Last = Points.Num() - 1;
	const auto GetDirection = [](const FVector& Position, const FVector& Control, const FVector& FarControl, const FVector& Far)
	{
		const FVector Fallback = (FarControl - Position).GetSafeNormal(UE_SMALL_NUMBER, (Far - Position).GetSafeNormal());
		return Control.GetSafeNormal(UE_SMALL_NUMBER, Fallback);
	};
	for (int32 Index = 0; Index <= Last; ++Index)
	{
		const FZoneRoadPoint& Point = Points[Index];
		FVector Leaving = FVector::ZeroVector;
		FVector Arriving = FVector::ZeroVector;
		if (Index < Last)
		{
			const FZoneRoadPoint& Next = Points[Index + 1];
			Leaving = GetDirection(Point.Position, Point.OutControl, Next.Position + Next.InControl, Next.Position);
		}
		if (Index > 0)
		{
			const FZoneRoadPoint& Previous = Points[Index - 1];
			Arriving = -GetDirection(Point.Position, Point.InControl, Previous.Position + Previous.OutControl, Previous.Position);
		}
		Leaving = Index < Last ? Leaving : Arriving;
		Arriving = Index > 0 ? Arriving : Leaving;
		const FVector Middle = (Leaving + Arriving).GetSafeNormal(UE_SMALL_NUMBER, Leaving);
		const FVector Right = FVector::CrossProduct(Point.Up, Middle).GetSafeNormal();
		Result[Index].Position += Right * (Distance / FMath::Max(0.5, FVector::DotProduct(Middle, Leaving))); // corners stay sharp
	}

	// Controls grow or shrink with their curve
	for (int32 Index = 0; Index < Last; ++Index)
	{
		const double Scale = FVector::Dist(Result[Index].Position, Result[Index + 1].Position)
			/ FMath::Max(UE_DOUBLE_KINDA_SMALL_NUMBER, FVector::Dist(Points[Index].Position, Points[Index + 1].Position));
		Result[Index].OutControl = Points[Index].OutControl * Scale;
		Result[Index + 1].InControl = Points[Index + 1].InControl * Scale;
	}
	return Result;
}

TArray<FZoneRoadPoint> MoveSideways(TArray<FZoneRoadPoint> Points, const double Distance)
{
	constexpr double MaxError = 2.0;
	constexpr int32 MaxRounds = 4;
	const FZoneRoadPath Path(Points);
	for (int32 Round = 0;; ++Round)
	{
		TArray<FZoneRoadPoint> Moved = MovePointsSideways(Points, Distance);
		if (Round == MaxRounds)
		{
			return Moved;
		}
		bool bCut = false;
		for (int32 Index = Points.Num() - 2; Index >= 0; --Index) // backwards, because cutting adds points behind
		{
			const FCurve Curve(Moved[Index], Moved[Index + 1]);
			double Error = 0.0;
			for (const float Time : {0.25f, 0.5f, 0.75f})
			{
				const FVector Place = Curve.Eval(Time);
				Error = FMath::Max(Error, FMath::Abs(FVector::Dist(Path.GetPosition(Path.FindNearest(Place)), Place) - FMath::Abs(Distance)));
			}
			if (Error > MaxError && !(Points[Index].OutControl.IsNearlyZero() && Points[Index + 1].InControl.IsNearlyZero()))
			{
				TArray<FZoneRoadPoint> Before, After;
				Cut(Points, Index, 0.5f, Before, After);
				Before.Append(After.GetData() + 1, After.Num() - 1);
				Points = MoveTemp(Before);
				bCut = true;
			}
		}
		if (!bCut)
		{
			return Moved;
		}
	}
}

FZoneRoadPoint JoinPoints(const FZoneRoadPoint& Last, const FZoneRoadPoint& First)
{
	return FZoneRoadPoint((Last.Position + First.Position) * 0.5, Last.InControl, First.OutControl, (Last.Up + First.Up).GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector));
}

bool Meet(const FZoneRoadPoint& A, const FZoneRoadPoint& B)
{
	return FVector::DistSquared(A.Position, B.Position) < FMath::Square(MergeDistance);
}
}

FZoneRoadPath::FZoneRoadPath(TConstArrayView<FZoneRoadPoint> Points)
{
	using namespace UE::ZoneGraphRegions;
	if (Points.IsEmpty())
	{
		return;
	}
	Positions.Add(Points[0].Position);
	Distances.Add(0.0);
	for (int32 Index = 0; Index + 1 < Points.Num(); ++Index)
	{
		const FCurve Curve(Points[Index], Points[Index + 1]);
		for (int32 Step = 1; Step <= LengthSteps; ++Step)
		{
			const FVector Next = Curve.Eval(static_cast<float>(Step) / LengthSteps);
			Distances.Add(Distances.Last() + FVector::Dist(Positions.Last(), Next));
			Positions.Add(Next);
		}
	}
	Bounds = FBox(Positions);
}

int32 FZoneRoadPath::FindChord(const double Along, double& OutTime) const
{
	const int32 Chord = FMath::Clamp(Algo::UpperBound(Distances, Along) - 1, 0, Positions.Num() - 2);
	OutTime = FMath::Clamp((Along - Distances[Chord]) / FMath::Max(Distances[Chord + 1] - Distances[Chord], UE_DOUBLE_SMALL_NUMBER), 0.0, 1.0);
	return Chord;
}

FVector FZoneRoadPath::GetPosition(const double Along) const
{
	double Time;
	const int32 Chord = FindChord(Along, Time);
	return FMath::Lerp(Positions[Chord], Positions[Chord + 1], Time);
}

FVector FZoneRoadPath::GetDirection(const double Along) const
{
	double Time;
	const int32 Chord = FindChord(Along, Time);
	return (Positions[Chord + 1] - Positions[Chord]).GetSafeNormal();
}

void FZoneRoadPath::FindCurve(const double Along, int32& OutSegment, float& OutTime) const
{
	using namespace UE::ZoneGraphRegions;
	double Time;
	const int32 Chord = FindChord(Along, Time);
	OutSegment = Chord / LengthSteps;
	OutTime = static_cast<float>((Chord % LengthSteps + Time) / LengthSteps);
}

double FZoneRoadPath::FindNearest(const FVector& Position) const
{
	double Best = 0.0;
	double BestSquared = UE_DOUBLE_BIG_NUMBER;
	for (int32 Index = 0; Index + 1 < Positions.Num(); ++Index)
	{
		const FVector Closest = FMath::ClosestPointOnSegment(Position, Positions[Index], Positions[Index + 1]);
		const double Squared = FVector::DistSquared(Closest, Position);
		if (Squared < BestSquared)
		{
			BestSquared = Squared;
			Best = Distances[Index] + FVector::Dist(Positions[Index], Closest);
		}
	}
	return Best;
}
