#pragma once

// Processors of the interactable entities. Both only visit entities that have something to do: a tag marks them, so the
// thousands of trees that just stand there cost nothing.
//
//   Timer         crops that grow. Counts down on worker threads; only the moment a crop is ready goes to the game thread.
//   Construction  buildings and bridge pieces with work done this frame: stage meshes, completion, the next bridge piece.
//   Grid          files new interactables, and those whose state changed, in the spatial grid of their type and state.
//   Grid remover  observer: takes destroyed interactables out of their grid.
//
// The grid pair follows the engine's obstacle grid (UMassNavigationObstacleGridProcessor and its remover): a tag marks the
// entities that are filed, a fragment remembers where.

#include "MassObserverProcessor.h"
#include "MassProcessor.h"
#include "MassEntityQuery.h"
#include "CropoutInteractableProcessors.generated.h"

class UCropoutWorldSubsystem;

UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutInteractableTimerProcessor : public UMassProcessor
{
	GENERATED_BODY()

public:
	UCropoutInteractableTimerProcessor();

protected:
	virtual void InitializeInternal(UObject& Owner, const TSharedRef<FMassEntityManager>& EntityManager) override;
	virtual void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
	virtual void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
	FMassEntityQuery TimerQuery;

	/** Only handed to deferred commands, which run on the game thread. Never used by the workers themselves. */
	TWeakObjectPtr<UCropoutWorldSubsystem> WorldSubsystem;
};

UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutConstructionProcessor : public UMassProcessor
{
	GENERATED_BODY()

public:
	UCropoutConstructionProcessor();

protected:
	virtual void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
	virtual void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
	FMassEntityQuery SiteQuery;
};

UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutInteractableGridProcessor : public UMassProcessor
{
	GENERATED_BODY()

public:
	UCropoutInteractableGridProcessor();

protected:
	virtual void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
	virtual void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
	/** Interactables not in the grid of their current state (new, or the state changed). */
	FMassEntityQuery AddToGridQuery;
};

UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutInteractableGridRemover : public UMassObserverProcessor
{
	GENERATED_BODY()

public:
	UCropoutInteractableGridRemover();

protected:
	virtual void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
	virtual void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
	FMassEntityQuery Query;
};
