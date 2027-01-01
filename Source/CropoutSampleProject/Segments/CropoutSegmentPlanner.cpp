#include "Segments/CropoutSegmentPlanner.h"
#include "Algo/Reverse.h"

using namespace CropoutSegments;

namespace
{
	void Stop(FCropoutSegmentPlan& Plan, const ECropoutSegmentProblem Problem, const FIntVector& Place)
	{
		if (Plan.Problem == ECropoutSegmentProblem::None) // the first one is the one to solve first
		{
			Plan.Problem = Problem;
			Plan.ProblemPlace = Place;
		}
	}

	/** The wanted option if it is possible, otherwise the first possible one. */
	int32 Choose(const TArray<FCropoutSegmentOption>& Options, const TOptional<ECropoutSegmentChoice>& Wanted)
	{
		const auto IsPossible = [](const FCropoutSegmentOption& Option) { return Option.Problem == ECropoutSegmentProblem::None; };
		const int32 Found = Wanted.IsSet()
			? Options.IndexOfByPredicate([&](const FCropoutSegmentOption& Option) { return Option.Choice == Wanted.GetValue() && IsPossible(Option); }) : INDEX_NONE;
		return Found != INDEX_NONE ? Found : Options.IndexOfByPredicate(IsPossible);
	}

	FCropoutSegmentCell MakeCell(const FIntVector& Place, const FIntVector& From, const ECropoutDigger Digger, const FCropoutSegmentGround& Ground)
	{
		FCropoutSegmentCell Cell;
		Cell.Place = Place;
		Cell.From = From;
		Cell.Digger = Digger;
		Cell.bFlooded = Ground.IsFlooded && Ground.IsFlooded(Place);
		return Cell;
	}

