#include "Mutants/CropoutTunnelField.h"

namespace
{
	/** The field is exact this many voxels away from the mesh. */
	constexpr double BandInVoxels = 2.5;

	int32 GetVoxel(const int32 X, const int32 Y, const int32 Z)
	{
		return X + FCropoutTunnelField::SizeXY * (Y + FCropoutTunnelField::SizeXY * Z);
	}
}

void FCropoutTunnelField::Build(const FCropoutTunnelTriangles& Triangles, const FBox& InBox)
{
	Box = InBox;
	const FVector Voxel = GetVoxelSize();
	Band = static_cast<float>(Voxel.GetMax() * BandInVoxels);
	const FIntVector Last(SizeXY - 1, SizeXY - 1, SizeZ - 1);

	/** Where two triangles are equally near, at an edge, the one seen more from the front knows the side. */
	struct FNearest
	{
		float DistanceSquared = MAX_flt;
		float Front = 0.f;
	};
	TArray<FNearest> Nearest;
	Nearest.SetNum(SizeXY * SizeXY * SizeZ);
	const double BandSquared = FMath::Square(static_cast<double>(Band));
	for (int32 First = 0; First + 2 < Triangles.Corners.Num(); First += 3)
	{
		const FVector& A = Triangles.Corners[First];
		const FVector& B = Triangles.Corners[First + 1];
		const FVector& C = Triangles.Corners[First + 2];
		// Left-handed, clockwise is the front.
		const FVector Normal = (C - A).Cross(B - A).GetSafeNormal();
		FBox Around(ForceInit);
		Around += A;
		Around += B;
		Around += C;
		Around = Around.ExpandBy(Band);
		if (Normal.IsZero() || !Around.Intersect(Box))
		{
			continue;
		}
		const FVector Low = (Around.Min - Box.Min) / Voxel;
		const FVector High = (Around.Max - Box.Min) / Voxel;
		for (int32 Z = FMath::Max(FMath::FloorToInt32(Low.Z), 0); Z <= FMath::Min(FMath::FloorToInt32(High.Z), Last.Z); ++Z)
		{
			for (int32 Y = FMath::Max(FMath::FloorToInt32(Low.Y), 0); Y <= FMath::Min(FMath::FloorToInt32(High.Y), Last.Y); ++Y)
			{
				for (int32 X = FMath::Max(FMath::FloorToInt32(Low.X), 0); X <= FMath::Min(FMath::FloorToInt32(High.X), Last.X); ++X)
				{
					const FVector Center = Box.Min + (FVector(X, Y, Z) + 0.5) * Voxel;
					const FVector Offset = Center - FMath::ClosestPointOnTriangleToPoint(Center, A, B, C);
					const double DistanceSquared = Offset.SizeSquared();
					if (DistanceSquared > BandSquared)
					{
						continue;
					}
					FNearest& Known = Nearest[GetVoxel(X, Y, Z)];
					const float Front = static_cast<float>(Offset.GetSafeNormal().Dot(Normal));
					const bool bSame = FMath::IsNearlyEqual(DistanceSquared, static_cast<double>(Known.DistanceSquared), 0.5);
					if (bSame ? FMath::Abs(Front) > FMath::Abs(Known.Front) : DistanceSquared < Known.DistanceSquared)
					{
						Known.DistanceSquared = static_cast<float>(DistanceSquared);
						Known.Front = Front;
					}
				}
			}
		}
	}
	Distances.SetNumUninitialized(Nearest.Num());
	for (int32 Index = 0; Index < Nearest.Num(); ++Index)
	{
		const float Distance = FMath::Min(FMath::Sqrt(Nearest[Index].DistanceSquared), Band);
		Distances[Index] = Nearest[Index].Front < 0.f ? -Distance : Distance;
	}
}

float FCropoutTunnelField::Sample(const FVector& Location) const
{
	if (Distances.IsEmpty())
	{
		return 0.f;
	}
	const FVector Place = (Location - Box.Min) / GetVoxelSize() - 0.5;
	const FVector Low(FMath::Floor(Place.X), FMath::Floor(Place.Y), FMath::Floor(Place.Z));
	const FVector Part = Place - Low;
	double Sum = 0.0;
	for (int32 Corner = 0; Corner < 8; ++Corner)
	{
		const FIntVector Step(Corner & 1, (Corner >> 1) & 1, Corner >> 2);
		const int32 X = FMath::Clamp(static_cast<int32>(Low.X) + Step.X, 0, SizeXY - 1);
		const int32 Y = FMath::Clamp(static_cast<int32>(Low.Y) + Step.Y, 0, SizeXY - 1);
		const int32 Z = FMath::Clamp(static_cast<int32>(Low.Z) + Step.Z, 0, SizeZ - 1);
		const double Weight = (Step.X ? Part.X : 1.0 - Part.X) * (Step.Y ? Part.Y : 1.0 - Part.Y) * (Step.Z ? Part.Z : 1.0 - Part.Z);
		Sum += Weight * Distances[GetVoxel(X, Y, Z)].GetFloat();
	}
	return static_cast<float>(Sum);
}
