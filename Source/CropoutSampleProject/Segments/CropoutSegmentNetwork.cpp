#include "Segments/CropoutSegmentNetwork.h"
#include "Algo/Reverse.h"

using namespace CropoutSegments;

bool FCropoutSegmentNetwork::Load(const FCropoutSegmentRecord& InRecord)
{
	Reset();
	// A save can come from another version of the game: check once what is used without a check later.
	TMap<FIntVector, int32> Places;
	for (int32 Index = 0; Index < InRecord.Cells.Num(); ++Index)
	{
		if (Places.Contains(InRecord.Cells[Index].Place))
		{
			return false;
		}
		Places.Add(InRecord.Cells[Index].Place, Index);
	}
	for (int32 Index = 0; Index < InRecord.Cells.Num(); ++Index)
	{
		const FCropoutSegmentCell& Cell = InRecord.Cells[Index];
		const FIntVector Distance = Cell.From - Cell.Place;
		const bool bTouches = Distance == FIntVector(0, 0, 1) ? Cell.bShaftUp : FMath::Abs(Distance.X) + FMath::Abs(Distance.Y) == 1 && Distance.Z == 0;
		const bool bKnownStart = Cell.IsDug() || Cell.From.Z == GroundFloor || Places.Contains(Cell.From);
		if (Cell.Place.Z >= GroundFloor || !bKnownStart || (!Cell.IsDug() && !bTouches)
			|| static_cast<uint8>(Cell.LadderSide) >= NumSides || Cell.Stage > ECropoutSegmentStage::Full || !FMath::IsFinite(Cell.Progress))
		{
			return false;
		}
	}
	if (InRecord.Nest != INDEX_NONE && !InRecord.Cells.IsValidIndex(InRecord.Nest))
	{
		return false;
	}
	Record = InRecord;
	Indices = MoveTemp(Places);
	return true;
}

void FCropoutSegmentNetwork::Add(const TConstArrayView<FCropoutSegmentCell> Cells, const TConstArrayView<FCropoutSegmentOpening> Openings)
{
	for (const FCropoutSegmentCell& Cell : Cells)
	{
		if (ensure(!Indices.Contains(Cell.Place)))
		{
			Indices.Add(Cell.Place, Record.Cells.Add(Cell));
		}
	}
	for (const FCropoutSegmentOpening& Opening : Openings)
	{
		const int32 A = FindIndex(Opening.Place);
		const int32 B = FindIndex(Opening.Place + GetStep(Opening.Side));
		if (A != INDEX_NONE && B != INDEX_NONE)
		{
			Record.Cells[A].Open |= ToFlag(Opening.Side);
			Record.Cells[B].Open |= ToFlag(Opposite(Opening.Side));
		}
	}
}

void FCropoutSegmentNetwork::AddNest(const FIntVector& Center, const int32 CellsPerSide)
{
	TArray<FCropoutSegmentCell> Cells;
	TArray<FCropoutSegmentOpening> Openings;
	const int32 Side = FMath::Max(CellsPerSide, 1);
	const FIntVector Corner = Center - FIntVector(Side / 2, Side / 2, 0);
	for (int32 Y = 0; Y < Side; ++Y)
	{
		for (int32 X = 0; X < Side; ++X)
		{
			FCropoutSegmentCell& Cell = Cells.AddDefaulted_GetRef();
			Cell.Place = Corner + FIntVector(X, Y, 0);
			Cell.From = Cell.Place;
			Cell.Digger = ECropoutDigger::Mutants;
			Cell.Stage = ECropoutSegmentStage::Full;
			Cell.Progress = 1.f;
			if (X > 0)
			{
				Openings.Add({Cell.Place, ECropoutSide::MinusX});
			}
			if (Y > 0)
			{
				Openings.Add({Cell.Place, ECropoutSide::MinusY});
			}
		}
	}
	Add(Cells, Openings);
	Record.Nest = FindIndex(Center);
}

bool FCropoutSegmentNetwork::HasLadder(const FIntVector& Place, const ECropoutSide Side) const
{
	const FCropoutSegmentCell* Cell = Find(Place);
	const FCropoutSegmentCell* Below = Find(Place - FIntVector(0, 0, 1));
	return (Cell && Cell->bShaftUp && Cell->LadderSide == Side) || (Below && Below->bShaftUp && Below->LadderSide == Side);
}

bool FCropoutSegmentNetwork::IsPassable(const FCropoutSegmentCell& Cell, const ECropoutSide Side) const
{
	if (!Cell.CanBeEntered() || !Cell.IsOpen(Side))
	{
		return false;
	}
	const FCropoutSegmentCell* Other = Find(Cell.Place + GetStep(Side));
	return Other && Other->CanBeEntered() && Other->IsOpen(Opposite(Side));
}

bool FCropoutSegmentNetwork::IsWallGone(const FCropoutSegmentCell& Cell, const ECropoutSide Side) const
{
	const FCropoutSegmentCell* Other = Cell.IsOpen(Side) ? Find(Cell.Place + GetStep(Side)) : nullptr;
	if (!Other)
	{
		return false;
	}
	const bool bFromHere = Other->Stage != ECropoutSegmentStage::Planned && Other->From == Cell.Place;
	const bool bFromThere = Cell.Stage != ECropoutSegmentStage::Planned && Cell.From == Other->Place;
	return (Cell.IsDug() && Other->IsDug()) || (Cell.IsDug() && bFromHere) || (Other->IsDug() && bFromThere);
}

