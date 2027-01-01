#pragma once

// Where land is, as a grid seen from above. Made once from the triangles of the island. Tunnels are planned on it, so they
// can never leave the island. Plain data without a world.

#include "CoreMinimal.h"

struct CROPOUTSAMPLEPROJECT_API FCropoutLandMap
{
	/** Everything inside Bounds is water until triangles are added. */
	void Initialize(const FBox2D& Bounds, double InCellSize);

	/** The highest surface of a cell counts. */
	void AddTriangle(const FVector& A, const FVector& B, const FVector& C);

	/** Call after the last triangle. Surface lower than MinHeight is not land. */
	void Finish(double MinHeight);

	bool IsValid() const { return Size.X > 0 && Size.Y > 0; }
	int32 Num() const { return Size.X * Size.Y; }

	/** INDEX_NONE outside of the grid. */
	int32 GetCell(const FVector& Location) const;
	/** Center of the cell, at the height of the surface. */
	FVector GetLocation(int32 Cell) const;

	/** Height of the surface, also of the sea floor. Not set where there is none. */
	TOptional<double> GetHeight(int32 Cell) const;

	bool IsLand(const int32 Cell) const { return ShoreDistances.IsValidIndex(Cell) && ShoreDistances[Cell] > 0; }
	/** Land that is at least Margin away from the shore. */
	bool IsInland(int32 Cell, double Margin) const;

	/** Distance from every cell to From over inland cells, in cm. Negative: cannot be reached. */
	void GetDistances(int32 From, double Margin, TArray<float>& OutDistances) const;

	/**
	 * Shortest way over inland cells from the nearest of Sources to Target. If Target cannot be reached, the way leads to the
	 * reachable cell closest to it. The first cell is the source, also if that one is too close to the shore.
	 */
	bool FindPath(TConstArrayView<int32> Sources, const FVector& Target, double Margin, TArray<int32>& OutCells) const;

	/** True if the straight line from A to B is inland all the way. */
	bool IsLineInland(const FVector& A, const FVector& B, double Margin) const;

private:
	FIntPoint ToPoint(const int32 Cell) const { return FIntPoint(Cell % Size.X, Cell / Size.X); }
	bool Contains(const FIntPoint& Point) const { return Point.X >= 0 && Point.Y >= 0 && Point.X < Size.X && Point.Y < Size.Y; }
	int32 ToCell(const FIntPoint& Point) const { return Point.Y * Size.X + Point.X; }

	/** Calls Visit(neighbour cell, distance) for the inland neighbours. Not diagonally past the corner of the water. */
	template<typename FunctionType>
	void ForEachInlandNeighbour(int32 Cell, double Margin, FunctionType&& Visit) const;

	FVector2D Origin = FVector2D::ZeroVector;
	double CellSize = 100.0;
	FIntPoint Size = FIntPoint::ZeroValue;
	TArray<float> Heights;
	/** In cells. 0: no land. */
	TArray<uint16> ShoreDistances;
};
