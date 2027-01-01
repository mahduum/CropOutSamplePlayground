#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Segments/CropoutSegmentLayout.h"
#include "Segments/CropoutSegmentPlanner.h"

using namespace CropoutSegments;

namespace
{
	constexpr EAutomationTestFlags TestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;

	FCropoutSegmentPlan Draw(const FCropoutSegmentNetwork& Network, const ECropoutSegmentKind Kind, const FIntVector& From, const FIntVector& To,
		const FCropoutSegmentGround& Ground = FCropoutSegmentGround(), const TOptional<ECropoutSegmentChoice> End = {}, const TOptional<ECropoutSegmentChoice> Side = {})
	{
		FCropoutSegmentDrawing Drawing;
		Drawing.Kind = Kind;
		Drawing.From = From;
		Drawing.To = To;
		Drawing.End = End;
		Drawing.Side = Side;
		return CropoutSegmentPlanner::Plan(Network, Drawing, Ground);
	}

	bool Build(FCropoutSegmentNetwork& Network, const FCropoutSegmentPlan& Plan)
	{
		if (Plan.IsPossible())
		{
			Network.Add(Plan.Cells, Plan.Openings);
		}
		return Plan.IsPossible();
	}

	/** Digs whatever can be dug until nothing is left. */
	void DigAll(FCropoutSegmentNetwork& Network)
	{
		for (bool bAny = true; bAny;)
		{
			bAny = false;
			for (int32 Index = 0; Index < Network.Num(); ++Index)
			{
				while (Network.CanDig(Network.GetCell(Index)))
				{
					Network.Dig(Index, 0.3f);
					bAny = true;
				}
			}
		}
	}