	void PlanCorridor(const FCropoutSegmentNetwork& Network, const FCropoutSegmentDrawing& Drawing, const FCropoutSegmentGround& Ground, FCropoutSegmentPlan& Plan)
	{
		const FCropoutSegmentCell* Start = Network.Find(Drawing.From);
		if (!Start)
		{
			return Stop(Plan, ECropoutSegmentProblem::NoTunnelHere, Drawing.From);
		}
		Plan.Existing.Add(Drawing.From);
		if (Start->bFlooded)
		{
			return Stop(Plan, ECropoutSegmentProblem::Flooded, Drawing.From);
		}
		const FIntVector Distance = Drawing.To - Drawing.From;
		if (Distance.Z != 0 || (Distance.X != 0 && Distance.Y != 0))
		{
			return Stop(Plan, ECropoutSegmentProblem::NotStraight, Drawing.To);
		}
		const int32 Length = FMath::Abs(Distance.X) + FMath::Abs(Distance.Y);
		if (Length == 0)
		{
			return Stop(Plan, ECropoutSegmentProblem::TooShort, Drawing.To);
		}
		if (Length > Ground.MaxLength)
		{
			return Stop(Plan, ECropoutSegmentProblem::TooLong, Drawing.To);
		}
		const ECropoutSide Direction = Distance.X > 0 ? ECropoutSide::PlusX : Distance.X < 0 ? ECropoutSide::MinusX : Distance.Y > 0 ? ECropoutSide::PlusY : ECropoutSide::MinusY;
		const FIntVector Step = GetStep(Direction);
		const auto HasLadderBetween = [&Network](const FIntVector& Place, const ECropoutSide Side)
		{
			return Network.HasLadder(Place, Side) || Network.HasLadder(Place + GetStep(Side), Opposite(Side));
		};
		const auto FindKnown = [&Network, &Ground](const FIntVector& Place)
		{
			const FCropoutSegmentCell* Cell = Network.Find(Place);
			return Cell && (!Ground.IsKnown || Ground.IsKnown(Place)) ? Cell : nullptr;
		};
		const auto AddOpening = [&Network, &Plan](const FIntVector& Place, const ECropoutSide Side)
		{
			const FCropoutSegmentCell* Cell = Network.Find(Place);
			if (!Cell || !Cell->IsOpen(Side))
			{
				Plan.Openings.Add({Place, Side});
			}
		};

		// 1. The run itself. Cells that exist are passed through.
		FIntVector Before = Drawing.From;
		for (int32 Index = 1; Index <= Length; ++Index)
		{
			const FIntVector Place = Drawing.From + Step * Index;
			if (HasLadderBetween(Before, Direction))
			{
				return Stop(Plan, ECropoutSegmentProblem::LadderInTheWay, Before);
			}
			if (Network.Find(Place))
			{
				Plan.Existing.Add(Place);
			}
			else
			{
				Plan.Cells.Add(MakeCell(Place, Before, Drawing.Digger, Ground));
				Plan.NumFlooded += Plan.Cells.Last().bFlooded ? 1 : 0;
			}
			AddOpening(Before, Direction);
			Before = Place;
		}

		// 2. Its end: only a new last cell leaves something to choose.
		const FIntVector End = Drawing.To;
		const FIntVector Ahead = End + Step;
		if (!Network.Find(End))
		{
			const ECropoutSegmentProblem JoinProblem = !FindKnown(Ahead) ? ECropoutSegmentProblem::NothingToOpen
				: HasLadderBetween(End, Direction) ? ECropoutSegmentProblem::LadderInTheWay : ECropoutSegmentProblem::None;
			Plan.EndOptions = {{ECropoutSegmentChoice::Join, JoinProblem}, {ECropoutSegmentChoice::DeadEnd, ECropoutSegmentProblem::None}};
			Plan.EndOption = Choose(Plan.EndOptions, Drawing.End);
			if (Plan.EndOptions[Plan.EndOption].Choice == ECropoutSegmentChoice::Join)
			{
				AddOpening(End, Direction);
				Plan.Existing.Add(Ahead);
			}
		}

		// 3. Its sides.
		TArray<FCropoutSegmentOpening> Sides;
		bool bLadder = false;
		for (const FCropoutSegmentCell& Cell : Plan.Cells)
		{
			for (const ECropoutSide Side : {Turn(Direction, 1), Turn(Direction, -1)})
			{
				if (FindKnown(Cell.Place + GetStep(Side)))
				{
					if (HasLadderBetween(Cell.Place, Side))
					{
						bLadder = true;
					}
					else
					{
						Sides.Add({Cell.Place, Side});
					}
				}
			}
		}
		const ECropoutSegmentProblem SideProblem = !Sides.IsEmpty() ? ECropoutSegmentProblem::None
			: bLadder ? ECropoutSegmentProblem::LadderInTheWay : ECropoutSegmentProblem::NothingToOpen;
		Plan.SideOptions = {{ECropoutSegmentChoice::OpenSides, SideProblem}, {ECropoutSegmentChoice::KeepWalls, ECropoutSegmentProblem::None}};
		Plan.SideOption = Choose(Plan.SideOptions, Drawing.Side);
		if (Plan.SideOptions[Plan.SideOption].Choice == ECropoutSegmentChoice::OpenSides)
		{
			Plan.Openings.Append(Sides);
		}
		if (Plan.Cells.IsEmpty() && Plan.Openings.IsEmpty())
		{
			return Stop(Plan, ECropoutSegmentProblem::TunnelInTheWay, Drawing.To);
		}
		Plan.StartJunction = CropoutSegmentPlanner::GetJunction(Start->Open | ToFlag(Direction));
	}

