#include "Mass/CropoutVillagerVisualization.h"
#include "Mass/CropoutMassTypes.h"
#include "Engine/World.h"
#include "Mass/CropoutVillagerSubsystem.h"
#include "Mass/EntityFragments.h"
#include "MassCommonTypes.h"
#include "MassExecutionContext.h"
#include "MassRepresentationFragments.h"

UCropoutVillagerLODCollectorProcessor::UCropoutVillagerLODCollectorProcessor()
{
	bAutoRegisterWithProcessingPhases = true;
}

void UCropoutVillagerLODCollectorProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager)
{
	Super::ConfigureQueries(EntityManager);

	// After Super, which sets the queries up. The engine uses four of them to look at distant entities less often; each one
	// has to be limited to villagers.
	EntityQuery_VisibleRangeAndOnLOD.AddTagRequirement<FCropoutVillagerTag>(EMassFragmentPresence::All);
	EntityQuery_VisibleRangeOnly.AddTagRequirement<FCropoutVillagerTag>(EMassFragmentPresence::All);
	EntityQuery_OnLODOnly.AddTagRequirement<FCropoutVillagerTag>(EMassFragmentPresence::All);
	EntityQuery_NotVisibleRangeAndOffLOD.AddTagRequirement<FCropoutVillagerTag>(EMassFragmentPresence::All);
}

UCropoutVillagerVisualizationLODProcessor::UCropoutVillagerVisualizationLODProcessor()
	: CursorQuery(*this)
{
	bRequiresGameThreadExecution = true; // asks the villager subsystem for the cursor
	bAutoRegisterWithProcessingPhases = true;
	ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::Client | EProcessorExecutionFlags::Standalone);
	// Nothing to display on a dedicated server, so it does not run there.
	ExecutionOrder.ExecuteInGroup = UE::Mass::ProcessorGroupNames::LOD;
	ExecutionOrder.ExecuteAfter.Add(UE::Mass::ProcessorGroupNames::LODCollector);
}

void UCropoutVillagerVisualizationLODProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager)
{
	Super::ConfigureQueries(EntityManager);

	CloseEntityQuery.AddTagRequirement<FCropoutVillagerTag>(EMassFragmentPresence::All);
	CloseEntityAdjustDistanceQuery.AddTagRequirement<FCropoutVillagerTag>(EMassFragmentPresence::All);
	FarEntityQuery.AddTagRequirement<FCropoutVillagerTag>(EMassFragmentPresence::All);
	DebugEntityQuery.AddTagRequirement<FCropoutVillagerTag>(EMassFragmentPresence::All);
	// The settings of a visualization trait live in a shared fragment that carries a filter tag too. This processor only
	// prepares the LOD calculation for shared fragments with the SAME tag. So this has to equal LOD Params > Filter Tag of
	// the trait in DA_VillagerEntityConfig. If they differ, every villager stays at LOD Off and is invisible.
	FilterTag = FCropoutVillagerTag::StaticStruct();

	CursorQuery.AddRequirement<FTransformFragment>(EMassFragmentAccess::ReadOnly);
	CursorQuery.AddRequirement<FMassRepresentationLODFragment>(EMassFragmentAccess::ReadWrite);
	CursorQuery.AddConstSharedRequirement<FCropoutVillagerParameters>();
	CursorQuery.AddTagRequirement<FCropoutVillagerTag>(EMassFragmentPresence::All);
}

void UCropoutVillagerVisualizationLODProcessor::Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context)
{
	Super::Execute(EntityManager, Context);

	const UCropoutVillagerSubsystem* Subsystem = UWorld::GetSubsystem<UCropoutVillagerSubsystem>(EntityManager.GetWorld());
	if (!Subsystem || !Subsystem->GetCursorLocation().IsSet())
	{
		return;
	}
	const FVector Cursor = Subsystem->GetCursorLocation().GetValue();
	const FMassEntityHandle Selected = Subsystem->GetSelectedVillager();
	CursorQuery.ForEachEntityChunk(Context, [&Cursor, Selected](FMassExecutionContext& ChunkContext)
	{
		const float RadiusSquared = FMath::Square(ChunkContext.GetConstSharedFragment<FCropoutVillagerParameters>().InteractionRadius);
		const TConstArrayView<FTransformFragment> Transforms = ChunkContext.GetFragmentView<FTransformFragment>();
		const TArrayView<FMassRepresentationLODFragment> LODs = ChunkContext.GetMutableFragmentView<FMassRepresentationLODFragment>();
		for (FMassExecutionContext::FEntityIterator It = ChunkContext.CreateEntityIterator(); It; ++It)
		{
			// Off stays off: such a villager is too far away to be seen at all.
			const bool bNearCursor = LODs[It].LOD < EMassLOD::Off
				&& FVector::DistSquared2D(Transforms[It].GetTransform().GetLocation(), Cursor) < RadiusSquared;
			if (bNearCursor || ChunkContext.GetEntity(It) == Selected)
			{
				LODs[It].LOD = EMassLOD::High;
				LODs[It].LODSignificance = static_cast<float>(EMassLOD::High);
			}
		}
	});
}

UCropoutVillagerVisualizationProcessor::UCropoutVillagerVisualizationProcessor()
{
	bAutoRegisterWithProcessingPhases = true;
	ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::Client | EProcessorExecutionFlags::Standalone);
	ExecutionOrder.ExecuteAfter.Add(UE::Mass::ProcessorGroupNames::LOD);
	bRequiresGameThreadExecution = true; // spawns actors
}

void UCropoutVillagerVisualizationProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager)
{
	Super::ConfigureQueries(EntityManager);
	EntityQuery.AddTagRequirement<FCropoutVillagerTag>(EMassFragmentPresence::All);
}
