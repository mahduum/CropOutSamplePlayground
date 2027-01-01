#include "Mutants/CropoutTunnelNetwork.h"
#include "Algo/Reverse.h"
#include "Mutants/CropoutLandMap.h"

namespace
{
	/** Rounds the corners that the grid of the land map leaves in a path. */
	constexpr int32 SmoothingPasses = 4;

	/**
	 * Two points this many join distances apart along the tunnel belong to the same bit of tunnel. Without it a tunnel would
	 * join itself, or the one it has just branched off from.
	 */
	constexpr float SameTunnelFactor = 3.f;

	double DistanceToSegment2D(const FVector& Point, const FVector& A, const FVector& B)
	{
		return FMath::PointDistToSegment(FVector(Point.X, Point.Y, 0.0), FVector(A.X, A.Y, 0.0), FVector(B.X, B.Y, 0.0));
	}

	/** Points at equal distances along a line, without its first point and with its last. */
	TArray<FVector> Resample(TConstArrayView<FVector> Line, const double Spacing)
	{
		double Length = 0.0;
		for (int32 Index = 1; Index < Line.Num(); ++Index)
		{
			Length += FVector::Dist2D(Line[Index - 1], Line[Index]);
		}
		const int32 Count = FMath::Max(FMath::RoundToInt32(Length / Spacing), 1);
		const double Step = Length / Count;
		TArray<FVector> Points;
		Points.Reserve(Count);
		double Walked = 0.0;
		for (int32 Index = 1; Index < Line.Num(); ++Index)
		{
			const double Part = FVector::Dist2D(Line[Index - 1], Line[Index]);
			while (Points.Num() < Count - 1 && (Points.Num() + 1) * Step <= Walked + Part)
			{
				Points.Add(FMath::Lerp(Line[Index - 1], Line[Index], ((Points.Num() + 1) * Step - Walked) / Part));
			}
			Walked += Part;
		}
		Points.Add(Line.Last());
		return Points;
	}
}

void FCropoutTunnelNetwork::PlaceNest(const FVector& Location, const int32 Seed)
{
	Record = FCropoutTunnelRecord();
	Record.Seed = Seed;
	Neighbours.Reset();
	AddNode(Location, INDEX_NONE);
}

bool FCropoutTunnelNetwork::Load(const FCropoutTunnelRecord& InRecord)
{
	Record = FCropoutTunnelRecord();
	Neighbours.Reset();

	// A save can come from another version of the game. Everything that is used as an index is checked here, once.
	const TArray<FCropoutTunnelNode>& Nodes = InRecord.Nodes;
	bool bValid = !Nodes.IsEmpty() && Nodes[0].Parent == INDEX_NONE;
	for (int32 Node = 1; Node < Nodes.Num() && bValid; ++Node)
	{
		bValid = Nodes[Node].Parent >= 0 && Nodes[Node].Parent < Node;
	}
	for (const FCropoutTunnelLink& Link : InRecord.Links)
	{
		bValid &= Nodes.IsValidIndex(Link.From) && Nodes.IsValidIndex(Link.To);
	}
	for (const FCropoutTunnelDig& Dig : InRecord.Digs)
	{
		bValid &= Nodes.IsValidIndex(Dig.StartNode) && Nodes.IsValidIndex(Dig.EndNode) && !Dig.Path.IsEmpty();
	}
	if (!bValid)
	{
		return false;
	}

	Record = InRecord;
	Neighbours.SetNum(Nodes.Num());
	for (int32 Node = 1; Node < Nodes.Num(); ++Node)
	{
		AddNeighbours(Node, Record.Nodes[Node].Parent);
	}
	for (const FCropoutTunnelLink& Link : Record.Links)
	{
		AddNeighbours(Link.From, Link.To);
	}
	return true;
}

int32 FCropoutTunnelNetwork::AddNode(const FVector& Location, const int32 Parent)
{
	FCropoutTunnelNode Node;
	Node.Location = Location;
	Node.Parent = Parent;
	if (Parent != INDEX_NONE)
	{
		const FCropoutTunnelNode& From = Record.Nodes[Parent];
		Node.Distance = From.Distance + static_cast<float>(FVector::Dist(From.Location, Location));
	}
	const int32 Index = Record.Nodes.Add(Node);
	Neighbours.AddDefaulted();
	if (Parent != INDEX_NONE)
	{
		AddNeighbours(Index, Parent);
	}
	return Index;
}

void FCropoutTunnelNetwork::AddNeighbours(const int32 A, const int32 B)
{
	Neighbours[A].Add(B);
	Neighbours[B].Add(A);
}

