#include "Mass/CropoutVillagerProcessors.h"
#include "Engine/World.h"
#include "GameFramework/GameModeBase.h"
#include "Mass/CropoutBlueprintBridge.h"
#include "Mass/CropoutMassTypes.h"
#include "Mass/CropoutInstancedAnimation.h"
#include "Mass/CropoutVillagerAvatar.h"
#include "Mass/CropoutNavigation.h"
#include "Mass/CropoutVillagerSubsystem.h"
#include "Mass/EntityFragments.h"
#include "MassActorSubsystem.h"
#include "MassCommonTypes.h"
#include "MassExecutionContext.h"
#include "MassMovementFragments.h"
#include "MassNavigationFragments.h"
#include "MassNavigationProcessors.h"
#include "Segments/CropoutSegmentVillagers.h"
#include "SmoothOrientation/MassSmoothOrientationProcessors.h"

UCropoutVillagerHungerProcessor::UCropoutVillagerHungerProcessor()
	// Passing the processor registers the query with it. An unregistered query is an error when it is used.
	: VillagerQuery(*this)
{
	// Game rules run on the side with authority only. Displaying things (below) runs everywhere.
	ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::Standalone | EProcessorExecutionFlags::Server);
	// Groups are named stations of the frame that other processors can place themselves before or after.
	ExecutionOrder.ExecuteInGroup = UE::Mass::ProcessorGroupNames::Behavior;
	bRequiresGameThreadExecution = true; // calls the game mode
}

void UCropoutVillagerHungerProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager)
{
	// ReadWrite, because the countdown is changed. The shared parameters are const by type, so there is no access to choose.
	VillagerQuery.AddRequirement<FCropoutVillagerFragment>(EMassFragmentAccess::ReadWrite);
	VillagerQuery.AddConstSharedRequirement<FCropoutVillagerParameters>();
	VillagerQuery.AddTagRequirement<FCropoutVillagerTag>(EMassFragmentPresence::All);
}

void UCropoutVillagerHungerProcessor::Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context)
{
	// Collects what is eaten, so that the stock is changed once per resource and not once per villager.
	TMap<uint8, int32> Eaten;
	// The function is called once per chunk, not once per villager. Inside, all villagers of the chunk are a plain array.
	VillagerQuery.ForEachEntityChunk(Context, [&Eaten](FMassExecutionContext& ChunkContext)
	{
		const FCropoutVillagerParameters& Parameters = ChunkContext.GetConstSharedFragment<FCropoutVillagerParameters>();
		if (Parameters.EatInterval <= 0.f || Parameters.FoodPerMeal <= 0)
		{
			return;
		}
		const float DeltaTime = ChunkContext.GetDeltaTimeSeconds();
		for (FCropoutVillagerFragment& Villager : ChunkContext.GetMutableFragmentView<FCropoutVillagerFragment>())
		{
			Villager.TimeToNextMeal -= DeltaTime;
			if (Villager.TimeToNextMeal <= 0.f)
			{
				// Add instead of set: the time that is overdue is kept, so the average interval does not depend on the frame rate.
				Villager.TimeToNextMeal += Parameters.EatInterval;
				Eaten.FindOrAdd(Parameters.FoodResource) += Parameters.FoodPerMeal;
			}
		}
	});

	// Only now, after the iteration, call the game mode. It runs Blueprint code we do not control: it updates the UI and
	// may end the game. While chunks are being visited nothing may happen that could add, remove or change entities.
	const UWorld* World = EntityManager.GetWorld();
	if (AGameModeBase* GameMode = World ? World->GetAuthGameMode() : nullptr)
	{
		for (const TPair<uint8, int32>& Meal : Eaten)
		{
			CropoutBlueprintBridge::ConsumeResource(*GameMode, Meal.Key, Meal.Value);
		}
	}
}

UCropoutVillagerGridProcessor::UCropoutVillagerGridProcessor()
	: VillagerQuery(*this)
{
	ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::AllNetModes);
	ExecutionOrder.ExecuteAfter.Add(UE::Mass::ProcessorGroupNames::Movement);
	bRequiresGameThreadExecution = true; // the player's input reads the grid there
}

void UCropoutVillagerGridProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager)
{
	VillagerQuery.AddRequirement<FTransformFragment>(EMassFragmentAccess::ReadOnly);
	VillagerQuery.AddRequirement<FCropoutVillagerGridCellFragment>(EMassFragmentAccess::ReadWrite);
	VillagerQuery.AddTagRequirement<FCropoutBelowGroundTag>(EMassFragmentPresence::None);
	VillagerQuery.AddConstSharedRequirement<FCropoutVillagerParameters>();
	VillagerQuery.AddSubsystemRequirement<UCropoutVillagerSubsystem>(EMassFragmentAccess::ReadWrite);
}

void UCropoutVillagerGridProcessor::Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context)
{
	VillagerQuery.ForEachEntityChunk(Context, [](FMassExecutionContext& ChunkContext)
	{
		UCropoutVillagerSubsystem* Subsystem = ChunkContext.GetMutableSubsystem<UCropoutVillagerSubsystem>();
		if (!Subsystem)
		{
			return;
		}
		FCropoutEntityGrid& Grid = Subsystem->GetMutableGrid();
		const FVector Extent(ChunkContext.GetConstSharedFragment<FCropoutVillagerParameters>().AgentRadius);
		const TConstArrayView<FTransformFragment> Transforms = ChunkContext.GetFragmentView<FTransformFragment>();
		const TArrayView<FCropoutVillagerGridCellFragment> Cells = ChunkContext.GetMutableFragmentView<FCropoutVillagerGridCellFragment>();
		for (FMassExecutionContext::FEntityIterator It = ChunkContext.CreateEntityIterator(); It; ++It)
		{
			const FCropoutGridItem Item{ChunkContext.GetEntity(It)};
			const FBox Bounds = FBox::BuildAABB(Transforms[It].GetTransform().GetLocation(), Extent);
			FCropoutVillagerGridCellFragment& Cell = Cells[It];
			Cell.Cell = Cell.bInGrid ? Grid.Move(Item, Cell.Cell, Bounds) : Grid.Add(Item, Bounds);
			Cell.bInGrid = true;
		}
	});
}

UCropoutVillagerGridRemover::UCropoutVillagerGridRemover()
	: Query(*this)
{
	ObservedTypes.Add(FCropoutVillagerGridCellFragment::StaticStruct());
	ObservedOperations = EMassObservedOperationFlags::Remove;
	ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::AllNetModes);
	bRequiresGameThreadExecution = true;
}

void UCropoutVillagerGridRemover::ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager)
{
	Query.AddRequirement<FCropoutVillagerGridCellFragment>(EMassFragmentAccess::ReadWrite);
	Query.AddRequirement<FCropoutPathRequestFragment>(EMassFragmentAccess::ReadWrite);
	Query.AddSubsystemRequirement<UCropoutVillagerSubsystem>(EMassFragmentAccess::ReadWrite);
}

void UCropoutVillagerGridRemover::Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context)
{
	Query.ForEachEntityChunk(Context, [](FMassExecutionContext& ChunkContext)
	{
		// Null while the world goes away: the grid is gone with it.
		UCropoutVillagerSubsystem* Subsystem = ChunkContext.GetMutableSubsystem<UCropoutVillagerSubsystem>();
		const TArrayView<FCropoutVillagerGridCellFragment> Cells = ChunkContext.GetMutableFragmentView<FCropoutVillagerGridCellFragment>();
		const TArrayView<FCropoutPathRequestFragment> Requests = ChunkContext.GetMutableFragmentView<FCropoutPathRequestFragment>();
		for (FMassExecutionContext::FEntityIterator It = ChunkContext.CreateEntityIterator(); Subsystem && It; ++It)
		{
			Subsystem->ReleasePlace(ChunkContext.GetEntity(It), Requests[It]);
			if (Cells[It].bInGrid)
			{
				Subsystem->GetMutableGrid().Remove(FCropoutGridItem{ChunkContext.GetEntity(It)}, Cells[It].Cell);
				Cells[It].bInGrid = false;
			}
		}
	});
}

