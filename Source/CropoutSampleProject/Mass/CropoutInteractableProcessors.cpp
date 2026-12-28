#include "Mass/CropoutInteractableProcessors.h"
#include "Engine/World.h"
#include "Mass/CropoutInteractableTypes.h"
#include "Mass/CropoutWorldSubsystem.h"
#include "MassCommands.h"
#include "MassCommonFragments.h"
#include "MassCommonTypes.h"
#include "MassExecutionContext.h"

// ---------------------------------------------------------------------------------------------------------------------
// Timer
// ---------------------------------------------------------------------------------------------------------------------

UCropoutInteractableTimerProcessor::UCropoutInteractableTimerProcessor()
	: TimerQuery(*this)
{
	ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::AllNetModes);
	ExecutionOrder.ExecuteInGroup = UE::Mass::ProcessorGroupNames::Tasks;
	bRequiresGameThreadExecution = false;
}

void UCropoutInteractableTimerProcessor::InitializeInternal(UObject& Owner, const TSharedRef<FMassEntityManager>& EntityManager)
{
	Super::InitializeInternal(Owner, EntityManager);
	WorldSubsystem = UWorld::GetSubsystem<UCropoutWorldSubsystem>(Owner.GetWorld());
}

void UCropoutInteractableTimerProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager)
{
	TimerQuery.AddRequirement<FCropoutTimerFragment>(EMassFragmentAccess::ReadWrite);
	TimerQuery.AddRequirement<FCropoutInteractableFragment>(EMassFragmentAccess::ReadOnly);
	TimerQuery.AddTagRequirement<FCropoutCropTag>(EMassFragmentPresence::All);
	TimerQuery.AddTagRequirement<FCropoutTimerActiveTag>(EMassFragmentPresence::All);
}

void UCropoutInteractableTimerProcessor::Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context)
{
	const TWeakObjectPtr<UCropoutWorldSubsystem> Subsystem = WorldSubsystem;
	TimerQuery.ParallelForEachEntityChunk(Context, [Subsystem](FMassExecutionContext& ChunkContext)
	{
		const float DeltaTime = ChunkContext.GetDeltaTimeSeconds();
		const TArrayView<FCropoutTimerFragment> Timers = ChunkContext.GetMutableFragmentView<FCropoutTimerFragment>();
		const TConstArrayView<FCropoutInteractableFragment> Interactables = ChunkContext.GetFragmentView<FCropoutInteractableFragment>();
		for (FMassExecutionContext::FEntityIterator It = ChunkContext.CreateEntityIterator(); It; ++It)
		{
			const FMassEntityHandle Entity = ChunkContext.GetEntity(It);
			Timers[It].Remaining -= DeltaTime;
			if (Timers[It].Remaining > 0.f && !Interactables[It].bRemoved)
			{
				continue;
			}
			ChunkContext.Defer().RemoveTag<FCropoutTimerActiveTag>(Entity);
			if (Interactables[It].bRemoved)
			{
				continue; // removed this frame
			}
			// The state, the grid and the meshes belong to the subsystem and are game thread only: deferred commands run
			// there, after the processors of this phase.
			ChunkContext.Defer().PushCommand<FMassDeferredSetCommand>([Subsystem, Entity](FMassEntityManager&)
			{
				if (UCropoutWorldSubsystem* World = Subsystem.Get())
				{
					World->OnTimerExpired(Entity);
				}
			});
		}
	});
}

// ---------------------------------------------------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------------------------------------------------

UCropoutConstructionProcessor::UCropoutConstructionProcessor()
	: SiteQuery(*this)
{
	ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::AllNetModes);
	// After the StateTrees, where villagers add their work.
	ExecutionOrder.ExecuteInGroup = UE::Mass::ProcessorGroupNames::Tasks;
	ExecutionOrder.ExecuteAfter.Add(UE::Mass::ProcessorGroupNames::Behavior);
	bRequiresGameThreadExecution = true; // changes instanced meshes and calls the game mode Blueprint
}

void UCropoutConstructionProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager)
{
	SiteQuery.AddRequirement<FCropoutInteractableFragment>(EMassFragmentAccess::ReadWrite);
	SiteQuery.AddRequirement<FTransformFragment>(EMassFragmentAccess::ReadOnly);
	SiteQuery.AddConstSharedRequirement<FCropoutInteractableTypeFragment>();
	SiteQuery.AddTagRequirement<FCropoutUnderConstructionTag>(EMassFragmentPresence::All);
	SiteQuery.AddSubsystemRequirement<UCropoutWorldSubsystem>(EMassFragmentAccess::ReadWrite);
}

void UCropoutConstructionProcessor::Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context)
{
	SiteQuery.ForEachEntityChunk(Context, [](FMassExecutionContext& ChunkContext)
	{
		UCropoutWorldSubsystem* World = ChunkContext.GetMutableSubsystem<UCropoutWorldSubsystem>();
		if (!World)
		{
			return;
		}
		// The type is the same for the whole chunk.
		const UCropoutInteractableType* Type = ChunkContext.GetConstSharedFragment<FCropoutInteractableTypeFragment>().Type;
		if (!Type)
		{
			return;
		}
		const TArrayView<FCropoutInteractableFragment> Sites = ChunkContext.GetMutableFragmentView<FCropoutInteractableFragment>();
		const TConstArrayView<FTransformFragment> Transforms = ChunkContext.GetFragmentView<FTransformFragment>();
		for (FMassExecutionContext::FEntityIterator It = ChunkContext.CreateEntityIterator(); It; ++It)
		{
			if (Sites[It].PendingWork > 0.f && !Sites[It].bRemoved)
			{
				World->ApplyConstruction(ChunkContext.GetEntity(It), *Type, Sites[It], Transforms[It].GetTransform());
			}
		}
	});
}

