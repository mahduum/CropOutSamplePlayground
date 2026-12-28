#pragma once

// Path finding for thousands of villagers.
//
// The engine's NavMesh Path Follow task finds its path inside the StateTree, synchronously, the moment a state is entered.
// With thousands of villagers that puts an unbounded amount of path searches into a single frame. Here the work is split:
//
//   StateTree tasks   only WRITE A REQUEST into FCropoutPathRequestFragment and go to sleep. No NavMesh query.
//   Path request      UCropoutPathRequestProcessor answers at most N requests per frame (Project Settings > Cropout Mass),
//                     fills the engine's path fragments, starts the move and wakes the villager if it has to decide again.
//   Path continue     UCropoutPathContinueProcessor hands out the next piece of a long path and frees blocked villagers.
//                     Pure data, runs on any thread.
//   Walk task         Cropout Walk waits for the outcome: Succeeded at the end of the path, Failed if there is none.
//
// The searches still run on the game thread, one after another: FindPath is synchronous. The budget keeps the frame time
// flat; a burst of requests is spread over several frames. Moving them to worker threads is a later step.
//
// Reachability ("is there a path at all?") no longer needs a path search either: FCropoutNavRegions numbers the connected
// parts of the NavMesh, and two points are connected exactly when their polygons have the same number.

#include "AI/Navigation/NavigationTypes.h"
#include "Mass/CropoutInteractableTypes.h"
#include "MassEntityTypes.h"
#include "MassMovementTypes.h"
#include "MassProcessor.h"
#include "MassEntityQuery.h"
#include "CropoutNavigation.generated.h"

class ARecastNavMesh;
class UMassSignalSubsystem;

/** Where a villager's path request stands. */
UENUM()
enum class ECropoutPathState : uint8
{
	/** No request. */
	None,
	/** Waiting for UCropoutPathRequestProcessor. */
	Pending,
	/** A path was found and is being walked (or the villager was already there). */
	Following,
	/** No path to the destination. */
	Failed
};

/**
 * A villager's wish to walk somewhere, and the answer.
 * Written by StateTree tasks, answered by UCropoutPathRequestProcessor, read again by the Cropout Walk task.
 */
USTRUCT()
struct FCropoutPathRequestFragment : public FMassFragment
{
	GENERATED_BODY()

	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	FVector Destination = FVector::ZeroVector;

	/** Set by the finder tasks: Destination holds a point that can be requested. */
	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	bool bHasDestination = false;

	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	ECropoutPathState State = ECropoutPathState::None;

	/** Incremented for every request, so that a Walk task recognizes "my request" after the tree was interrupted. */
	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	uint16 Serial = 0;

	//~ Settings of the Walk task that made the request. Copied here, because the processor has no access to the task.
	UPROPERTY()
	FMassMovementStyleRef MovementStyle;

	UPROPERTY()
	float SpeedScale = 1.f;

	UPROPERTY()
	float EndDistance = 20.f;

	/** Blocked by others this close to the destination counts as arrived. Negative: the project setting. */
	UPROPERTY()
	float ArrivalDistance = -1.f;

	UPROPERTY()
	float CorridorWidth = 600.f;

	UPROPERTY()
	float OffsetFromBoundaries = 10.f;

	//~ Watching for villagers that are blocked, see UCropoutPathContinueProcessor.
	/** Where the villager was when it last got ahead, and for how long it has not since. */
	UPROPERTY()
	FVector ProgressLocation = FVector::ZeroVector;

	UPROPERTY()
	float BlockedSeconds = 0.f;

	UPROPERTY()
	uint8 BlockedRetries = 0;

	//~ The villager's own place in the grid of taken places. Written by UCropoutVillagerSubsystem only.
	FCropoutEntityGrid::FCellLocation PlaceCell;
	bool bHasPlace = false;

	void Request(const uint16 InSerial)
	{
		Serial = InSerial;
		State = ECropoutPathState::Pending;
		BlockedSeconds = 0.f;
		BlockedRetries = 0;
	}
};

/**
 * Answers path requests, at most a fixed number per frame.
 * Game thread: FindPath of the NavMesh is not made for parallel calls from Mass processors.
 */
UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutPathRequestProcessor : public UMassProcessor
{
	GENERATED_BODY()

public:
	UCropoutPathRequestProcessor();

protected:
	virtual void InitializeInternal(UObject& Owner, const TSharedRef<FMassEntityManager>& EntityManager) override;
	virtual void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
	virtual void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
	FMassEntityQuery RequestQuery;

	UPROPERTY(Transient)
	TObjectPtr<UMassSignalSubsystem> SignalSubsystem;
};

/**
 * Long paths are walked in pieces of a few points (the engine's "short path"). When a piece is done, this hands out the next
 * one. The engine leaves that to the StateTree, which would cost a tree tick per piece and villager. Runs on any thread.
 *
 * It also watches that walking villagers get ahead. Avoidance can hold one back for good: the others stand where it wants to
 * go. Nothing in the engine ends such a walk, it would stand there forever (settings: Blocked ...).
 */
UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutPathContinueProcessor : public UMassProcessor
{
	GENERATED_BODY()

public:
	UCropoutPathContinueProcessor();

protected:
	virtual void InitializeInternal(UObject& Owner, const TSharedRef<FMassEntityManager>& EntityManager) override;
	virtual void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
	virtual void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
	FMassEntityQuery FollowQuery;

	UPROPERTY(Transient)
	TObjectPtr<UMassSignalSubsystem> SignalSubsystem;
};

/**
 * Connected parts ("regions") of one NavMesh.
 * Two points can be connected by a path exactly when their polygons are in the same region. Built with a union-find over the
 * polygon neighbours: a few milliseconds for the whole island, done again only after the NavMesh changed.
 */
class CROPOUTSAMPLEPROJECT_API FCropoutNavRegions
{
public:
	/** Numbers the regions again. Returns false if the NavMesh has no data yet. */
	bool Rebuild(const ARecastNavMesh& NavMesh);

	/** Region of the polygon at Location, INDEX_NONE if there is no NavMesh near it. */
	int32 FindRegion(const ARecastNavMesh& NavMesh, const FVector& Location, const FVector& Extent) const;

	bool IsBuilt() const { return bBuilt; }
	int32 GetNumRegions() const { return NumRegions; }

	/** Ground area of a region in square meters, 0 for INDEX_NONE. */
	double GetRegionArea(const int32 Region) const { return RegionAreas.IsValidIndex(Region) ? RegionAreas[Region] : 0.0; }

	/** Tile update counter of the NavMesh when the regions were built. Differs from the live one: rebuild. */
	uint64 BuiltFromUpdateCount = 0;

private:
	TMap<NavNodeRef, int32> PolyRegions;
	/** Per region, in square meters. */
	TArray<double> RegionAreas;
	int32 NumRegions = 0;
	bool bBuilt = false;
};