	void PlanShaft(const FCropoutSegmentNetwork& Network, const FCropoutSegmentDrawing& Drawing, const FCropoutSegmentGround& Ground, FCropoutSegmentPlan& Plan)
	{
		const bool bFromGround = Drawing.From.Z == GroundFloor;
		const FCropoutSegmentCell* Start = Network.Find(Drawing.From);
		if (!bFromGround && !Start)
		{
			return Stop(Plan, ECropoutSegmentProblem::NoTunnelHere, Drawing.From);
		}
		if (Start)
		{
			Plan.Existing.Add(Drawing.From);
			if (Start->bFlooded)
			{
				return Stop(Plan, ECropoutSegmentProblem::Flooded, Drawing.From);
			}
		}
		if (Drawing.To.X != Drawing.From.X || Drawing.To.Y != Drawing.From.Y)
		{
			return Stop(Plan, ECropoutSegmentProblem::NotStraight, Drawing.To);
		}
		const int32 Floors = Drawing.From.Z - Drawing.To.Z;
		if (Floors < 1)
		{
			return Stop(Plan, ECropoutSegmentProblem::TooShort, Drawing.To);
		}
		if (Floors > Ground.MaxLength)
		{
			return Stop(Plan, ECropoutSegmentProblem::TooLong, Drawing.To);
		}
		if (bFromGround && Ground.IsFreeForEntrance && !Ground.IsFreeForEntrance(Drawing.From))
		{
			return Stop(Plan, ECropoutSegmentProblem::GroundNotFree, Drawing.From);
		}

		// The ladder hangs on one wall from top to bottom. In the cell above that wall has to stay closed.
		for (int32 Side = 0; Side < NumSides; ++Side)
		{
			const ECropoutSide Wall = static_cast<ECropoutSide>(Side);
			const bool bTaken = Start && (Start->IsOpen(Wall) || (Start->bShaftUp && Start->LadderSide != Wall));
			Plan.SideOptions.Add({static_cast<ECropoutSegmentChoice>(static_cast<int32>(ECropoutSegmentChoice::LadderPlusX) + Side),
				bTaken ? ECropoutSegmentProblem::TunnelInTheWay : ECropoutSegmentProblem::None});
		}
		Plan.SideOption = Choose(Plan.SideOptions, Drawing.Side);
		if (Plan.SideOption == INDEX_NONE)
		{
			return Stop(Plan, ECropoutSegmentProblem::TunnelInTheWay, Drawing.From);
		}
		FIntVector Before = Drawing.From;
		for (int32 Floor = 1; Floor <= Floors; ++Floor)
		{
			const FIntVector Place = Drawing.From - FIntVector(0, 0, Floor);
			if (Network.Find(Place))
			{
				return Stop(Plan, ECropoutSegmentProblem::TunnelInTheWay, Place);
			}
			FCropoutSegmentCell Cell = MakeCell(Place, Before, Drawing.Digger, Ground);
			Cell.bShaftUp = true;
			Cell.LadderSide = static_cast<ECropoutSide>(Plan.SideOption);
			Plan.NumFlooded += Cell.bFlooded ? 1 : 0;
			Plan.Cells.Add(Cell);
			Before = Place;
		}
	}
}

ECropoutSegmentJunction CropoutSegmentPlanner::GetJunction(const ECropoutSideFlags Open)
{
	switch (FMath::CountBits(static_cast<uint8>(Open)))
	{
	case 2:
		return Open == (ECropoutSideFlags::PlusX | ECropoutSideFlags::MinusX) || Open == (ECropoutSideFlags::PlusY | ECropoutSideFlags::MinusY)
			? ECropoutSegmentJunction::Straight : ECropoutSegmentJunction::Turn;
	case 3:
		return ECropoutSegmentJunction::TJunction;
	case 4:
		return ECropoutSegmentJunction::Crossing;
	default:
		return ECropoutSegmentJunction::None;
	}
}

FCropoutSegmentPlan CropoutSegmentPlanner::Plan(const FCropoutSegmentNetwork& Network, const FCropoutSegmentDrawing& Drawing, const FCropoutSegmentGround& Ground)
{
	FCropoutSegmentPlan Result;
	if (Drawing.Kind == ECropoutSegmentKind::Shaft)
	{
		PlanShaft(Network, Drawing, Ground, Result);
	}
	else
	{
		PlanCorridor(Network, Drawing, Ground, Result);
	}
	if (Result.Problem != ECropoutSegmentProblem::None)
	{
		Result.Openings.Reset(); // the cells stay, so that the player sees how far it goes
	}
	return Result;
}

