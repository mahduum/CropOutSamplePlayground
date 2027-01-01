#pragma once

// From a drawing to new cells. The planner only reads the network and returns what would be built, or what is in the way and
// where. The preview shows exactly that, and building adds exactly that.

#include "Segments/CropoutSegmentNetwork.h"
#include "CropoutSegmentPlanner.generated.h"

UENUM(BlueprintType)
enum class ECropoutSegmentKind : uint8
{
	Shaft,
	Corridor
};

/** Why something cannot be built. */
UENUM(BlueprintType)
enum class ECropoutSegmentProblem : uint8
{
	None,
	/** A corridor has to begin in a tunnel. */
	NoTunnelHere UMETA(DisplayName = "Start in a shaft or a tunnel"),
	/** Along X or Y, on one floor. */
	NotStraight UMETA(DisplayName = "Only straight along the grid"),
	TooShort UMETA(DisplayName = "Too short"),
	TooLong UMETA(DisplayName = "Too long"),
	LadderInTheWay UMETA(DisplayName = "The ladder is in the way"),
	/** Shafts need cells that are free. */
	TunnelInTheWay UMETA(DisplayName = "There is a tunnel already"),
	/** The entrance needs 2 x 2 m of free ground. */
	GroundNotFree UMETA(DisplayName = "The ground is not free here"),
	/** Nobody could get there. */
	Flooded UMETA(DisplayName = "The start is under water"),
	NothingToOpen UMETA(DisplayName = "No tunnel next to it"),
	NotAllowed UMETA(DisplayName = "Villagers do not dig in this level")
};

/** How a new run is connected. */
UENUM(BlueprintType)
enum class ECropoutSegmentChoice : uint8
{
	//~ The end of a corridor.
	/** Breaks through to the tunnel straight ahead. */
	Join UMETA(DisplayName = "Join the tunnel ahead"),
	DeadEnd UMETA(DisplayName = "Dead end"),
	//~ Its sides.
	/** No walls to tunnels alongside: together they become a chamber. */
	OpenSides UMETA(DisplayName = "Open the walls to neighbours"),
	KeepWalls UMETA(DisplayName = "Keep the walls"),
	//~ A shaft.
	LadderPlusX UMETA(DisplayName = "Ladder on the east side"),
	LadderPlusY UMETA(DisplayName = "Ladder on the south side"),
	LadderMinusX UMETA(DisplayName = "Ladder on the west side"),
	LadderMinusY UMETA(DisplayName = "Ladder on the north side")
};

/** A choice and, if it is not possible, the reason. Impossible ones are shown too. */
USTRUCT(BlueprintType)
struct FCropoutSegmentOption
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Cropout|Tunnels")
	ECropoutSegmentChoice Choice = ECropoutSegmentChoice::DeadEnd;

	UPROPERTY(BlueprintReadOnly, Category = "Cropout|Tunnels")
	ECropoutSegmentProblem Problem = ECropoutSegmentProblem::None;
};

/** What the new run makes of the cell it begins or ends in. Only for showing it. */
UENUM(BlueprintType)
enum class ECropoutSegmentJunction : uint8
{
	None UMETA(DisplayName = "Dead end"),
	Straight UMETA(DisplayName = "Straight on"),
	Turn,
	TJunction UMETA(DisplayName = "T-junction"),
	Crossing
};

/** What is drawn. */
struct FCropoutSegmentDrawing
{
	ECropoutSegmentKind Kind = ECropoutSegmentKind::Corridor;
	/** Where it begins: a cell of a tunnel, or for a shaft the ground. */
	FIntVector From = FIntVector::ZeroValue;
	/** The last cell of a corridor, or the lowest one of a shaft. */
	FIntVector To = FIntVector::ZeroValue;
	ECropoutDigger Digger = ECropoutDigger::Villagers;
	/** Wanted options. If one is not possible, the best possible one is taken. */
	TOptional<ECropoutSegmentChoice> End;
	TOptional<ECropoutSegmentChoice> Side;
};

/** What would be built. */
struct FCropoutSegmentPlan
{
	ECropoutSegmentProblem Problem = ECropoutSegmentProblem::None;
	FIntVector ProblemPlace = FIntVector::ZeroValue;

	TArray<FCropoutSegmentCell> Cells;
	TArray<FCropoutSegmentOpening> Openings;
	/** Cells it passes through or joins that exist already. */
	TArray<FIntVector> Existing;

	/** Best first. Empty if there is nothing to choose. */
	TArray<FCropoutSegmentOption> EndOptions;
	TArray<FCropoutSegmentOption> SideOptions;
	int32 EndOption = INDEX_NONE;
	int32 SideOption = INDEX_NONE;

	ECropoutSegmentJunction StartJunction = ECropoutSegmentJunction::None;
	int32 NumFlooded = 0;

	bool IsPossible() const { return Problem == ECropoutSegmentProblem::None && (!Cells.IsEmpty() || !Openings.IsEmpty()); }
};

/** What the planner has to know about the island. */
struct FCropoutSegmentGround
{
	/** An entrance can stand on the ground of this cell. */
	TFunction<bool(const FIntVector&)> IsFreeForEntrance;
	/** A cell here fills with water. */
	TFunction<bool(const FIntVector&)> IsFlooded;
	/** The one who draws knows the tunnel here. Unknown ones are not offered as connections, which would give them away. */
	TFunction<bool(const FIntVector&)> IsKnown;
	/** Cells of one run. */
	int32 MaxLength = 50;
};

namespace CropoutSegmentPlanner
{
	CROPOUTSAMPLEPROJECT_API FCropoutSegmentPlan Plan(const FCropoutSegmentNetwork& Network, const FCropoutSegmentDrawing& Drawing, const FCropoutSegmentGround& Ground);

	/**
	 * Corridors from the network to Target on its floor, where every cell stays dry. Starts at the cells in Sources with the shortest way.
	 * Changes Network as if they were built, so that each run can begin in the one before.
	 * @return false if there is no way
	 */
	CROPOUTSAMPLEPROJECT_API bool PlanWay(FCropoutSegmentNetwork& Network, TConstArrayView<int32> Sources, const FIntVector& Target, ECropoutDigger Digger,
		const FCropoutSegmentGround& Ground, int32 MaxSearch, TArray<FCropoutSegmentPlan>& OutPlans);

	CROPOUTSAMPLEPROJECT_API ECropoutSegmentJunction GetJunction(ECropoutSideFlags Open);
}
