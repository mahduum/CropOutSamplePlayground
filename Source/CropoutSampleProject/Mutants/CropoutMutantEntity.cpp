#include "Mutants/CropoutMutantEntity.h"
#include "Engine/World.h"
#include "Mass/CropoutMassTypes.h"
#include "Mass/EntityFragments.h"
#include "MassCommonTypes.h"
#include "MassEntityTemplateRegistry.h"
#include "MassEntityUtils.h"
#include "MassExecutionContext.h"
#include "MassNavigationFragments.h"
#include "MassSignalSubsystem.h"
#include "MassStateTreeTypes.h"
#include "Mutants/CropoutMutantSubsystem.h"

void UCropoutMutantTrait::BuildTemplate(FMassEntityTemplateBuildContext& BuildContext, const UWorld& World) const
{
	FMassEntityManager& EntityManager = UE::Mass::Utils::GetEntityManagerChecked(World);
	BuildContext.AddTag<FCropoutMutantTag>();
	BuildContext.AddFragment<FTransformFragment>();
	BuildContext.AddFragment<FCropoutMutantFragment>();
	BuildContext.AddFragment<FCropoutMutantPathFragment>();
	BuildContext.AddConstSharedFragment(EntityManager.GetOrCreateConstSharedFragment(Parameters));
}

UCropoutMutantMoveProcessor::UCropoutMutantMoveProcessor()
	: MutantQuery(*this)
{
	ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::Standalone | EProcessorExecutionFlags::Server);
	ExecutionOrder.ExecuteInGroup = UE::Mass::ProcessorGroupNames::Movement;
	bRequiresGameThreadExecution = true; // a handful of entities: not worth a task
}

void UCropoutMutantMoveProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager)
{
	MutantQuery.AddRequirement<FTransformFragment>(EMassFragmentAccess::ReadWrite);
	MutantQuery.AddRequirement<FCropoutMutantPathFragment>(EMassFragmentAccess::ReadWrite);
	MutantQuery.AddConstSharedRequirement<FCropoutMutantParameters>();
	MutantQuery.AddTagRequirement<FCropoutMutantTag>(EMassFragmentPresence::All);
	MutantQuery.AddSubsystemRequirement<UMassSignalSubsystem>(EMassFragmentAccess::ReadWrite);
}

void UCropoutMutantMoveProcessor::Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context)
{
	MutantQuery.ForEachEntityChunk(Context, [](FMassExecutionContext& ChunkContext)
	{
		UMassSignalSubsystem& Signals = ChunkContext.GetMutableSubsystemChecked<UMassSignalSubsystem>();
		const float DeltaTime = ChunkContext.GetDeltaTimeSeconds();
		const FCropoutMutantParameters& Parameters = ChunkContext.GetConstSharedFragment<FCropoutMutantParameters>();
		const TArrayView<FTransformFragment> Transforms = ChunkContext.GetMutableFragmentView<FTransformFragment>();
		const TArrayView<FCropoutMutantPathFragment> Paths = ChunkContext.GetMutableFragmentView<FCropoutMutantPathFragment>();
		for (FMassExecutionContext::FEntityIterator It = ChunkContext.CreateEntityIterator(); It; ++It)
		{
			FCropoutMutantPathFragment& Path = Paths[It];
			if (Path.IsDone())
			{
				continue;
			}
			if (Path.Delay > 0.f)
			{
				Path.Delay -= DeltaTime;
				continue;
			}
			const FVector Before = Path.Location;
			double Left = Path.Speed * DeltaTime;
			while (!Path.IsDone() && Left > 0.0)
			{
				const FVector ToNext = Path.Points[Path.Next] - Path.Location;
				const double Distance = ToNext.Size();
				if (Distance > Left)
				{
					Path.Location += ToNext * (Left / Distance);
					break;
				}
				Path.Location = Path.Points[Path.Next];
				Left -= Distance;
				++Path.Next;
			}
			if (Path.IsDone())
			{
				Signals.SignalEntityDeferred(ChunkContext, UE::Mass::Signals::NewStateTreeTaskRequired, ChunkContext.GetEntity(It));
			}

			FTransform& Transform = Transforms[It].GetMutableTransform();
			const FVector Direction = (Path.Location - Before).GetSafeNormal2D();
			if (!Direction.IsZero())
			{
				Transform.SetRotation(FMath::RInterpConstantTo(Transform.Rotator(), Direction.Rotation(), DeltaTime, Parameters.TurnSpeed).Quaternion());
			}
			// Sideways as fast as half a step forwards.
			Path.CurrentLane = FMath::FInterpConstantTo(Path.CurrentLane, Path.Lane, DeltaTime, Path.Speed * 0.5f);
			Transform.SetLocation(Path.Location + Transform.GetRotation().GetRightVector() * Path.CurrentLane);
		}
	});
}

UCropoutFootstepProcessor::UCropoutFootstepProcessor()
	: VillagerQuery(*this)
{
	ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::Standalone | EProcessorExecutionFlags::Server);
	ExecutionOrder.ExecuteAfter.Add(UE::Mass::ProcessorGroupNames::Movement);
	bRequiresGameThreadExecution = true; // reports to the mutant subsystem
}

void UCropoutFootstepProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager)
{
	VillagerQuery.AddRequirement<FTransformFragment>(EMassFragmentAccess::ReadOnly);
	VillagerQuery.AddRequirement<FMassMoveTargetFragment>(EMassFragmentAccess::ReadOnly);
	VillagerQuery.AddTagRequirement<FCropoutVillagerTag>(EMassFragmentPresence::All);
}

void UCropoutFootstepProcessor::Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context)
{
	UCropoutMutantSubsystem* Mutants = UWorld::GetSubsystem<UCropoutMutantSubsystem>(EntityManager.GetWorld());
	if (!Mutants || !Mutants->WantsFootsteps())
	{
		return;
	}
	struct FPlace
	{
		FVector Sum = FVector::ZeroVector;
		int32 Count = 0;
	};
	TMap<FIntPoint, FPlace> Places;
	const FCropoutHearingSettings& Settings = Mutants->GetHearingSettings();
	const double Size = FMath::Max(Settings.GroupArea, 1.f);
	VillagerQuery.ForEachEntityChunk(Context, [&Places, Size](FMassExecutionContext& ChunkContext)
	{
		const TConstArrayView<FTransformFragment> Transforms = ChunkContext.GetFragmentView<FTransformFragment>();
		const TConstArrayView<FMassMoveTargetFragment> MoveTargets = ChunkContext.GetFragmentView<FMassMoveTargetFragment>();
		for (FMassExecutionContext::FEntityIterator It = ChunkContext.CreateEntityIterator(); It; ++It)
		{
			if (MoveTargets[It].GetCurrentAction() == EMassMovementAction::Move)
			{
				const FVector Location = Transforms[It].GetTransform().GetLocation();
				FPlace& Place = Places.FindOrAdd(FIntPoint(FMath::FloorToInt32(Location.X / Size), FMath::FloorToInt32(Location.Y / Size)));
				Place.Sum += Location;
				++Place.Count;
			}
		}
	});
	for (const TPair<FIntPoint, FPlace>& Place : Places)
	{
		if (Place.Value.Count >= Settings.GroupSize)
		{
			Mutants->ReportGroup(Place.Value.Sum / Place.Value.Count);
		}
	}
	Mutants->NoteFootstepsDone();
}