bool CropoutSegmentPlanner::PlanWay(FCropoutSegmentNetwork& Network, const TConstArrayView<int32> Sources, const FIntVector& Target, const ECropoutDigger Digger,
	const FCropoutSegmentGround& Ground, const int32 MaxSearch, TArray<FCropoutSegmentPlan>& OutPlans)
{
	OutPlans.Reset();
	// A* from all sources at once. Turns cost extra: long straight runs look dug on purpose, and each run is one plan.
	constexpr double TurnCost = 2.0;
	struct FOpen
	{
		double Estimate = 0.0;
		double Cost = 0.0;
		FIntVector Place = FIntVector::ZeroValue;
		bool operator<(const FOpen& Other) const { return Estimate < Other.Estimate; }
	};
	struct FKnown
	{
		double Cost = 0.0;
		FIntVector Before = FIntVector::ZeroValue;
		int32 Side = INDEX_NONE;
		bool bDone = false;
	};
	TMap<FIntVector, FKnown> Known;
	TArray<FOpen> Open;
	const auto Estimate = [&Target](const FIntVector& Place) { return static_cast<double>(FMath::Abs(Target.X - Place.X) + FMath::Abs(Target.Y - Place.Y)); };
	TSet<FIntVector> Starts;
	for (const int32 Source : Sources)
	{
		const FIntVector Place = Network.GetCell(Source).Place;
		if (Place.Z == Target.Z)
		{
			Starts.Add(Place);
			Known.Add(Place, {0.0, Place});
			Open.HeapPush({Estimate(Place), 0.0, Place});
		}
	}
	FIntVector Best = Target;
	bool bFound = false;
	for (int32 Searched = 0; !Open.IsEmpty() && Searched < MaxSearch; ++Searched)
	{
		FOpen Current;
		Open.HeapPop(Current, EAllowShrinking::No);
		FKnown& From = Known[Current.Place];
		if (From.bDone)
		{
			continue;
		}
		From.bDone = true;
		const int32 FromSide = From.Side;
		if (Current.Place == Target)
		{
			bFound = true;
			break;
		}
		for (int32 Side = 0; Side < NumSides; ++Side)
		{
			const ECropoutSide Wall = static_cast<ECropoutSide>(Side);
			const FIntVector Next = Current.Place + GetStep(Wall);
			const FCropoutSegmentCell* Existing = Network.Find(Next);
			if (Network.HasLadder(Current.Place, Wall) || Network.HasLadder(Next, Opposite(Wall))
				|| (Existing ? Existing->bFlooded : Ground.IsFlooded && Ground.IsFlooded(Next)))
			{
				continue;
			}
			const double Cost = Current.Cost + 1.0 + (FromSide != INDEX_NONE && FromSide != Side ? TurnCost : 0.0);
			FKnown* Old = Known.Find(Next);
			if (!Old || (!Old->bDone && Cost < Old->Cost))
			{
				Known.Add(Next, {Cost, Current.Place, Side});
				Open.HeapPush({Cost + Estimate(Next), Cost, Next});
			}
		}
	}
	if (!bFound)
	{
		return false;
	}
	TArray<FIntVector> Way;
	for (FIntVector At = Best; ; At = Known[At].Before)
	{
		Way.Add(At);
		if (Starts.Contains(At))
		{
			break;
		}
	}
	Algo::Reverse(Way);

	// One plan per straight run.
	for (int32 Index = 0; Index + 1 < Way.Num();)
	{
		const FIntVector Step = Way[Index + 1] - Way[Index];
		int32 Last = Index + 1;
		while (Last + 1 < Way.Num() && Way[Last + 1] - Way[Last] == Step && Last - Index < Ground.MaxLength)
		{
			++Last;
		}
		FCropoutSegmentDrawing Drawing;
		Drawing.From = Way[Index];
		Drawing.To = Way[Last];
		Drawing.Digger = Digger;
		Drawing.End = ECropoutSegmentChoice::DeadEnd;
		Drawing.Side = ECropoutSegmentChoice::KeepWalls;
		FCropoutSegmentPlan Run = Plan(Network, Drawing, Ground);
		if (Run.IsPossible())
		{
			Network.Add(Run.Cells, Run.Openings);
			OutPlans.Add(MoveTemp(Run));
		}
		else if (Run.Problem != ECropoutSegmentProblem::TunnelInTheWay) // that one only says that everything is there already
		{
			return false;
		}
		Index = Last;
	}
	return true;
}
