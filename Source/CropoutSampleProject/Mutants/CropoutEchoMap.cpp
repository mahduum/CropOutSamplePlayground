#include "Mutants/CropoutEchoMap.h"
#include "Mutants/CropoutTunnelNetwork.h"

namespace
{
	/** A mutant closer than this to the end of a segment does not split it. */
	constexpr double MinPieceLength = 1.0;

	/** In a sharper bend (cosine) the cross section would lie almost along the tunnel: then it is taken straight across. */
	constexpr double MinNormalCosine = 0.3;

	struct FTunnelEdge
	{
		int32 From = INDEX_NONE;
		int32 To = INDEX_NONE;
	};

	/** Where a mutant is in the tunnels. */
	struct FTunnelPlace
	{
		int32 Edge = INDEX_NONE;
		/** 0 at the beginning of the edge, 1 at its end. */
		double Along = 0.0;
		/** To the wall of the tunnel. 0 inside. */
		double WayIn = 0.0;
	};

	struct FOpenPoint
	{
		float Distance;
		int32 Node;
		bool operator<(const FOpenPoint& Other) const { return Distance < Other.Distance; }
	};

	/** The tunnels with the hole as one more point. */
	struct FTunnelGraph
	{
		const FCropoutTunnelNetwork& Network;
		const FCropoutTunnelHole& Hole;
		int32 HoleNode;
		TArray<FTunnelEdge> Edges;

		FTunnelGraph(const FCropoutTunnelNetwork& InNetwork, const FCropoutTunnelHole& InHole)
			: Network(InNetwork), Hole(InHole)
		{
			const FCropoutTunnelRecord& Record = Network.GetRecord();
			HoleNode = Record.Nodes.IsValidIndex(Hole.Node) ? Record.Nodes.Num() : INDEX_NONE;
			Edges.Reserve(Record.Nodes.Num() + Record.Links.Num());
			for (int32 Node = 1; Node < Record.Nodes.Num(); ++Node)
			{
				Edges.Add({Record.Nodes[Node].Parent, Node});
			}
			for (const FCropoutTunnelLink& Link : Record.Links)
			{
				Edges.Add({Link.From, Link.To});
			}
			if (HoleNode != INDEX_NONE)
			{
				Edges.Add({Hole.Node, HoleNode});
			}
		}

		int32 Num() const { return Network.GetRecord().Nodes.Num() + (HoleNode != INDEX_NONE ? 1 : 0); }

		const FVector& GetLocation(const int32 Node) const
		{
			return Node == HoleNode ? Hole.Location : Network.GetRecord().Nodes[Node].Location;
		}

		template<typename FunctionType>
		void ForEachNeighbour(const int32 Node, FunctionType&& Function) const
		{
			if (Node == HoleNode)
			{
				Function(Hole.Node);
				return;
			}
			for (const int32 Next : Network.GetNeighbours(Node))
			{
				Function(Next);
			}
			if (HoleNode != INDEX_NONE && Node == Hole.Node)
			{
				Function(HoleNode);
			}
		}

		/** Normal of the cross section at Node, for the edge between Node and Other, in the direction of Forward. */
		FVector GetNormal(const int32 Node, const int32 Other, const FVector& Forward) const
		{
			// Like the mesh: in the middle of a tunnel halfway between its two segments, at forks and ends straight across.
			if (Node == HoleNode || Other == HoleNode || Network.GetNeighbours(Node).Num() != 2)
			{
				return Forward;
			}
			const TConstArrayView<int32> Neighbours = Network.GetNeighbours(Node);
			FVector Normal = (GetLocation(Neighbours[0]) - GetLocation(Neighbours[1])).GetSafeNormal();
			Normal *= Normal.Dot(Forward) < 0.0 ? -1.0 : 1.0;
			return Normal.Dot(Forward) >= MinNormalCosine ? Normal : Forward;
		}
	};
}