void FCropoutTunnelNetwork::Connect(const int32 A, const int32 B)
{
	FCropoutTunnelLink Link;
	Link.From = A;
	Link.To = B;
	Record.Links.Add(Link);
	AddNeighbours(A, B);
}

ECropoutDigResult FCropoutTunnelNetwork::DigTowards(const FVector& Target, const FCropoutLandMap& Land, const FCropoutTunnelSettings& Settings)
{
	if (!HasNest() || !Land.IsValid())
	{
		return ECropoutDigResult::NoWay;
	}
	if (GetDistance2D(Target) <= Settings.SegmentLength)
	{
		return ECropoutDigResult::AlreadyThere;
	}
	for (const FCropoutTunnelDig& Dig : Record.Digs)
	{
		if (FVector::Dist2D(Dig.Target, Target) <= Settings.JoinDistance)
		{
			return ECropoutDigResult::AlreadyThere;
		}
	}
	for (const FVector& Other : Record.Waiting)
	{
		if (FVector::Dist2D(Other, Target) <= Settings.JoinDistance)
		{
			return ECropoutDigResult::AlreadyThere;
		}
	}
	if (Record.Digs.Num() + Record.Waiting.Num() >= FMath::Max(Settings.MaxDigs, 1))
	{
		return ECropoutDigResult::TooManyDigs;
	}

	TMap<int32, int32> NodeByCell;
	TArray<int32> Sources;
	for (int32 Node = 0; Node < Record.Nodes.Num(); ++Node)
	{
		const int32 Cell = Land.GetCell(Record.Nodes[Node].Location);
		if (Cell != INDEX_NONE && !NodeByCell.Contains(Cell))
		{
			NodeByCell.Add(Cell, Node);
			Sources.Add(Cell);
		}
	}
	// Tunnels that are being dug count as if they were finished. Otherwise a second one to the same area would run beside the first.
	for (const FCropoutTunnelDig& Dig : Record.Digs)
	{
		for (const FVector& Point : Dig.Path)
		{
			const int32 Cell = Land.GetCell(Point);
			if (Cell != INDEX_NONE && !NodeByCell.Contains(Cell))
			{
				Sources.AddUnique(Cell);
			}
		}
	}
	TArray<int32> Cells;
	if (!Land.FindPath(Sources, Target, Settings.ShoreMargin, Cells))
	{
		return ECropoutDigResult::NoWay;
	}
	if (Cells.Num() < 2)
	{
		return ECropoutDigResult::AlreadyThere; // no land is closer to it than the tunnels are, or will be
	}

	const int32* StartNode = NodeByCell.Find(Cells[0]);
	if (!StartNode)
	{
		Record.Waiting.Add(Target);
		return ECropoutDigResult::Waits;
	}

	FCropoutTunnelDig Dig;
	Dig.Target = Target;
	Dig.StartNode = *StartNode;
	Dig.EndNode = Dig.StartNode;
	PlanPath(Dig.StartNode, Cells, Land, Settings, Dig.Path);
	Record.Digs.Add(MoveTemp(Dig));
	return ECropoutDigResult::Started;
}

void FCropoutTunnelNetwork::StartWaiting(const FCropoutLandMap& Land, const FCropoutTunnelSettings& Settings)
{
	// Those that still have to wait add themselves again.
	const TArray<FVector> Targets = MoveTemp(Record.Waiting);
	Record.Waiting.Reset();
	for (const FVector& Target : Targets)
	{
		DigTowards(Target, Land, Settings);
	}
}