	/** Rules that hold for every network, whatever was drawn and however far it is dug. */
	FString FindFault(const FCropoutSegmentNetwork& Network)
	{
		for (int32 Index = 0; Index < Network.Num(); ++Index)
		{
			const FCropoutSegmentCell& Cell = Network.GetCell(Index);
			if (Network.FindIndex(Cell.Place) != Index)
			{
				return TEXT("index");
			}
			for (int32 Side = 0; Side < NumSides; ++Side)
			{
				const ECropoutSide Wall = static_cast<ECropoutSide>(Side);
				const FCropoutSegmentCell* Other = Network.Find(Cell.Place + GetStep(Wall));
				if (Cell.IsOpen(Wall) && (!Other || !Other->IsOpen(Opposite(Wall))))
				{
					return TEXT("one-sided opening");
				}
				if (Cell.IsOpen(Wall) && Network.HasLadder(Cell.Place, Wall))
				{
					return TEXT("ladder on an open side");
				}
				if (Network.IsPassable(Cell, Wall) && !Network.IsWallGone(Cell, Wall))
				{
					return TEXT("passable wall");
				}
				if (Other && Network.IsWallGone(Cell, Wall) != Network.IsWallGone(*Other, Opposite(Wall)))
				{
					return TEXT("wall on one side only");
				}
			}
			TArray<int32, TInlineAllocator<6>> Neighbours, Back;
			Network.GetNeighbours(Index, Neighbours);
			for (const int32 Neighbour : Neighbours)
			{
				Network.GetNeighbours(Neighbour, Back);
				if (!Back.Contains(Index))
				{
					return TEXT("one-way passage");
				}
			}
		}
		return FString();
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCropoutSegmentPlannerTest, "Cropout.Segments.Planner", TestFlags)
bool FCropoutSegmentPlannerTest::RunTest(const FString&)
{
	FCropoutSegmentNetwork Network;
	using EKind = ECropoutSegmentKind;
	using EProblem = ECropoutSegmentProblem;
	TestTrue(TEXT("no corridor without a tunnel"), Draw(Network, EKind::Corridor, {0, 0, -1}, {3, 0, -1}).Problem == EProblem::NoTunnelHere);
	TestTrue(TEXT("a shaft is at least one floor deep"), Draw(Network, EKind::Shaft, {0, 0, 0}, {0, 0, 0}).Problem == EProblem::TooShort);
	TestTrue(TEXT("only downwards"), Draw(Network, EKind::Shaft, {0, 0, 0}, {0, 0, 1}).Problem == EProblem::TooShort);

	const FCropoutSegmentPlan Shaft = Draw(Network, EKind::Shaft, {0, 0, 0}, {0, 0, -2});
	TestTrue(TEXT("shaft"), Build(Network, Shaft));
	TestEqual(TEXT("one piece per floor"), Shaft.Cells.Num(), 2);
	TestEqual(TEXT("a ladder can hang on every wall"), Shaft.SideOptions.Num(), 4);
	TestTrue(TEXT("the first is dug from the ground"), Network.CanDig(Network.GetCell(0)));
	TestFalse(TEXT("the second has to wait"), Network.CanDig(Network.GetCell(1)));
	TestTrue(TEXT("an entrance is not built twice"), Draw(Network, EKind::Shaft, {0, 0, 0}, {0, 0, -1}).Problem == EProblem::TunnelInTheWay);

	// A shaft goes on from its lowest cell.
	TestEqual(TEXT("bottom seen from the ground"), Network.FindShaftBottom({0, 0, 0}), FIntVector(0, 0, -2));
	TestEqual(TEXT("bottom seen from the middle"), Network.FindShaftBottom({0, 0, -1}), FIntVector(0, 0, -2));
	TestEqual(TEXT("no shaft"), Network.FindShaftBottom({5, 5, 0}), FIntVector(5, 5, 0));
	const FCropoutSegmentPlan Deeper = Draw(Network, EKind::Shaft, {0, 0, -2}, {0, 0, -3});
	TestTrue(TEXT("dug deeper"), Deeper.IsPossible() && Deeper.Cells.Num() == 1);
	TestTrue(TEXT("with the same ladder"), Deeper.IsPossible() && Deeper.Cells[0].LadderSide == Shaft.Cells[0].LadderSide);

	TestTrue(TEXT("not through the ladder"), Draw(Network, EKind::Corridor, {0, 0, -1}, {3, 0, -1}).Problem == EProblem::LadderInTheWay);
	TestTrue(TEXT("not at an angle"), Draw(Network, EKind::Corridor, {0, 0, -1}, {-3, 2, -1}).Problem == EProblem::NotStraight);
	const FCropoutSegmentPlan West = Draw(Network, EKind::Corridor, {0, 0, -1}, {-4, 0, -1});
	TestTrue(TEXT("corridor"), Build(Network, West));
	TestEqual(TEXT("its cells"), West.Cells.Num(), 4);
	TestTrue(TEXT("nothing ahead"), West.EndOptions[0].Problem == EProblem::NothingToOpen && West.EndOptions[West.EndOption].Choice == ECropoutSegmentChoice::DeadEnd);

	TestTrue(TEXT("turn"), Build(Network, Draw(Network, EKind::Corridor, {-4, 0, -1}, {-4, 3, -1})));
	const FCropoutSegmentPlan TJunction = Draw(Network, EKind::Corridor, {-2, 0, -1}, {-2, 3, -1});
	TestTrue(TEXT("T-junction"), TJunction.StartJunction == ECropoutSegmentJunction::TJunction);
	TestTrue(TEXT("T-junction is built"), Build(Network, TJunction));

	// Alongside the corridor just drawn: by default the walls go, and the two become one room.
	const FCropoutSegmentPlan Beside = Draw(Network, EKind::Corridor, {-3, 0, -1}, {-3, 3, -1});
	TestTrue(TEXT("open sides come first"), Beside.SideOptions[Beside.SideOption].Choice == ECropoutSegmentChoice::OpenSides);
	TestEqual(TEXT("three steps and three walls on each side"), Beside.Openings.Num(), 9);
	const FCropoutSegmentPlan Walls = Draw(Network, EKind::Corridor, {-3, 0, -1}, {-3, 3, -1}, FCropoutSegmentGround(), {}, ECropoutSegmentChoice::KeepWalls);
	TestEqual(TEXT("walls can be kept"), Walls.Openings.Num(), 3);

	const FCropoutSegmentPlan Join = Draw(Network, EKind::Corridor, {-4, 3, -1}, {-3, 3, -1});
	TestTrue(TEXT("breaks through ahead"), Join.EndOptions[Join.EndOption].Choice == ECropoutSegmentChoice::Join);
	const FCropoutSegmentPlan Through = Draw(Network, EKind::Corridor, {-4, 0, -1}, {-2, 0, -1});
	TestTrue(TEXT("nothing new to build"), Through.Problem == EProblem::TunnelInTheWay);

	FCropoutSegmentGround Wet;
	Wet.IsFlooded = [](const FIntVector& Place) { return Place.X < -6; };
	const FCropoutSegmentPlan Flooded = Draw(Network, EKind::Corridor, {-4, 0, -1}, {-9, 0, -1}, Wet);
	TestTrue(TEXT("water does not forbid building"), Flooded.IsPossible());
	TestEqual(TEXT("but it is announced"), Flooded.NumFlooded, 3);
	Build(Network, Flooded);

	DigAll(Network);
	TestEqual(TEXT("rules"), FindFault(Network), FString());
	TArray<int32> Path;
	Network.FindPath(0, Network.FindIndex({-4, 3, -1}), Path);
	TestEqual(TEXT("shortest way"), Path.Num(), 8);
	Network.FindPath(0, Network.FindIndex({-7, 0, -1}), Path);
	TestTrue(TEXT("nobody passes the water"), Path.IsEmpty());
	TestFalse(TEXT("nobody digs on behind it"), Network.Find({-8, 0, -1})->IsDug());
	TestEqual(TEXT("down the ladder"), Network.FindEntrance(Network.FindIndex({0, 0, -2})), 0);

	FCropoutSegmentNetwork Copy;
	TestTrue(TEXT("a saved network is read"), Copy.Load(Network.GetRecord()));
	FCropoutSegmentRecord Damaged = Network.GetRecord();
	const FCropoutSegmentCell Twice = Damaged.Cells[0];
	Damaged.Cells.Add(Twice);
	TestFalse(TEXT("a damaged one is refused"), Copy.Load(Damaged));
	TestEqual(TEXT("and leaves nothing behind"), Copy.Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCropoutSegmentRandomTest, "Cropout.Segments.RandomDrawings", TestFlags)
bool FCropoutSegmentRandomTest::RunTest(const FString&)
{
	FRandomStream Random(4711);
	FCropoutSegmentGround Ground;
	Ground.MaxLength = 12;
	Ground.IsFlooded = [](const FIntVector& Place) { return Place.X > 11 || Place.Y > 11; };
	const TArray<FName> AllNames = CropoutSegmentLayout::GetAllNames();
	const TSet<FName> Names(AllNames);
	int32 Built = 0, Refused = 0, Cut = 0;
	for (int32 Game = 0; Game < 60; ++Game)
	{
		FCropoutSegmentNetwork Network;
		Network.AddNest({0, 0, -1 - Random.RandHelper(2)}, 3);
		for (int32 Step = 0; Step < 100; ++Step)
		{
			FCropoutSegmentDrawing Drawing;
			Drawing.Kind = Random.FRand() < 0.2f ? ECropoutSegmentKind::Shaft : ECropoutSegmentKind::Corridor;
			Drawing.Digger = Random.FRand() < 0.5f ? ECropoutDigger::Mutants : ECropoutDigger::Villagers;
			const auto RandomPlace = [&Random]() { return FIntVector(Random.RandRange(-14, 14), Random.RandRange(-14, 14), -Random.RandRange(0, 3)); };
			Drawing.From = Random.FRand() < 0.8f ? Network.GetCell(Random.RandHelper(Network.Num())).Place : RandomPlace();
			Drawing.To = Drawing.From;
			if (Drawing.Kind == ECropoutSegmentKind::Shaft)
			{
				Drawing.To.Z -= Random.RandRange(0, 2);
			}
			else if (Random.FRand() < 0.95f)
			{
				Drawing.To = Drawing.From + GetStep(static_cast<ECropoutSide>(Random.RandHelper(NumSides))) * Random.RandRange(1, 9);
			}
			else
			{
				Drawing.To = RandomPlace();
			}
			Drawing.End = Random.FRand() < 0.5f ? ECropoutSegmentChoice::Join : ECropoutSegmentChoice::DeadEnd;
			Drawing.Side = Random.FRand() < 0.5f ? ECropoutSegmentChoice::OpenSides : ECropoutSegmentChoice::KeepWalls;
			const FCropoutSegmentPlan Plan = CropoutSegmentPlanner::Plan(Network, Drawing, Ground);
			for (const FCropoutSegmentCell& Cell : Plan.Cells)
			{
				if (!TestNull(TEXT("new cells are new"), Network.Find(Cell.Place)))
				{
					return false;
				}
			}
			Build(Network, Plan) ? ++Built : ++Refused;
			// Some digging in between, so that every mixture of stages occurs.
			for (int32 Stroke = 0; Stroke < 8; ++Stroke)
			{
				Network.Dig(Random.RandHelper(Network.Num()), Random.FRandRange(0.1f, 1.f));
			}
			const FString Fault = FindFault(Network);
			if (!Fault.IsEmpty())
			{
				AddError(FString::Printf(TEXT("game %d, step %d: %s"), Game, Step, *Fault));
				return false;
			}
		}
		TArray<FCropoutSegmentPiece> Pieces;
		const auto CheckPieces = [&]()
		{
			for (int32 Index = 0; Index < Network.Num(); ++Index)
			{
				CropoutSegmentLayout::GetPieces(Network, Network.GetCell(Index), Pieces);
				for (const FCropoutSegmentPiece& Piece : Pieces)
				{
					if (!Names.Contains(Piece.Name))
					{
						AddError(TEXT("unknown piece ") + Piece.Name.ToString());
						return false;
					}
				}
			}
			return true;
		};
		if (!CheckPieces())
		{
			return false;
		}
		DigAll(Network);
		if (!CheckPieces())
		{
			return false;
		}
		TestEqual(TEXT("rules after digging"), FindFault(Network), FString());
		FCropoutSegmentNetwork Copy;
		TestTrue(TEXT("can be saved"), Copy.Load(Network.GetRecord()));
		// What is not dug now lies behind water.
		for (int32 Index = 0; Index < Network.Num(); ++Index)
		{
			Cut += Network.GetCell(Index).IsDug() ? 0 : 1;
		}
	}
	AddInfo(FString::Printf(TEXT("%d built, %d refused, %d cells behind water"), Built, Refused, Cut));
	TestTrue(TEXT("both outcomes occur often"), Built > 1000 && Refused > 500);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCropoutSegmentLayoutTest, "Cropout.Segments.Layout", TestFlags)
bool FCropoutSegmentLayoutTest::RunTest(const FString&)
{
	// Each shape turned back gives the sides that were asked for. The open side of the end piece points to -X.
	int32 Quarters = 0;
	TestEqual(TEXT("end"), CropoutSegmentLayout::GetShape(ECropoutSideFlags::MinusX, Quarters), FString(TEXT("End")));
	TestEqual(TEXT("as made"), Quarters, 0);
	CropoutSegmentLayout::GetShape(ECropoutSideFlags::MinusY, Quarters);
	TestEqual(TEXT("a quarter turn brings -X to -Y"), Quarters, 1);
	const FVector Opening = FRotator(0.0, Quarters * 90.0, 0.0).RotateVector(FVector(-1.0, 0.0, 0.0));
	TestTrue(TEXT("like the engine turns it"), Opening.Equals(FVector(0.0, -1.0, 0.0), 0.001));

	FCropoutSegmentNetwork Network;
	Network.AddNest({0, 0, -1}, 3);
	TArray<FCropoutSegmentPiece> Pieces;
	const auto Has = [&Pieces](const TCHAR* Name) { return Pieces.ContainsByPredicate([Name](const FCropoutSegmentPiece& Piece) { return Piece.Name == FName(Name); }); };
	CropoutSegmentLayout::GetPieces(Network, *Network.Find({0, 0, -1}), Pieces);
	TestTrue(TEXT("the middle of the chamber has no walls"), Has(TEXT("Pylons_Open_Full")) && Pieces.Num() == 3);
	CropoutSegmentLayout::GetPieces(Network, *Network.Find({1, 1, -1}), Pieces);
	TestTrue(TEXT("its corner has two"), Has(TEXT("Walls_Corner_Full")) && Has(TEXT("Pylons_Corner_Full")));

	Build(Network, Draw(Network, ECropoutSegmentKind::Corridor, {1, 0, -1}, {4, 0, -1}));
	const int32 First = Network.FindIndex({2, 0, -1});
	Network.Dig(First, 0.1f);
	CropoutSegmentLayout::GetPieces(Network, Network.GetCell(First), Pieces);
	TestTrue(TEXT("a started piece is open to where it is dug from"), Has(TEXT("Walls_End_Started")) && Has(TEXT("Dirt_End_Started")));
	CropoutSegmentLayout::GetPieces(Network, *Network.Find({1, 0, -1}), Pieces);
	TestTrue(TEXT("and that one has lost its wall"), Has(TEXT("Pylons_Open_Full")));
	CropoutSegmentLayout::GetPieces(Network, *Network.Find({3, 0, -1}), Pieces);
	TestTrue(TEXT("a planned piece is a hologram"), !Pieces.IsEmpty() && !Pieces.ContainsByPredicate([](const FCropoutSegmentPiece& Piece) { return !Piece.bHologram; }));

	// Mutants find their own way, in straight runs.
	TArray<int32> Sources;
	Network.GetReachable(Network.GetRecord().Nest, Sources);
	TArray<FCropoutSegmentPlan> Plans;
	FCropoutSegmentGround Ground;
	Ground.IsFlooded = [](const FIntVector& Place) { return Place.X == -5 && Place.Y > -3; };
	TestTrue(TEXT("a way around the water"), CropoutSegmentPlanner::PlanWay(Network, Sources, {-10, 0, -1}, ECropoutDigger::Mutants, Ground, 20000, Plans));
	TestTrue(TEXT("in few runs"), Plans.Num() >= 2 && Plans.Num() <= 4);
	DigAll(Network);
	TArray<int32> Path;
	Network.FindPath(Network.GetRecord().Nest, Network.FindIndex({-10, 0, -1}), Path);
	TestTrue(TEXT("it leads there"), Path.Num() > 10);
	TestEqual(TEXT("rules"), FindFault(Network), FString());

	// Planned pieces are shown finished, as holograms, until the first stroke.
	FCropoutSegmentNetwork Planned;
	Build(Planned, Draw(Planned, ECropoutSegmentKind::Shaft, {0, 0, 0}, {0, 0, -2}));
	Build(Planned, Draw(Planned, ECropoutSegmentKind::Corridor, {0, 0, -1}, {-3, 0, -1}));
	const auto AllHolograms = [&Pieces](const bool bHologram)
	{
		return !Pieces.ContainsByPredicate([bHologram](const FCropoutSegmentPiece& Piece) { return Piece.bHologram != bHologram; });
	};
	const int32 Entrance = Planned.FindIndex({0, 0, -1});
	CropoutSegmentLayout::GetPieces(Planned, Planned.GetCell(Entrance), Pieces);
	TestTrue(TEXT("a planned shaft is shown finished"), AllHolograms(true) && Has(TEXT("Entrance_Full")) && Has(TEXT("LadderTop")) && Has(TEXT("Floor_Ladder")));
	TestTrue(TEXT("open to the planned corridor"), Has(TEXT("Walls_End_Full")));
	CropoutSegmentLayout::GetPieces(Planned, *Planned.Find({-1, 0, -1}), Pieces);
	TestTrue(TEXT("a planned corridor too"), AllHolograms(true) && Has(TEXT("Walls_Straight_Full")) && Has(TEXT("Pylons_Straight_Full")));
	constexpr float FirstStroke = 0.01f;
	Planned.Dig(Entrance, FirstStroke);
	CropoutSegmentLayout::GetPieces(Planned, Planned.GetCell(Entrance), Pieces);
	TestTrue(TEXT("the hologram is gone when the digging starts"), AllHolograms(false) && Has(TEXT("Entrance_Started")));
	CropoutSegmentLayout::GetPieces(Planned, *Planned.Find({-1, 0, -1}), Pieces);
	TestTrue(TEXT("the rest stays planned"), AllHolograms(true));
	return true;
}

#endif
