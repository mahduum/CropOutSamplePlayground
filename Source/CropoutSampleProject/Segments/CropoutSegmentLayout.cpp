#include "Segments/CropoutSegmentLayout.h"

using namespace CropoutSegments;

namespace
{
	struct FShape
	{
		const TCHAR* Name;
		/** Open sides of the mesh as it was made. */
		ECropoutSideFlags Open;
	};

	const FShape Shapes[] = {
		{TEXT("Open"), ECropoutSideFlags::All},
		{TEXT("Side"), ECropoutSideFlags::PlusX | ECropoutSideFlags::MinusX | ECropoutSideFlags::MinusY},
		{TEXT("Straight"), ECropoutSideFlags::PlusX | ECropoutSideFlags::MinusX},
		{TEXT("Corner"), ECropoutSideFlags::MinusX | ECropoutSideFlags::MinusY},
		{TEXT("End"), ECropoutSideFlags::MinusX},
		{TEXT("Closed"), ECropoutSideFlags::None}};

	const TCHAR* const StageNames[] = {TEXT(""), TEXT("Started"), TEXT("Half"), TEXT("Full")};

	ECropoutSideFlags TurnFlags(const ECropoutSideFlags Flags, const int32 Quarters)
	{
		const int32 Bits = static_cast<int32>(Flags) << Quarters;
		return static_cast<ECropoutSideFlags>((Bits | (Bits >> NumSides)) & static_cast<int32>(ECropoutSideFlags::All));
	}

	/** bFinished: as if both cells were dug already. */
	bool HasNoWall(const FCropoutSegmentNetwork& Network, const FCropoutSegmentCell& Cell, const ECropoutSide Side, const bool bFinished)
	{
		return bFinished ? Cell.IsOpen(Side) && Network.Find(Cell.Place + GetStep(Side)) : Network.IsWallGone(Cell, Side);
	}

	/** Part of a room: with the two cells beside it and the one across it is a square without walls. */
	bool IsInChamber(const FCropoutSegmentNetwork& Network, const FCropoutSegmentCell& Cell, const bool bFinished)
	{
		for (int32 Index = 0; Index < NumSides; ++Index)
		{
			const ECropoutSide A = static_cast<ECropoutSide>(Index);
			const ECropoutSide B = Turn(A, 1);
			const FCropoutSegmentCell* BesideA = Network.Find(Cell.Place + GetStep(A));
			const FCropoutSegmentCell* BesideB = Network.Find(Cell.Place + GetStep(B));
			if (BesideA && BesideB && HasNoWall(Network, Cell, A, bFinished) && HasNoWall(Network, Cell, B, bFinished)
				&& HasNoWall(Network, *BesideA, B, bFinished) && HasNoWall(Network, *BesideB, A, bFinished))
			{
				return true;
			}
		}
		return false;
	}
}

FString CropoutSegmentLayout::GetShape(const ECropoutSideFlags Open, int32& OutQuarters)
{
	for (const FShape& Shape : Shapes)
	{
		for (OutQuarters = 0; OutQuarters < NumSides; ++OutQuarters)
		{
			if (TurnFlags(Shape.Open, OutQuarters) == Open)
			{
				return Shape.Name;
			}
		}
	}
	OutQuarters = 0;
	return TEXT("Closed"); // not possible: the shapes cover every set of sides
}

TArray<FName> CropoutSegmentLayout::GetAllNames()
{
	TArray<FName> Names = {TEXT("Floor"), TEXT("Floor_Ladder"), TEXT("Ladder"), TEXT("LadderTop"), TEXT("ShaftPylons_Half"), TEXT("ShaftPylons_Full")};
	for (int32 Stage = static_cast<int32>(ECropoutSegmentStage::Started); Stage <= static_cast<int32>(ECropoutSegmentStage::Full); ++Stage)
	{
		const FString Suffix = FString(TEXT("_")) + StageNames[Stage];
		for (const TCHAR* Name : {TEXT("Ceiling"), TEXT("Ceiling_Ladder"), TEXT("Shaft"), TEXT("Entrance")})
		{
			Names.Add(FName(Name + Suffix));
		}
		for (const TCHAR* Name : {TEXT("Open"), TEXT("Side"), TEXT("Corner"), TEXT("Crossing"), TEXT("T"), TEXT("Turn"), TEXT("Straight"), TEXT("End"), TEXT("Closed"), TEXT("Ladder")})
		{
			Names.Add(FName(FString(TEXT("Pylons_")) + Name + Suffix));
		}
		for (const FShape& Shape : Shapes)
		{
			if (Shape.Open != ECropoutSideFlags::All)
			{
				Names.Add(FName(FString(TEXT("Walls_")) + Shape.Name + Suffix));
			}
			if (Stage != static_cast<int32>(ECropoutSegmentStage::Full))
			{
				Names.Add(FName(FString(TEXT("Dirt_")) + Shape.Name + Suffix));
				Names.Add(FName(FString(TEXT("Dirt_Ladder_")) + Shape.Name + Suffix));
			}
		}
	}
	return Names;
}