void FCropoutTunnelNetwork::PlanPath(const int32 StartNode, const TConstArrayView<int32> Cells, const FCropoutLandMap& Land,
	const FCropoutTunnelSettings& Settings, TArray<FVector>& OutPath) const
{
	const FVector Start = Record.Nodes[StartNode].Location;

	// 1. Straight lines instead of steps from cell to cell.
	TArray<FVector> Line;
	Line.Add(Start);
	for (int32 Index = 1; Index < Cells.Num();)
	{
		int32 Next = Index;
		while (Next + 1 < Cells.Num() && Land.IsLineInland(Line.Last(), Land.GetLocation(Cells[Next + 1]), Settings.ShoreMargin))
		{
			++Next;
		}
		Line.Add(Land.GetLocation(Cells[Next]));
		Index = Next + 1;
	}

	// 2. Points at equal distances, rounded corners, swings to the sides. A point that would come too close to the shore stays.
	TArray<FVector> Points = Resample(Line, FMath::Max(Settings.SegmentLength, 10.f));
	const auto MoveIfInland = [&Land, &Settings](FVector& Point, const FVector& To)
	{
		if (Land.IsInland(Land.GetCell(To), Settings.ShoreMargin))
		{
			Point = To;
		}
	};
	for (int32 Pass = 0; Pass < SmoothingPasses; ++Pass)
	{
		FVector Before = Start;
		for (int32 Index = 0; Index + 1 < Points.Num(); ++Index)
		{
			const FVector Old = Points[Index];
			MoveIfInland(Points[Index], (Before + Old * 2.0 + Points[Index + 1]) * 0.25);
			Before = Old;
		}
	}
	const TArray<FVector> Course = Points;
	const float SeedOffset = static_cast<float>(FRandomStream(Record.Seed).FRandRange(0.0, 1000.0));
	const float NoiseScale = 1.f / FMath::Max(Settings.WanderLength, 1.f);
	for (int32 Index = 0; Index + 1 < Course.Num(); ++Index)
	{
		const FVector Direction = (Course[Index + 1] - (Index > 0 ? Course[Index - 1] : Start)).GetSafeNormal2D();
		const double Along = static_cast<double>(Index + 1) / Course.Num();
		const FVector2D NoiseAt = FVector2D(Course[Index]) * NoiseScale + FVector2D(SeedOffset);
		const double Swing = FMath::PerlinNoise2D(NoiseAt) * FMath::Sin(Along * UE_DOUBLE_PI) * Settings.Wander;
		MoveIfInland(Points[Index], Course[Index] + FVector(-Direction.Y, Direction.X, 0.0) * Swing);
	}

	// 3. Depth below the surface, not steeper than allowed. The noise depends on the place, so tunnels that meet are at about
	// the same depth.
	double Height = Start.Z;
	FVector Before = Start;
	for (FVector& Point : Points)
	{
		const FVector2D NoiseAt = FVector2D(Point) * NoiseScale - FVector2D(SeedOffset);
		const double Wanted = Land.GetLocation(Land.GetCell(Point)).Z - Settings.Depth + FMath::PerlinNoise2D(NoiseAt) * Settings.DepthVariation;
		const double MaxStep = FVector::Dist2D(Before, Point) * Settings.MaxSlope;
		Height = FMath::Clamp(Wanted, Height - MaxStep, Height + MaxStep);
		Point.Z = Height;
		Before = Point;
	}
	OutPath = MoveTemp(Points);
}

void FCropoutTunnelNetwork::Advance(const float Length, const FCropoutTunnelSettings& Settings, FCropoutDigChanges& OutChanges)
{
	for (int32 DigIndex = Record.Digs.Num() - 1; DigIndex >= 0; --DigIndex)
	{
		FCropoutTunnelDig& Dig = Record.Digs[DigIndex];
		Dig.Progress += Length;
		bool bEnded = false;
		while (!bEnded)
		{
			const float ToNext = static_cast<float>(FVector::Dist(Record.Nodes[Dig.EndNode].Location, Dig.Path[0]));
			if (Dig.Progress < ToNext)
			{
				break;
			}
			Dig.Progress -= ToNext;
			Dig.EndNode = AddNode(Dig.Path[0], Dig.EndNode);
			Dig.Path.RemoveAt(0);
			OutChanges.bGrown = true;
			bEnded = Dig.Path.IsEmpty();

			const int32 Other = FindPointToJoin(Dig.EndNode, Settings.JoinDistance);
			if (Other != INDEX_NONE)
			{
				FCropoutTunnelLink Link;
				Link.From = Dig.EndNode;
				Link.To = Other;
				Record.Links.Add(Link);
				AddNeighbours(Link.From, Link.To);
				if (!bEnded)
				{
					OutChanges.UnreachedTargets.Add(Dig.Target);
				}
				bEnded = true;
			}
		}
		if (bEnded)
		{
			OutChanges.Finished.Add(Dig);
			Record.Digs.RemoveAt(DigIndex);
		}
	}
}

