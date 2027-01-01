#pragma once

// The bursts of sonar the mutants have sent, and where their rings are now. Plain data without a world.
//
// A burst remembers the place it was sent from and its course from there: every tunnel within range, in all directions. So its
// rings keep their way while the mutant walks on, and no branch is left out. The particles around a ring are the work of the GPU
// (Saved/Analysis/NiagaraLab/rings.hlsl), it only gets the place and the direction of every ring.

#include "CoreMinimal.h"
#include "Mass/EntityHandle.h"

class FCropoutTunnelNetwork;
struct FCropoutTunnelHole;

struct FCropoutSonarSource
{
	FMassEntityHandle Mutant;
	FVector Location = FVector::ZeroVector;
};

struct FCropoutSonarSettings
{
	/** Seconds between two bursts of a mutant. */
	float Interval = 0.5f;
	/** cm/s */
	float Speed = 800.f;
	/** Length of tunnel a burst runs in every direction, cm. */
	float Range = 3000.f;
	float TunnelRadius = 130.f;
	float NestRadius = 450.f;
	/** The leading ring leaves an after-image behind every so many seconds. 0: none. */
	float AfterImageInterval = 0.f;
	/** Seconds an after-image stays. */
	float AfterImageLifetime = 0.f;
};

struct FCropoutSonarRing
{
	/** Age of a ring that travels. */
	static constexpr float Leading = -1.f;

	FVector Center = FVector::ZeroVector;
	/** Along the tunnel, away from the mutant. */
	FVector Forward = FVector::ForwardVector;
	/** From where the burst was sent, cm. */
	float Way = 0.f;
	/** Of an after-image: seconds since the leading ring was here. */
	float Age = Leading;
};

class CROPOUTSAMPLEPROJECT_API FCropoutSonar
{
public:
	/** Sends the bursts that are due at Now and forgets those that have run out. */
	void Advance(const FCropoutTunnelNetwork& Network, const FCropoutTunnelHole& Hole, TConstArrayView<FCropoutSonarSource> Sources, double Now,
		const FCropoutSonarSettings& Settings);

	/** All rings at Now. If there are more than MaxRings, those farthest from their mutants are missing. */
	void GetRings(double Now, const FCropoutSonarSettings& Settings, int32 MaxRings, TArray<FCropoutSonarRing>& OutRings) const;

	void Reset();

private:
	/** A straight piece of tunnel, in the direction the burst runs. */
	struct FPiece
	{
		FVector From;
		FVector To;
		FVector FromNormal;
		FVector ToNormal;
		float FromWay;
		float ToWay;
	};

	struct FBurst
	{
		double Time = 0.0;
		TArray<FPiece> Course;
	};

	static void AddRings(const FBurst& Burst, float Way, float Age, TArray<FCropoutSonarRing>& OutRings);

	TArray<FBurst> Bursts;
	/** When every mutant sends again. */
	TMap<FMassEntityHandle, double> NextTimes;
};
