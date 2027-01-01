#include "Mutants/CropoutLandMap.h"
#include "Algo/Reverse.h"

namespace
{
	constexpr float NoSurface = -UE_BIG_NUMBER;
	/** Protects the memory from a wrong cell size: 4 million cells. */
	constexpr int32 MaxCellsPerSide = 2048;

	const FIntPoint Neighbours[] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}};

	/** An open cell of a search. The heap keeps the one with the lowest cost first. */
	struct FOpenCell
	{
		int32 Cell = INDEX_NONE;
		float Cost = 0.f;
		bool operator<(const FOpenCell& Other) const { return Cost < Other.Cost; }
	};
}

void FCropoutLandMap::Initialize(const FBox2D& Bounds, const double InCellSize)
{
	const FVector2D Extent = Bounds.GetSize();
	CellSize = FMath::Max3(InCellSize, 1.0, Extent.GetMax() / (MaxCellsPerSide - 2));
	// One more cell on each side: the border is always water.
	Origin = Bounds.Min - FVector2D(CellSize);
	Size = FIntPoint(FMath::CeilToInt32(Extent.X / CellSize) + 2, FMath::CeilToInt32(Extent.Y / CellSize) + 2);
	Heights.Init(NoSurface, Num());
	ShoreDistances.Init(0, Num());
}

void FCropoutLandMap::AddTriangle(const FVector& A, const FVector& B, const FVector& C)
{
	const double Area = (B.X - A.X) * (C.Y - A.Y) - (C.X - A.X) * (B.Y - A.Y);
	if (!IsValid() || FMath::Abs(Area) < UE_KINDA_SMALL_NUMBER)
	{
		return; // vertical: covers nothing when seen from above
	}
	// Cells whose center lies inside the triangle.
	const auto FirstCenter = [this](const double Value, const double Start) { return FMath::CeilToInt32((Value - Start) / CellSize - 0.5); };
	const auto LastCenter = [this](const double Value, const double Start) { return FMath::FloorToInt32((Value - Start) / CellSize - 0.5); };
	const int32 MinX = FMath::Max(FirstCenter(FMath::Min3(A.X, B.X, C.X), Origin.X), 0);
	const int32 MinY = FMath::Max(FirstCenter(FMath::Min3(A.Y, B.Y, C.Y), Origin.Y), 0);
	const int32 MaxX = FMath::Min(LastCenter(FMath::Max3(A.X, B.X, C.X), Origin.X), Size.X - 1);
	const int32 MaxY = FMath::Min(LastCenter(FMath::Max3(A.Y, B.Y, C.Y), Origin.Y), Size.Y - 1);
	for (int32 Y = MinY; Y <= MaxY; ++Y)
	{
		for (int32 X = MinX; X <= MaxX; ++X)
		{
			const FVector2D P = Origin + FVector2D(X + 0.5, Y + 0.5) * CellSize;
			const double WeightB = ((P.X - A.X) * (C.Y - A.Y) - (C.X - A.X) * (P.Y - A.Y)) / Area;
			const double WeightC = ((B.X - A.X) * (P.Y - A.Y) - (P.X - A.X) * (B.Y - A.Y)) / Area;
			// Slightly outside counts too, so that no gap stays open between two triangles.
			if (WeightB >= -UE_KINDA_SMALL_NUMBER && WeightC >= -UE_KINDA_SMALL_NUMBER && WeightB + WeightC <= 1.0 + UE_KINDA_SMALL_NUMBER)
			{
				float& Height = Heights[ToCell(FIntPoint(X, Y))];
				Height = FMath::Max(Height, static_cast<float>(A.Z + WeightB * (B.Z - A.Z) + WeightC * (C.Z - A.Z)));
			}
		}
	}
}

void FCropoutLandMap::Finish(const double MinHeight)
{
	// Distance to the water, by spreading from the water into the land.
	constexpr uint16 Unknown = MAX_uint16;
	TArray<int32> Queue;
	for (int32 Cell = 0; Cell < Num(); ++Cell)
	{
		const FIntPoint Point = ToPoint(Cell);
		const bool bBorder = Point.X == 0 || Point.Y == 0 || Point.X == Size.X - 1 || Point.Y == Size.Y - 1;
		const bool bLand = !bBorder && Heights[Cell] >= MinHeight;
		ShoreDistances[Cell] = bLand ? Unknown : 0;
		if (!bLand)
		{
			Queue.Add(Cell);
		}
	}
	for (int32 Index = 0; Index < Queue.Num(); ++Index)
	{
		const int32 Cell = Queue[Index];
		for (const FIntPoint& Offset : Neighbours)
		{
			const FIntPoint Next = ToPoint(Cell) + Offset;
			if (Contains(Next) && ShoreDistances[ToCell(Next)] == Unknown)
			{
				ShoreDistances[ToCell(Next)] = ShoreDistances[Cell] + 1;
				Queue.Add(ToCell(Next));
			}
		}
	}
}

int32 FCropoutLandMap::GetCell(const FVector& Location) const
{
	const FIntPoint Point(FMath::FloorToInt32((Location.X - Origin.X) / CellSize), FMath::FloorToInt32((Location.Y - Origin.Y) / CellSize));
	return IsValid() && Contains(Point) ? ToCell(Point) : INDEX_NONE;
}

