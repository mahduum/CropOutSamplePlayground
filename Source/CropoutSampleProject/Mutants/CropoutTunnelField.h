#pragma once

// Distance field of the tunnel mesh, for particles that cling to it. The engine makes none for meshes built while playing.
// Needs only triangles, so it does not matter where a mesh comes from. Plain data without a world: may run on any thread.

#include "CoreMinimal.h"

/** Triangles, three corners each, in world space. Seen from inside the tunnel, as the tunnel meshes are drawn. */
struct FCropoutTunnelTriangles
{
	TArray<FVector> Corners;
};

struct CROPOUTSAMPLEPROJECT_API FCropoutTunnelField
{
	/** Voxels. Tunnels lie flat in the ground: fewer are needed for the height. */
	static constexpr int32 SizeXY = 160;
	static constexpr int32 SizeZ = 48;

	FBox Box = FBox(ForceInit);
	/** cm to the mesh, positive inside the tunnel. X first, then Y, then Z. Nowhere more than Band. */
	TArray<FFloat16> Distances;
	float Band = 0.f;

	void Build(const FCropoutTunnelTriangles& Triangles, const FBox& InBox);

	FVector GetVoxelSize() const { return Box.GetSize() / FVector(SizeXY, SizeXY, SizeZ); }
	/** Interpolated like the GPU does. */
	float Sample(const FVector& Location) const;
};