// ---------------------------------------------------------------------------------------------------------------------
// Grid
// ---------------------------------------------------------------------------------------------------------------------

UCropoutInteractableGridProcessor::UCropoutInteractableGridProcessor()
	: AddToGridQuery(*this)
{
	ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::AllNetModes);
	// Before the StateTrees, which search the grids.
	ExecutionOrder.ExecuteBefore.Add(UE::Mass::ProcessorGroupNames::Behavior);
	// The grids are read on the game thread by villager tasks and Blueprint calls: change them there too.
	bRequiresGameThreadExecution = true;
}

void UCropoutInteractableGridProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager)
{
	AddToGridQuery.AddRequirement<FTransformFragment>(EMassFragmentAccess::ReadOnly);
	AddToGridQuery.AddRequirement<FCropoutInteractableFragment>(EMassFragmentAccess::ReadOnly);
	AddToGridQuery.AddRequirement<FCropoutGridCellFragment>(EMassFragmentAccess::ReadWrite);
	AddToGridQuery.AddConstSharedRequirement<FCropoutInteractableTypeFragment>();
	AddToGridQuery.AddTagRequirement<FCropoutInteractableTag>(EMassFragmentPresence::All);
	AddToGridQuery.AddTagRequirement<FCropoutInGridTag>(EMassFragmentPresence::None);
	AddToGridQuery.AddSubsystemRequirement<UCropoutWorldSubsystem>(EMassFragmentAccess::ReadWrite);
}

void UCropoutInteractableGridProcessor::Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context)
{
	AddToGridQuery.ForEachEntityChunk(Context, [](FMassExecutionContext& ChunkContext)
	{
		UCropoutWorldSubsystem* World = ChunkContext.GetMutableSubsystem<UCropoutWorldSubsystem>();
		if (!World)
		{
			return;
		}
		// Type and state are the same for the whole chunk: the type is its shared fragment, the state its archetype's tag.
		const int32 TypeIndex = ChunkContext.GetConstSharedFragment<FCropoutInteractableTypeFragment>().TypeIndex;
		const ECropoutInteractableState State = ChunkContext.DoesArchetypeHaveTag<FCropoutReadyTag>() ? ECropoutInteractableState::Ready
			: ChunkContext.DoesArchetypeHaveTag<FCropoutHarvestTag>() ? ECropoutInteractableState::Harvest
			: ChunkContext.DoesArchetypeHaveTag<FCropoutUnderConstructionTag>() ? ECropoutInteractableState::UnderConstruction
			: ECropoutInteractableState::Idle;
		const int32 GridKey = UCropoutWorldSubsystem::GetGridKey(TypeIndex, State);
		FCropoutEntityGrid* Grid = World->GetGrid(GridKey);

		const TConstArrayView<FTransformFragment> Transforms = ChunkContext.GetFragmentView<FTransformFragment>();
		const TConstArrayView<FCropoutInteractableFragment> Interactables = ChunkContext.GetFragmentView<FCropoutInteractableFragment>();
		const TArrayView<FCropoutGridCellFragment> Cells = ChunkContext.GetMutableFragmentView<FCropoutGridCellFragment>();
		for (FMassExecutionContext::FEntityIterator It = ChunkContext.CreateEntityIterator(); It; ++It)
		{
			FCropoutGridCellFragment& Cell = Cells[It];
			const FCropoutGridItem Item{ChunkContext.GetEntity(It), FVector2f(FVector2D(Transforms[It].GetTransform().GetLocation()))};
			// Out of the grid of the old state.
			if (FCropoutEntityGrid* OldGrid = World->GetGrid(Cell.GridKey))
			{
				OldGrid->Remove(Item, Cell.Cell);
			}
			Cell.GridKey = INDEX_NONE;
			if (Grid && !Interactables[It].bRemoved)
			{
				Cell.Cell = Grid->Add(Item, World->GetFootprintBox(TypeIndex, Transforms[It].GetTransform()));
				Cell.GridKey = GridKey;
			}
			ChunkContext.Defer().AddTag<FCropoutInGridTag>(Item.Entity);
		}
	});
}

UCropoutInteractableGridRemover::UCropoutInteractableGridRemover()
	: Query(*this)
{
	ObservedTypes.Add(FCropoutGridCellFragment::StaticStruct());
	ObservedOperations = EMassObservedOperationFlags::Remove;
	ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::AllNetModes);
	bRequiresGameThreadExecution = true;
}

void UCropoutInteractableGridRemover::ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager)
{
	Query.AddRequirement<FCropoutGridCellFragment>(EMassFragmentAccess::ReadWrite);
	Query.AddSubsystemRequirement<UCropoutWorldSubsystem>(EMassFragmentAccess::ReadWrite);
}

void UCropoutInteractableGridRemover::Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context)
{
	Query.ForEachEntityChunk(Context, [](FMassExecutionContext& ChunkContext)
	{
		// Null while the world goes away: the grids are gone with it.
		UCropoutWorldSubsystem* World = ChunkContext.GetMutableSubsystem<UCropoutWorldSubsystem>();
		if (!World)
		{
			return;
		}
		const TArrayView<FCropoutGridCellFragment> Cells = ChunkContext.GetMutableFragmentView<FCropoutGridCellFragment>();
		for (FMassExecutionContext::FEntityIterator It = ChunkContext.CreateEntityIterator(); It; ++It)
		{
			if (FCropoutEntityGrid* Grid = World->GetGrid(Cells[It].GridKey))
			{
				Grid->Remove(FCropoutGridItem{ChunkContext.GetEntity(It)}, Cells[It].Cell);
			}
			Cells[It].GridKey = INDEX_NONE;
		}
	});
}