void FCropoutEchoMap::Build(const FCropoutTunnelNetwork& Network, const FCropoutTunnelHole& Hole, const TConstArrayView<FVector> Mutants,
	const float TunnelRadius, const float NestRadius, const float Range)
{
	using namespace CropoutEcho;
	Segments.Reset();
	bTooMany = false;
	for (float& Distance : NestDistance)
	{
		Distance = OutOfReach;
	}
	if (!Network.HasNest())
	{
		return;
	}
	const FTunnelGraph Graph(Network, Hole);
	const int32 NumMutants = FMath::Min(Mutants.Num(), MaxMutants);
	const int32 NumNodes = Graph.Num();

	// 1. For every mutant the way to all points within its range.
	TArray<FTunnelPlace, TInlineAllocator<MaxMutants>> Places;
	Places.SetNum(NumMutants);
	TArray<float> Distances;
	Distances.Init(OutOfReach, NumMutants * NumNodes);
	TArray<FOpenPoint> Open;
	for (int32 Mutant = 0; Mutant < NumMutants; ++Mutant)
	{
		FTunnelPlace& Place = Places[Mutant];
		const TArrayView<float> ToNode(&Distances[Mutant * NumNodes], NumNodes);
		const auto Reach = [&ToNode, &Open](const int32 Node, const double Distance)
		{
			if (Distance < ToNode[Node])
			{
				ToNode[Node] = static_cast<float>(Distance);
				Open.HeapPush({ToNode[Node], Node});
			}
		};
		Open.Reset();
		double Best = TNumericLimits<double>::Max();
		for (int32 Edge = 0; Edge < Graph.Edges.Num(); ++Edge)
		{
			const FVector& From = Graph.GetLocation(Graph.Edges[Edge].From);
			const FVector& To = Graph.GetLocation(Graph.Edges[Edge].To);
			const FVector Nearest = FMath::ClosestPointOnSegment(Mutants[Mutant], From, To);
			const double Distance = FVector::Dist(Mutants[Mutant], Nearest);
			if (Distance < Best)
			{
				Best = Distance;
				Place.Edge = Edge;
				Place.Along = FVector::Dist(From, Nearest) / FMath::Max(FVector::Dist(From, To), UE_DOUBLE_SMALL_NUMBER);
			}
		}
		if (Place.Edge == INDEX_NONE)
		{
			// Nothing but the nest so far.
			Reach(0, FVector::Dist(Mutants[Mutant], Graph.GetLocation(0)));
		}
		else
		{
			const FTunnelEdge& Edge = Graph.Edges[Place.Edge];
			const FVector Nearest = FMath::Lerp(Graph.GetLocation(Edge.From), Graph.GetLocation(Edge.To), Place.Along);
			const double Hall = FMath::Square<double>(NestRadius) - FVector::DistSquared(Nearest, Graph.GetLocation(0));
			Place.WayIn = FMath::Max(Best - FMath::Max<double>(TunnelRadius, FMath::Sqrt(FMath::Max(Hall, 0.0))), 0.0);
			if (Place.WayIn > Range)
			{
				Place.Edge = INDEX_NONE;
				continue;
			}
			const double Length = FVector::Dist(Graph.GetLocation(Edge.From), Graph.GetLocation(Edge.To));
			Reach(Edge.From, Place.WayIn + Place.Along * Length);
			Reach(Edge.To, Place.WayIn + (1.0 - Place.Along) * Length);
		}
		while (!Open.IsEmpty())
		{
			FOpenPoint Current;
			Open.HeapPop(Current, EAllowShrinking::No);
			// One point beyond the range is included: the far end of a segment that begins inside.
			if (Current.Distance > ToNode[Current.Node] || Current.Distance > Range)
			{
				continue;
			}
			Graph.ForEachNeighbour(Current.Node, [&](const int32 Next)
			{
				Reach(Next, Current.Distance + FVector::Dist(Graph.GetLocation(Current.Node), Graph.GetLocation(Next)));
			});
		}
		NestDistance[Mutant] = ToNode[0];
	}

	// 2. The segments. Where a mutant stands its segment is split: the way to it gets longer in both directions from there.
	TArray<TPair<float, int32>> Order;
	TArray<FCropoutEchoSegment> All;
	for (int32 EdgeIndex = 0; EdgeIndex < Graph.Edges.Num(); ++EdgeIndex)
	{
		const FTunnelEdge& Edge = Graph.Edges[EdgeIndex];
		const FVector& From = Graph.GetLocation(Edge.From);
		const FVector& To = Graph.GetLocation(Edge.To);
		const double Length = FVector::Dist(From, To);
		if (Length < MinPieceLength)
		{
			continue;
		}
		TArray<double, TInlineAllocator<MaxMutants + 2>> Cuts = {0.0, 1.0};
		bool bReached = false;
		for (int32 Mutant = 0; Mutant < NumMutants; ++Mutant)
		{
			bReached |= Places[Mutant].Edge == EdgeIndex
				|| FMath::Min(Distances[Mutant * NumNodes + Edge.From], Distances[Mutant * NumNodes + Edge.To]) <= Range;
			if (Places[Mutant].Edge == EdgeIndex)
			{
				Cuts.Add(Places[Mutant].Along);
			}
		}
		if (!bReached)
		{
			continue;
		}
		const auto GetWay = [&](const int32 Mutant, const double Along)
		{
			double Distance = FMath::Min3<double>(OutOfReach, Distances[Mutant * NumNodes + Edge.From] + Along * Length,
				Distances[Mutant * NumNodes + Edge.To] + (1.0 - Along) * Length);
			if (Places[Mutant].Edge == EdgeIndex)
			{
				Distance = FMath::Min(Distance, Places[Mutant].WayIn + FMath::Abs(Along - Places[Mutant].Along) * Length);
			}
			return Distance;
		};
		Cuts.Sort();
		// In a loop a mutant reaches the segment from both ends: it is split where the two ways meet.
		for (int32 Cut = Cuts.Num() - 1; Cut > 0; --Cut)
		{
			const double PieceLength = (Cuts[Cut] - Cuts[Cut - 1]) * Length;
			for (int32 Mutant = 0; Mutant < NumMutants; ++Mutant)
			{
				const double A = GetWay(Mutant, Cuts[Cut - 1]);
				const double B = GetWay(Mutant, Cuts[Cut]);
				if (FMath::Max(A, B) < OutOfReach && PieceLength - FMath::Abs(A - B) > 2.0 * MinPieceLength)
				{
					Cuts.Add(Cuts[Cut - 1] + 0.5 * (PieceLength + B - A) / Length);
				}
			}
		}
		Cuts.Sort();
		const FVector Forward = (To - From) / Length;
		const FVector FromNormal = Graph.GetNormal(Edge.From, Edge.To, Forward);
		const FVector ToNormal = Graph.GetNormal(Edge.To, Edge.From, Forward);
		const auto FillEnd = [&](const double Along, FVector& OutLocation, FVector& OutNormal, FDistances& OutDistance)
		{
			OutLocation = FMath::Lerp(From, To, Along);
			OutNormal = FMath::Lerp(FromNormal, ToNormal, Along).GetSafeNormal();
			for (int32 Mutant = 0; Mutant < MaxMutants; ++Mutant)
			{
				OutDistance[Mutant] = Mutant < NumMutants ? static_cast<float>(GetWay(Mutant, Along)) : OutOfReach;
			}
		};
		double Before = 0.0;
		for (int32 Cut = 1; Cut < Cuts.Num(); ++Cut)
		{
			const bool bLast = Cut == Cuts.Num() - 1;
			if (!bLast && ((Cuts[Cut] - Before) * Length < MinPieceLength || (1.0 - Cuts[Cut]) * Length < MinPieceLength))
			{
				continue;
			}
			FCropoutEchoSegment& Segment = All.AddDefaulted_GetRef();
			FillEnd(Before, Segment.From, Segment.FromNormal, Segment.FromDistance);
			FillEnd(Cuts[Cut], Segment.To, Segment.ToNormal, Segment.ToDistance);
			Before = Cuts[Cut];
			float Nearest = OutOfReach;
			for (int32 Mutant = 0; Mutant < NumMutants; ++Mutant)
			{
				Nearest = FMath::Min3(Nearest, Segment.FromDistance[Mutant], Segment.ToDistance[Mutant]);
			}
			Order.Emplace(Nearest, All.Num() - 1);
		}
	}
	Order.Sort([](const TPair<float, int32>& A, const TPair<float, int32>& B) { return A.Key < B.Key; });
	bTooMany = Order.Num() > MaxSegments;
	for (int32 Index = 0; Index < FMath::Min(Order.Num(), MaxSegments); ++Index)
	{
		Segments.Add(All[Order[Index].Value]);
	}
}