int32 FCropoutTunnelNetwork::FindPointToJoin(const int32 Node, const float JoinDistance) const
{
	// Every point that is near along the tunnel, however it branches.
	TMap<int32, float> Same;
	TArray<int32> Open;
	Same.Add(Node, 0.f);
	Open.Add(Node);
	const float SameTunnelLength = JoinDistance * SameTunnelFactor;
	while (!Open.IsEmpty())
	{
		const int32 Current = Open.Pop(EAllowShrinking::No);
		const float Length = Same[Current];
		for (const int32 Next : Neighbours[Current])
		{
			const float NextLength = Length + static_cast<float>(FVector::Dist(Record.Nodes[Current].Location, Record.Nodes[Next].Location));
			const float* Known = Same.Find(Next);
			// One point beyond the limit is included: the far end of a segment that begins inside.
			if (Length <= SameTunnelLength && (!Known || NextLength < *Known))
			{
				Same.Add(Next, NextLength);
				Open.Add(Next);
			}
		}
	}

	const FVector& Location = Record.Nodes[Node].Location;
	int32 Best = INDEX_NONE;
	double BestDistance = FMath::Square(static_cast<double>(JoinDistance));
	for (int32 Other = 0; Other < Record.Nodes.Num(); ++Other)
	{
		const double Distance = FVector::DistSquared(Location, Record.Nodes[Other].Location);
		if (Distance <= BestDistance && !Same.Contains(Other))
		{
			Best = Other;
			BestDistance = Distance;
		}
	}
	return Best;
}

double FCropoutTunnelNetwork::GetDistance2D(const FVector& Location) const
{
	if (!HasNest())
	{
		return -1.0;
	}
	double Best = FVector::Dist2D(Location, Record.Nodes[0].Location);
	for (int32 Node = 1; Node < Record.Nodes.Num(); ++Node)
	{
		Best = FMath::Min(Best, DistanceToSegment2D(Location, Record.Nodes[Node].Location, Record.Nodes[Record.Nodes[Node].Parent].Location));
	}
	return Best;
}

void FCropoutTunnelNetwork::FindRoute(const int32 Node, TArray<int32>& OutNodes) const
{
	OutNodes.Reset();
	if (!Record.Nodes.IsValidIndex(Node))
	{
		return;
	}
	// Dijkstra from the nest. Links between tunnels can make the way shorter than along the parents.
	struct FOpen
	{
		double Distance;
		int32 Node;
		bool operator<(const FOpen& Other) const { return Distance < Other.Distance; }
	};
	TArray<double> Distances;
	Distances.Init(TNumericLimits<double>::Max(), Record.Nodes.Num());
	TArray<int32> Before;
	Before.Init(INDEX_NONE, Record.Nodes.Num());
	TArray<FOpen> Open;
	Distances[0] = 0.0;
	Open.HeapPush({0.0, 0});
	while (!Open.IsEmpty())
	{
		FOpen Current;
		Open.HeapPop(Current, EAllowShrinking::No);
		if (Current.Node == Node)
		{
			break;
		}
		if (Current.Distance > Distances[Current.Node])
		{
			continue;
		}
		for (const int32 Next : Neighbours[Current.Node])
		{
			const double Distance = Current.Distance + FVector::Dist(Record.Nodes[Current.Node].Location, Record.Nodes[Next].Location);
			if (Distance < Distances[Next])
			{
				Distances[Next] = Distance;
				Before[Next] = Current.Node;
				Open.HeapPush({Distance, Next});
			}
		}
	}
	for (int32 At = Node; At != INDEX_NONE; At = Before[At])
	{
		OutNodes.Add(At);
	}
	Algo::Reverse(OutNodes);
}

void FCropoutTunnelNetwork::GetDugPoints(const FCropoutTunnelDig& Dig, TArray<int32>& OutNodes) const
{
	OutNodes.Reset();
	for (int32 Node = Dig.EndNode; Node != INDEX_NONE; Node = Record.Nodes[Node].Parent)
	{
		OutNodes.Add(Node);
		if (Node == Dig.StartNode)
		{
			break;
		}
	}
	Algo::Reverse(OutNodes);
}

void FCropoutTunnelNetwork::GetFinishedRuns(TArray<TArray<int32>>& OutRuns) const
{
	OutRuns.Reset();
	TBitArray<> Growing(false, Record.Nodes.Num());
	TArray<int32> Dug;
	for (const FCropoutTunnelDig& Dig : Record.Digs)
	{
		GetDugPoints(Dig, Dug);
		for (int32 Index = 1; Index < Dug.Num(); ++Index) // the first one belongs to the tunnel it branched off from
		{
			Growing[Dug[Index]] = true;
		}
	}
	// A point continues the run of its parent if no other point has done so. Otherwise it starts a run at its parent. Parents
	// come before their children, so one pass is enough.
	TMap<int32, int32> RunByEnd;
	for (int32 Node = 1; Node < Record.Nodes.Num(); ++Node)
	{
		if (Growing[Node])
		{
			continue;
		}
		const int32 Parent = Record.Nodes[Node].Parent;
		int32 Run = INDEX_NONE;
		if (!RunByEnd.RemoveAndCopyValue(Parent, Run))
		{
			Run = OutRuns.Add({Parent});
		}
		OutRuns[Run].Add(Node);
		RunByEnd.Add(Node, Run);
	}
}
