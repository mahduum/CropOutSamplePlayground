#pragma once

// Tunnels made of pieces on a grid: shafts, corridors and chambers.
//
//   GRID      one cell is 2 x 2 m and 2 m high, floors are 4 m apart. Place.X and Place.Y count cells, a cell is centered on a
//             whole multiple of 2 m like everything the player builds. Place.Z counts floors: 0 is the ground, -1 the first floor.
//   NETWORK   FCropoutSegmentNetwork: the cells and which of their sides are open. The order of digging and walking follow from it.
//   PLANNER   CropoutSegmentPlanner: turns what the player draws, or where mutants want to go, into new cells, or says why not.
//   LAYOUT    CropoutSegmentLayout: which meshes show a cell.
//   WORLD     UCropoutSegmentSubsystem keeps the network, lets villagers and mutants dig; ACropoutSegmentActor shows it.
//
// Independent of the procedural tunnels (CropoutTunnelNetwork). The mutants walk along points in both cases: in a level with
// segments these points are made from the cells.

#include "CoreMinimal.h"
#include "CropoutSegmentTypes.generated.h"

/** A side of a cell. Counted like a yaw in steps of 90 degrees. */
UENUM()
enum class ECropoutSide : uint8
{
	PlusX,
	PlusY,
	MinusX,
	MinusY
};

/** Several sides of a cell. */
UENUM(meta = (Bitflags, UseEnumValuesAsMaskValuesInEditor = "true"))
enum class ECropoutSideFlags : uint8
{
	None = 0 UMETA(Hidden),
	PlusX = 1 << 0,
	PlusY = 1 << 1,
	MinusX = 1 << 2,
	MinusY = 1 << 3,
	All = PlusX | PlusY | MinusX | MinusY UMETA(Hidden)
};
ENUM_CLASS_FLAGS(ECropoutSideFlags);

/** How far a piece is dug. */
UENUM(BlueprintType)
enum class ECropoutSegmentStage : uint8
{
	/** Reserved. */
	Planned,
	/** Half filled with earth. */
	Started,
	Half,
	/** Done: can be walked through. */
	Full
};

/** Who digs a piece. Also decides which set of meshes it is made of. */
UENUM(BlueprintType)
enum class ECropoutDigger : uint8
{
	Villagers,
	Mutants
};

namespace CropoutSegments
{
	constexpr double CellSize = 200.0;
	constexpr double FloorHeight = 400.0;
	/** Inner height of a corridor. */
	constexpr double CorridorHeight = 200.0;

	/** Where the ladder is climbed, from the middle of the cell. */
	inline constexpr double ClimbDistance = 48.0;

	/** From the middle of a cell to the floor beside the opening of a shaft that goes on below. The opening ends 25 cm behind the middle. */
	inline constexpr double BesideOpening = 60.0;

	constexpr int32 NumSides = 4;
	/** Floor number of the ground. */
	constexpr int32 GroundFloor = 0;
	/** How far the middle of the ladder is from the middle of its cell. */
	constexpr double LadderDistance = 84.0;

	inline ECropoutSide Turn(const ECropoutSide Side, const int32 Quarters) { return static_cast<ECropoutSide>((static_cast<int32>(Side) + Quarters) & 3); }
	inline ECropoutSide Opposite(const ECropoutSide Side) { return Turn(Side, 2); }
	inline ECropoutSideFlags ToFlag(const ECropoutSide Side) { return static_cast<ECropoutSideFlags>(1 << static_cast<int32>(Side)); }
	inline double GetYaw(const ECropoutSide Side) { return static_cast<int32>(Side) * 90.0; }

	inline FIntVector GetStep(const ECropoutSide Side)
	{
		switch (Side)
		{
		case ECropoutSide::PlusX: return FIntVector(1, 0, 0);
		case ECropoutSide::PlusY: return FIntVector(0, 1, 0);
		case ECropoutSide::MinusX: return FIntVector(-1, 0, 0);
		default: return FIntVector(0, -1, 0);
		}
	}

	/** The middle of the cell on its floor. */
	inline FVector GetLocation(const FIntVector& Place) { return FVector(Place.X * CellSize, Place.Y * CellSize, Place.Z * FloorHeight); }
	/** The cell of a floor at a location. */
	inline FIntVector GetPlace(const FVector& Location, const int32 Floor)
	{
		return FIntVector(FMath::RoundToInt32(Location.X / CellSize), FMath::RoundToInt32(Location.Y / CellSize), Floor);
	}
}

/** One cell of the tunnels: 2 x 2 m of a corridor or chamber, or the foot of a shaft. */
USTRUCT(BlueprintType)
struct FCropoutSegmentCell
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Tunnels")
	FIntVector Place = FIntVector::ZeroValue;

	/** Where the diggers stand: the cell it is dug from. On the ground (Z = 0) for the first piece of a shaft. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Tunnels")
	FIntVector From = FIntVector::ZeroValue;

	/** Sides without a wall as soon as both cells are dug. */
	UPROPERTY(SaveGame)
	ECropoutSideFlags Open = ECropoutSideFlags::None;

	/** A shaft with a ladder leads up to the floor above, or to the ground. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Tunnels")
	bool bShaftUp = false;

	/** The wall the ladder of that shaft hangs on. */
	UPROPERTY(SaveGame)
	ECropoutSide LadderSide = ECropoutSide::PlusX;

	/** Too close to water: full of it once it is dug, nobody can pass. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Tunnels")
	bool bFlooded = false;

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Tunnels")
	ECropoutDigger Digger = ECropoutDigger::Villagers;

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Tunnels")
	ECropoutSegmentStage Stage = ECropoutSegmentStage::Planned;

	/** Part of the work that is done, 0 to 1. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Tunnels")
	float Progress = 0.f;

	bool IsDug() const { return Stage == ECropoutSegmentStage::Full; }
	bool CanBeEntered() const { return IsDug() && !bFlooded; }
	bool IsEntrance() const { return bShaftUp && Place.Z == CropoutSegments::GroundFloor - 1; }
	bool IsOpen(const ECropoutSide Side) const { return EnumHasAnyFlags(Open, CropoutSegments::ToFlag(Side)); }
};

/** All cells, as they are saved. */
USTRUCT(BlueprintType)
struct FCropoutSegmentRecord
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Tunnels")
	TArray<FCropoutSegmentCell> Cells;

	/** The middle of the chamber of the mutants. INDEX_NONE: there is none. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Tunnels")
	int32 Nest = INDEX_NONE;
};