void CropoutSegmentLayout::GetPieces(const FCropoutSegmentNetwork& Network, const FCropoutSegmentCell& Cell, TArray<FCropoutSegmentPiece>& OutPieces)
{
	OutPieces.Reset();
	const FVector Location = GetLocation(Cell.Place);
	const bool bPlanned = Cell.Stage == ECropoutSegmentStage::Planned;
	const ECropoutSegmentStage Stage = bPlanned ? ECropoutSegmentStage::Full : Cell.Stage;
	const FString Suffix = FString(TEXT("_")) + StageNames[static_cast<int32>(Stage)];
	const auto Add = [&OutPieces, bPlanned](const FString& Name, const FVector& At, const int32 Quarters, const ECropoutPieceLayer Layer = ECropoutPieceLayer::Room)
	{
		OutPieces.Add({FName(Name), FTransform(FRotator(0.0, Quarters * 90.0, 0.0), At), Layer, bPlanned});
	};

	ECropoutSideFlags Open = ECropoutSideFlags::None;
	for (int32 Side = 0; Side < NumSides; ++Side)
	{
		if (HasNoWall(Network, Cell, static_cast<ECropoutSide>(Side), bPlanned))
		{
			Open |= ToFlag(static_cast<ECropoutSide>(Side));
		}
	}
	int32 Quarters = 0;
	const FString Shape = GetShape(Open, Quarters);
	// A shaft comes in from above or goes on below. Its ladder decides how the opening is turned, not the walls.
	const FCropoutSegmentCell* Below = bPlanned ? Network.Find(Cell.Place - FIntVector(0, 0, 1)) : Network.FindShaftBelow(Cell.Place);
	if (Below && !Below->bShaftUp)
	{
		Below = nullptr; // a room that has nothing to do with this one
	}
	const bool bLadder = Cell.bShaftUp || Below;
	const int32 LadderQuarters = static_cast<int32>(Cell.bShaftUp ? Cell.LadderSide : Below ? Below->LadderSide : ECropoutSide::PlusX);

	Add(Below ? TEXT("Floor_Ladder") : TEXT("Floor"), Location, Below ? LadderQuarters : 0);
	Add((Cell.bShaftUp ? TEXT("Ceiling_Ladder") : TEXT("Ceiling")) + Suffix, Location, Cell.bShaftUp ? LadderQuarters : 0, ECropoutPieceLayer::Cover);
	if (Open != ECropoutSideFlags::All)
	{
		Add(TEXT("Walls_") + Shape + Suffix, Location, Quarters);
	}
	if (bLadder)
	{
		Add(TEXT("Pylons_Ladder") + Suffix, Location, LadderQuarters);
	}
	else
	{
		const bool bJunction = !IsInChamber(Network, Cell, bPlanned);
		const FString Variant = !bJunction ? Shape
			: Open == ECropoutSideFlags::All ? FString(TEXT("Crossing")) : Shape == TEXT("Side") ? FString(TEXT("T")) : Shape == TEXT("Corner") ? FString(TEXT("Turn")) : Shape;
		Add(TEXT("Pylons_") + Variant + Suffix, Location, Quarters);
	}
	if (Stage != ECropoutSegmentStage::Full)
	{
		// Only the piece for a shaft leaves room for the ladder. It is made for a ladder on its +X wall: turned with the ladder if
		// the earth is the same on all sides, and with the walls otherwise.
		Add((Cell.bShaftUp ? TEXT("Dirt_Ladder_") : TEXT("Dirt_")) + Shape + Suffix, Location, Cell.bShaftUp && Open == ECropoutSideFlags::None ? LadderQuarters : Quarters);
	}
	if (Cell.bShaftUp)
	{
		Add(TEXT("Shaft") + Suffix, Location, LadderQuarters, ECropoutPieceLayer::Cover);
		if (Stage != ECropoutSegmentStage::Started)
		{
			Add(TEXT("ShaftPylons") + Suffix, Location, LadderQuarters, ECropoutPieceLayer::Cover);
			Add(Cell.IsEntrance() ? TEXT("LadderTop") : TEXT("Ladder"), Location, LadderQuarters);
		}
		if (Cell.IsEntrance())
		{
			Add(TEXT("Entrance") + Suffix, FVector(Location.X, Location.Y, 0.0), LadderQuarters, ECropoutPieceLayer::Entrance);
		}
	}
}