bool FCropoutSegmentNetwork::CanClimbUp(const FCropoutSegmentCell& Cell) const
{
	if (!Cell.bShaftUp || !Cell.CanBeEntered())
	{
		return false;
	}
	const FCropoutSegmentCell* Above = Find(Cell.Place + FIntVector(0, 0, 1));
	return Cell.IsEntrance() || (Above && Above->CanBeEntered());
}

const FCropoutSegmentCell* FCropoutSegmentNetwork::FindShaftBelow(const FIntVector& Place) const
{
	const FCropoutSegmentCell* Below = Find(Place - FIntVector(0, 0, 1));
	return Below && Below->bShaftUp && Below->Stage != ECropoutSegmentStage::Planned ? Below : nullptr;
}

FIntVector FCropoutSegmentNetwork::FindShaftBottom(const FIntVector& Place) const
{
	FIntVector Bottom = Place;
	for (const FCropoutSegmentCell* Below = Find(Bottom - FIntVector(0, 0, 1)); Below && Below->bShaftUp; Below = Find(Bottom - FIntVector(0, 0, 1)))
	{
		Bottom = Below->Place;
	}
	return Bottom;
}

void FCropoutSegmentNetwork::GetNeighbours(const int32 Index, TArray<int32, TInlineAllocator<6>>& OutCells) const
{
	OutCells.Reset();
	const FCropoutSegmentCell& Cell = Record.Cells[Index];
	for (int32 Side = 0; Side < NumSides; ++Side)
	{
		if (IsPassable(Cell, static_cast<ECropoutSide>(Side)))
		{
			OutCells.Add(FindIndex(Cell.Place + GetStep(static_cast<ECropoutSide>(Side))));
		}
	}
	if (!Cell.IsEntrance() && CanClimbUp(Cell))
	{
		OutCells.Add(FindIndex(Cell.Place + FIntVector(0, 0, 1)));
	}
	const int32 Below = FindIndex(Cell.Place - FIntVector(0, 0, 1));
	if (Below != INDEX_NONE && CanClimbUp(Record.Cells[Below]) && Cell.CanBeEntered())
	{
		OutCells.Add(Below);
	}
}

bool FCropoutSegmentNetwork::CanDig(const FCropoutSegmentCell& Cell) const
{
	if (Cell.IsDug())
	{
		return false;
	}
	if (Cell.From.Z == GroundFloor)
	{
		return true;
	}
	const FCropoutSegmentCell* From = Find(Cell.From);
	return From && From->CanBeEntered();
}

bool FCropoutSegmentNetwork::Dig(const int32 Index, const float Amount)
{
	FCropoutSegmentCell& Cell = Record.Cells[Index];
	if (!CanDig(Cell) || Amount <= 0.f)
	{
		return false;
	}
	// A piece counts as started with the first stroke, then looks different at each third.
	Cell.Progress = FMath::Min(Cell.Progress + Amount, 1.f);
	constexpr float HalfAt = 0.5f;
	const ECropoutSegmentStage Before = Cell.Stage;
	Cell.Stage = Cell.Progress >= 1.f - UE_KINDA_SMALL_NUMBER ? ECropoutSegmentStage::Full
		: Cell.Progress >= HalfAt ? ECropoutSegmentStage::Half : ECropoutSegmentStage::Started;
	return Cell.Stage != Before;
}

void FCropoutSegmentNetwork::GetReachable(const int32 Start, TArray<int32>& OutCells, TArray<int32>* OutParents) const
{
	OutCells.Reset();
	if (OutParents)
	{
		OutParents->Reset();
	}
	if (!Record.Cells.IsValidIndex(Start) || !Record.Cells[Start].CanBeEntered())
	{
		return;
	}
	TBitArray<> Seen(false, Num());
	TArray<int32, TInlineAllocator<6>> Neighbours;
	const auto Visit = [&](const int32 Cell, const int32 Parent)
	{
		Seen[Cell] = true;
		OutCells.Add(Cell);
		if (OutParents)
		{
			OutParents->Add(Parent);
		}
	};
	Visit(Start, INDEX_NONE);
	for (int32 Next = 0; Next < OutCells.Num(); ++Next)
	{
		GetNeighbours(OutCells[Next], Neighbours);
		for (const int32 Neighbour : Neighbours)
		{
			if (!Seen[Neighbour])
			{
				Visit(Neighbour, Next);
			}
		}
	}
}

void FCropoutSegmentNetwork::FindPath(const int32 From, const int32 To, TArray<int32>& OutPath) const
{
	OutPath.Reset();
	TArray<int32> Cells, Parents;
	GetReachable(From, Cells, &Parents);
	for (int32 At = Cells.Find(To); At != INDEX_NONE; At = Parents[At])
	{
		OutPath.Add(Cells[At]);
	}
	Algo::Reverse(OutPath);
}

int32 FCropoutSegmentNetwork::FindEntrance(const int32 Index) const
{
	TArray<int32> Cells;
	GetReachable(Index, Cells);
	const int32* Found = Cells.FindByPredicate([this](const int32 Cell) { return Record.Cells[Cell].IsEntrance(); });
	return Found ? *Found : INDEX_NONE;
}
