#pragma once

// The cells of the tunnels and the rules of digging and walking. Plain data without a world. Cells are only added, so an index
// stays valid for the whole game.

#include "Segments/CropoutSegmentTypes.h"

/** An opening to make between two cells that touch. */
struct FCropoutSegmentOpening
{
	FIntVector Place = FIntVector::ZeroValue;
	ECropoutSide Side = ECropoutSide::PlusX;
};

class CROPOUTSAMPLEPROJECT_API FCropoutSegmentNetwork
{
public:
	/** False if the record is damaged: then the network is empty. */
	bool Load(const FCropoutSegmentRecord& InRecord);
	const FCropoutSegmentRecord& GetRecord() const { return Record; }
	void Reset() { Record = FCropoutSegmentRecord(); Indices.Reset(); }

	int32 Num() const { return Record.Cells.Num(); }
	const FCropoutSegmentCell& GetCell(const int32 Index) const { return Record.Cells[Index]; }
	int32 FindIndex(const FIntVector& Place) const { const int32* Index = Indices.Find(Place); return Index ? *Index : INDEX_NONE; }
	const FCropoutSegmentCell* Find(const FIntVector& Place) const { const int32 Index = FindIndex(Place); return Index != INDEX_NONE ? &Record.Cells[Index] : nullptr; }

	/** Adds new cells and opens walls. Nothing is checked here: the planner has done that. */
	void Add(TConstArrayView<FCropoutSegmentCell> Cells, TConstArrayView<FCropoutSegmentOpening> Openings);

	/** A finished square room for the mutants around Center. */
	void AddNest(const FIntVector& Center, int32 CellsPerSide);

	/** The wall is taken by a ladder, of the shaft that goes up or of the one that comes from below. */
	bool HasLadder(const FIntVector& Place, ECropoutSide Side) const;

	/** One can walk through this side now. */
	bool IsPassable(const FCropoutSegmentCell& Cell, ECropoutSide Side) const;
	/** There is no wall to see on this side now: passable, or the neighbour is just being dug from here. */
	bool IsWallGone(const FCropoutSegmentCell& Cell, ECropoutSide Side) const;
	/** The shaft to the floor above is done, both ends can be entered. */
	bool CanClimbUp(const FCropoutSegmentCell& Cell) const;
	/** A shaft begins in the floor of this cell, at least started. */
	const FCropoutSegmentCell* FindShaftBelow(const FIntVector& Place) const;

	/** The lowest cell of the shaft that goes down from Place, also if it is only planned. Place itself if none does. */
	FIntVector FindShaftBottom(const FIntVector& Place) const;

	/** Cells one can go to from Index. */
	void GetNeighbours(int32 Index, TArray<int32, TInlineAllocator<6>>& OutCells) const;

	/** The piece can be worked on: the place it is dug from is ready. */
	bool CanDig(const FCropoutSegmentCell& Cell) const;

	/**
	 * Adds work to a piece.
	 * @return true if it changed its looks
	 */
	bool Dig(int32 Index, float Amount);

	/** Shortest way from one cell to another, both included. Empty if there is none. */
	void FindPath(int32 From, int32 To, TArray<int32>& OutPath) const;

	/** Every cell that can be reached from Start, nearest first. Parents has for each one the position in OutCells it was reached from. */
	void GetReachable(int32 Start, TArray<int32>& OutCells, TArray<int32>* OutParents = nullptr) const;

	/** The entrance that leads to this cell with the shortest way. INDEX_NONE if there is none. */
	int32 FindEntrance(int32 Index) const;

private:
	FCropoutSegmentRecord Record;
	TMap<FIntVector, int32> Indices;
};