FVector FCropoutLandMap::GetLocation(const int32 Cell) const
{
	const FIntPoint Point = ToPoint(Cell);
	const float Height = Heights[Cell];
	return FVector(Origin + FVector2D(Point.X + 0.5, Point.Y + 0.5) * CellSize, Height > NoSurface ? Height : 0.f);
}

TOptional<double> FCropoutLandMap::GetHeight(const int32 Cell) const
{
	return Heights.IsValidIndex(Cell) && Heights[Cell] > NoSurface ? TOptional<double>(Heights[Cell]) : TOptional<double>();
}

bool FCropoutLandMap::IsInland(const int32 Cell, const double Margin) const
{
	return IsLand(Cell) && ShoreDistances[Cell] * CellSize > Margin;
}

template<typename FunctionType>
void FCropoutLandMap::ForEachInlandNeighbour(const int32 Cell, const double Margin, FunctionType&& Visit) const
{
	const FIntPoint Point = ToPoint(Cell);
	for (const FIntPoint& Offset : Neighbours)
	{
		const FIntPoint Next = Point + Offset;
		if (!Contains(Next) || !IsInland(ToCell(Next), Margin))
		{
			continue;
		}
		const bool bDiagonal = Offset.X != 0 && Offset.Y != 0;
		if (bDiagonal && (!IsInland(ToCell(Point + FIntPoint(Offset.X, 0)), Margin) || !IsInland(ToCell(Point + FIntPoint(0, Offset.Y)), Margin)))
		{
			continue;
		}
		Visit(ToCell(Next), static_cast<float>(CellSize * (bDiagonal ? UE_DOUBLE_SQRT_2 : 1.0)));
	}
}

void FCropoutLandMap::GetDistances(const int32 From, const double Margin, TArray<float>& OutDistances) const
{
	OutDistances.Init(-1.f, Num());
	if (!OutDistances.IsValidIndex(From))
	{
		return;
	}
	OutDistances[From] = 0.f;
	TArray<FOpenCell> Open;
	Open.HeapPush({From, 0.f});
	while (!Open.IsEmpty())
	{
		FOpenCell Current;
		Open.HeapPop(Current, EAllowShrinking::No);
		if (Current.Cost > OutDistances[Current.Cell])
		{
			continue; // a shorter way was found after this one was added
		}
		ForEachInlandNeighbour(Current.Cell, Margin, [&](const int32 Next, const float Length)
		{
			const float Distance = Current.Cost + Length;
			if (OutDistances[Next] < 0.f || Distance < OutDistances[Next])
			{
				OutDistances[Next] = Distance;
				Open.HeapPush({Next, Distance});
			}
		});
	}
}

bool FCropoutLandMap::FindPath(const TConstArrayView<int32> Sources, const FVector& Target, const double Margin, TArray<int32>& OutCells) const
{
	OutCells.Reset();
	const auto GetDistanceToTarget = [this, &Target](const int32 Cell)
	{
		return static_cast<float>(FVector::Dist2D(GetLocation(Cell), Target));
	};

	TArray<float> Costs;
	Costs.Init(UE_BIG_NUMBER, Num());
	TArray<int32> Previous;
	Previous.Init(INDEX_NONE, Num());
	TArray<FOpenCell> Open;
	for (const int32 Source : Sources)
	{
		if (Costs.IsValidIndex(Source) && Costs[Source] > 0.f)
		{
			Costs[Source] = 0.f;
			Open.HeapPush({Source, GetDistanceToTarget(Source)});
		}
	}

	const int32 TargetCell = GetCell(Target);
	int32 Best = INDEX_NONE;
	float BestDistance = UE_BIG_NUMBER;
	while (!Open.IsEmpty())
	{
		FOpenCell Current;
		Open.HeapPop(Current, EAllowShrinking::No);
		const float ToTarget = GetDistanceToTarget(Current.Cell);
		if (Current.Cost > Costs[Current.Cell] + ToTarget + UE_KINDA_SMALL_NUMBER)
		{
			continue;
		}
		if (ToTarget < BestDistance)
		{
			Best = Current.Cell;
			BestDistance = ToTarget;
		}
		if (Current.Cell == TargetCell)
		{
			Best = TargetCell; // also if a neighbour is just as close
			break;
		}
		ForEachInlandNeighbour(Current.Cell, Margin, [&](const int32 Next, const float Length)
		{
			const float Cost = Costs[Current.Cell] + Length;
			if (Cost < Costs[Next])
			{
				Costs[Next] = Cost;
				Previous[Next] = Current.Cell;
				Open.HeapPush({Next, Cost + GetDistanceToTarget(Next)});
			}
		});
	}
	for (int32 Cell = Best; Cell != INDEX_NONE; Cell = Previous[Cell])
	{
		OutCells.Add(Cell);
	}
	Algo::Reverse(OutCells);
	return !OutCells.IsEmpty();
}

bool FCropoutLandMap::IsLineInland(const FVector& A, const FVector& B, const double Margin) const
{
	const int32 Steps = FMath::Max(FMath::CeilToInt32(FVector::Dist2D(A, B) / (CellSize * 0.5)), 1);
	for (int32 Step = 0; Step <= Steps; ++Step)
	{
		if (!IsInland(GetCell(FMath::Lerp(A, B, static_cast<double>(Step) / Steps)), Margin))
		{
			return false;
		}
	}
	return true;
}