UCropoutVillagerAvatarSyncProcessor::UCropoutVillagerAvatarSyncProcessor()
	: AvatarQuery(*this)
{
	ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::AllNetModes);
	// After everything that writes the transform this frame: movement, rotation, height on the ground. Otherwise the avatars
	// would show the position of the last frame. Naming a processor works like naming a group.
	ExecutionOrder.ExecuteAfter.Add(UE::Mass::ProcessorGroupNames::Movement);
	ExecutionOrder.ExecuteAfter.Add(UMassNavigationSmoothHeightProcessor::StaticClass()->GetFName());
	ExecutionOrder.ExecuteAfter.Add(UMassSmoothOrientationProcessor::StaticClass()->GetFName());
	bRequiresGameThreadExecution = true; // moves actors
}

void UCropoutVillagerAvatarSyncProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager)
{
	// FMassActorFragment is the link from an entity to its actor. We do not change the link itself, but GetMutable() (a
	// non-const actor) needs write access. No villager tag is needed here: only villagers have FCropoutVillagerFragment.
	AvatarQuery.AddRequirement<FMassActorFragment>(EMassFragmentAccess::ReadWrite);
	AvatarQuery.AddRequirement<FTransformFragment>(EMassFragmentAccess::ReadOnly);
	AvatarQuery.AddRequirement<FMassVelocityFragment>(EMassFragmentAccess::ReadOnly);
	AvatarQuery.AddRequirement<FMassMoveTargetFragment>(EMassFragmentAccess::ReadOnly);
	AvatarQuery.AddRequirement<FCropoutVillagerFragment>(EMassFragmentAccess::ReadOnly);
	AvatarQuery.AddRequirement<FCropoutVillagerVisualFragment>(EMassFragmentAccess::ReadOnly);
	// Optional: without the animation trait avatars still move, they just do not animate.
	AvatarQuery.AddConstSharedRequirement<FCropoutInstancedLooks>(EMassFragmentPresence::Optional);
}

void UCropoutVillagerAvatarSyncProcessor::Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context)
{
	AvatarQuery.ForEachEntityChunk(Context, [](FMassExecutionContext& ChunkContext)
	{
		// One array per fragment. Index It is the same villager in all of them.
		const TArrayView<FMassActorFragment> Actors = ChunkContext.GetMutableFragmentView<FMassActorFragment>();
		const TConstArrayView<FTransformFragment> Transforms = ChunkContext.GetFragmentView<FTransformFragment>();
		const TConstArrayView<FMassVelocityFragment> Velocities = ChunkContext.GetFragmentView<FMassVelocityFragment>();
		const TConstArrayView<FMassMoveTargetFragment> MoveTargets = ChunkContext.GetFragmentView<FMassMoveTargetFragment>();
		const TConstArrayView<FCropoutVillagerFragment> Villagers = ChunkContext.GetFragmentView<FCropoutVillagerFragment>();
		const TConstArrayView<FCropoutVillagerVisualFragment> Visuals = ChunkContext.GetFragmentView<FCropoutVillagerVisualFragment>();
		const FCropoutInstancedLooks* Looks = ChunkContext.GetConstSharedFragmentPtr<FCropoutInstancedLooks>();

		for (FMassExecutionContext::FEntityIterator It = ChunkContext.CreateEntityIterator(); It; ++It)
		{
			// Null is normal: villagers far away have no avatar. Their simulation continues all the same.
			if (ACropoutVillagerAvatar* Avatar = Cast<ACropoutVillagerAvatar>(Actors[It].GetMutable()))
			{
				// Standing agents still get small steering corrections, which must not start the walk animation.
				const bool bMoving = MoveTargets[It].GetCurrentAction() == EMassMovementAction::Move;
				const float Speed = bMoving ? static_cast<float>(Velocities[It].Value.Size2D()) : 0.f;
				UAnimSequence* Clip = Looks
					? Looks->SelectClip(Looks->FindJob(Villagers[It].Job), Villagers[It], Visuals[It].Action, bMoving).Sequence.Get()
					: nullptr;
				Avatar->SyncFromEntity(ChunkContext.GetEntity(It), Transforms[It].GetTransform(), Speed, Villagers[It], Visuals[It], Clip);
			}
		}
	});
}
