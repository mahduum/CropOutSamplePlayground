#pragma once

// A processor is a "system" of the entity component system: a function that runs once per frame for ALL entities with
// certain data. Nobody registers or calls these classes; the engine finds every UMassProcessor class, sorts them by their
// execution order and runs them in every game world. A processor always has the same three parts:
//
//   constructor        when and where it runs: order, game thread or not, client or server
//   ConfigureQueries   which data it needs, and whether it reads or writes it
//   Execute            the work, chunk by chunk
//
// The query is more than a filter. From the declared read/write access Mass works out which processors may run at the same
// time on different threads, so a wrong declaration is a threading bug.

#include "Mass/CropoutInteractableTypes.h"
#include "MassEntityQuery.h"
#include "MassObserverProcessor.h"
#include "MassProcessor.h"
#include "CropoutVillagerProcessors.generated.h"

/**
 * Villagers eat from the shared stock at a fixed interval.
 * Replaces one looping timer per villager actor. A timer per entity would mean thousands of callbacks; counting down one
 * float in a tight loop is cheaper and keeps the state in the entity.
 */
UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutVillagerHungerProcessor : public UMassProcessor
{
	GENERATED_BODY()

public:
	UCropoutVillagerHungerProcessor();

protected:
	virtual void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
	virtual void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
	FMassEntityQuery VillagerQuery;
};

/** Where a villager is in the grid of UCropoutVillagerSubsystem. Written by the two processors below only. */
USTRUCT()
struct FCropoutVillagerGridCellFragment : public FMassFragment
{
	GENERATED_BODY()

	FCropoutEntityGrid::FCellLocation Cell;
	bool bInGrid = false;
};

/**
 * Keeps the villager grid up to date while they walk. Costs a comparison per villager; only one that crosses into another
 * cell is filed again. The pattern of the engine's obstacle grid (UMassNavigationObstacleGridProcessor).
 */
UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutVillagerGridProcessor : public UMassProcessor
{
	GENERATED_BODY()

public:
	UCropoutVillagerGridProcessor();

protected:
	virtual void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
	virtual void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
	FMassEntityQuery VillagerQuery;
};

/** Takes a villager out of the grid, and frees its place, when it is destroyed. */
UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutVillagerGridRemover : public UMassObserverProcessor
{
	GENERATED_BODY()

public:
	UCropoutVillagerGridRemover();

protected:
	virtual void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
	virtual void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
	FMassEntityQuery Query;
};

/**
 * Moves the avatar actors to their entities and passes on job, load and action changes.
 * The only place where entity data flows to the actors.
 */
UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutVillagerAvatarSyncProcessor : public UMassProcessor
{
	GENERATED_BODY()

public:
	UCropoutVillagerAvatarSyncProcessor();

protected:
	virtual void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
	virtual void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
	FMassEntityQuery AvatarQuery;
};
