#pragma once

// What the echo material has to know about the tunnels. Plain data without a world.
//
// A pixel only knows where it is. For rings that run along a tunnel, always across it, the material also needs the course of
// the tunnel: its segments, and at both ends of each one the way through the tunnels to every mutant. The planes at the ends
// are those of the cross sections in the mesh (ACropoutTunnelActor), so rings follow the bends like the mesh does.

#include "CoreMinimal.h"

class FCropoutTunnelNetwork;
struct FCropoutTunnelHole;

namespace CropoutEcho
{
	//~ The echo material has the same numbers (Saved/Analysis/Mutants/echo.hlsl).
	constexpr int32 MaxMutants = 16;
	constexpr int32 MaxHearts = 48;
	constexpr int32 MaxSegments = 256;

	/** Distance to a mutant that is out of reach. */
	constexpr float OutOfReach = 1.e6f;

	using FDistances = TStaticArray<float, MaxMutants>;
}

/** A straight piece of tunnel. */
struct FCropoutEchoSegment
{
	FVector From = FVector::ZeroVector;
	FVector To = FVector::ZeroVector;
	/** Normals of the cross sections at both ends, pointing from From to To. */
	FVector FromNormal = FVector::ForwardVector;
	FVector ToNormal = FVector::ForwardVector;
	/** Way through the tunnels to every mutant, cm. */
	CropoutEcho::FDistances FromDistance;
	CropoutEcho::FDistances ToDistance;
};

struct FCropoutEchoMap
{
	/** Every piece of tunnel that at least one mutant reaches, the nearest first. */
	TArray<FCropoutEchoSegment> Segments;
	/** From the center of the nest to every mutant. */
	CropoutEcho::FDistances NestDistance;
	/** There were more than MaxSegments. */
	bool bTooMany = false;

	/**
	 * @param Mutants  where they are, at most MaxMutants. One above the ground reaches the tunnels below it: the way down counts.
	 * @param NestRadius  the nest is a hall: a mutant anywhere in it has no way to go before its rings start
	 * @param Range    length of tunnel a mutant perceives in each direction
	 */
	CROPOUTSAMPLEPROJECT_API void Build(const FCropoutTunnelNetwork& Network, const FCropoutTunnelHole& Hole, TConstArrayView<FVector> Mutants,
		float TunnelRadius, float NestRadius, float Range);
};
