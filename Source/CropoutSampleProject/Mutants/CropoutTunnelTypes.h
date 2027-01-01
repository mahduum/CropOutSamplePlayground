#pragma once

#include "Mutants/CropoutMutantTypes.h"
#include "Segments/CropoutSegmentTypes.h"
#include "CropoutTunnelTypes.generated.h"

/** Shape and speed of the tunnels. */
USTRUCT(BlueprintType)
struct FCropoutTunnelSettings
{
	GENERATED_BODY()

	/** Below the surface. More than the height of the sloped shore, or tunnels could be seen from outside. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Depth", meta = (ClampMin = "100", Units = "cm"))
	float Depth = 700.f;

	/** Tunnels go up and down by up to this much. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Depth", meta = (ClampMin = "0", Units = "cm"))
	float DepthVariation = 120.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Depth", meta = (ClampMin = "100", Units = "cm"))
	float NestDepth = 1200.f;

	/** Steepest climb, as height per length. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Depth", meta = (ClampMin = "0.05", ClampMax = "1"))
	float MaxSlope = 0.35f;

	/** Tunnels and nest keep this distance to the shore. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Course", meta = (ClampMin = "0", Units = "cm"))
	float ShoreMargin = 400.f;

	/** Distance between two points of a tunnel. Shorter: rounder bends, more triangles. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Course", meta = (ClampMin = "50", Units = "cm"))
	float SegmentLength = 200.f;

	/** Tunnels swing to the sides by up to this much instead of going straight. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Course", meta = (ClampMin = "0", Units = "cm"))
	float Wander = 250.f;

	/** Length of one swing. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Course", meta = (ClampMin = "200", Units = "cm"))
	float WanderLength = 2500.f;

	/** A tunnel that comes this close to another one joins it. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Course", meta = (ClampMin = "0", Units = "cm"))
	float JoinDistance = 350.f;

	/** Length dug per second, for each place where mutants dig. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Digging", meta = (ClampMin = "1", Units = "cm/s"))
	float DigSpeed = 40.f;

	/** At how many places mutants dig at the same time. A tunnel that waits to branch off from another one counts. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Digging", meta = (ClampMin = "1", ClampMax = "8"))
	int32 MaxDigs = 2;

	/**
	 * Inner height and width of a tunnel. Two mutants must be able to pass each other: side by side they are 200 cm wide and
	 * 160 cm tall, which needs a round tunnel of at least 256 cm.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Shape", meta = (ClampMin = "40", Units = "cm"))
	float Height = 260.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Shape", meta = (ClampMin = "50", Units = "cm"))
	float NestRadius = 450.f;

	/** Corners of the cross section. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Shape", meta = (ClampMin = "6", ClampMax = "24"))
	int32 RadialSteps = 12;

	/** The points of a tunnel are in the middle of its round cross section. */
	float GetRadius() const { return Height * 0.5f; }
};

/** A point of the tunnels. The first one is the nest. */
USTRUCT(BlueprintType)
struct FCropoutTunnelNode
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	FVector Location = FVector::ZeroVector;

	/** The point it was dug from. INDEX_NONE for the nest. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	int32 Parent = INDEX_NONE;

	/** Length of the tunnel back to the nest, cm. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	float Distance = 0.f;
};

/** Two tunnels that met. */
USTRUCT(BlueprintType)
struct FCropoutTunnelLink
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	int32 From = INDEX_NONE;

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	int32 To = INDEX_NONE;
};

/** The way up to the surface during an attack. Not saved. */
struct FCropoutTunnelHole
{
	/** The point of the tunnels it starts from. INDEX_NONE: there is none. */
	int32 Node = INDEX_NONE;
	FVector Location = FVector::ZeroVector;
};

/** A tunnel that is being dug. */
USTRUCT(BlueprintType)
struct FCropoutTunnelDig
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	FVector Target = FVector::ZeroVector;

	/** Points still to dig, the next one first. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	TArray<FVector> Path;

	/** Where it branched off. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	int32 StartNode = INDEX_NONE;

	/** The last point dug. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	int32 EndNode = INDEX_NONE;

	/** Length already dug from End Node towards the next point, cm. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	float Progress = 0.f;
};

/** All tunnels, as they are saved. The meshes are built from this. */
USTRUCT(BlueprintType)
struct FCropoutTunnelRecord
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	TArray<FCropoutTunnelNode> Nodes;

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	TArray<FCropoutTunnelLink> Links;

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	TArray<FCropoutTunnelDig> Digs;

	/** Targets whose tunnel will branch off from one that is not dug that far yet. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	TArray<FVector> Waiting;

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	int32 Seed = 0;
};

/** Everything about the mutants and the time of day that is saved. Empty in a save from before there were mutants. */
USTRUCT(BlueprintType)
struct FCropoutMutantRecord
{
	GENERATED_BODY()

	/** Negative: not saved yet, the day starts as in a new game. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	float Hour = -1.f;

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	FCropoutTunnelRecord Tunnels;

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	FCropoutNestRecord Nest;

	/** Tunnels made of pieces. Then Tunnels is empty. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	FCropoutSegmentRecord Segments;
};
