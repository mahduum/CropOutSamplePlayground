#include "Segments/CropoutSegmentVillagers.h"
#include "Engine/World.h"
#include "Mass/EntityFragments.h"
#include "MassCommonTypes.h"
#include "MassExecutionContext.h"
#include "MassMovementFragments.h"
#include "MassNavigationFragments.h"
#include "MassSignalSubsystem.h"
#include "MassStateTreeDependency.h"
#include "MassStateTreeExecutionContext.h"
#include "Mutants/CropoutMutantSubsystem.h"
#include "Segments/CropoutSegmentActor.h"
#include "Segments/CropoutSegmentData.h"
#include "StateTreeLinker.h"

using namespace CropoutSegments;

UCropoutBelowGroundMoveProcessor::UCropoutBelowGroundMoveProcessor()
	: VillagerQuery(*this)
{
	ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::AllNetModes);
	// Before the group Movement: there the engine puts everyone without steering on its move target, which is written here.
	ExecutionOrder.ExecuteAfter.Add(UE::Mass::ProcessorGroupNames::Tasks);
	ExecutionOrder.ExecuteBefore.Add(UE::Mass::ProcessorGroupNames::Movement);
	bRequiresGameThreadExecution = true; // few entities: not worth a task
}

void UCropoutBelowGroundMoveProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager)
{
	VillagerQuery.AddRequirement<FTransformFragment>(EMassFragmentAccess::ReadWrite);
	VillagerQuery.AddRequirement<FMassMoveTargetFragment>(EMassFragmentAccess::ReadWrite);
	VillagerQuery.AddRequirement<FMassVelocityFragment>(EMassFragmentAccess::ReadWrite);
	VillagerQuery.AddRequirement<FCropoutBelowGroundFragment>(EMassFragmentAccess::ReadWrite);
	VillagerQuery.AddTagRequirement<FCropoutBelowGroundTag>(EMassFragmentPresence::All);
	VillagerQuery.AddSubsystemRequirement<UMassSignalSubsystem>(EMassFragmentAccess::ReadWrite);
}

namespace
{
	/** The ladder a villager is on or comes to next. */
	struct FNextLadder
	{
		FIntPoint Shaft;
		double ToLadder = 0.0;
		double Along = 0.0;
		bool bDown = false;
		bool bOnIt = false;
	};

	TOptional<FNextLadder> FindNextLadder(const FCropoutBelowGroundFragment& Below, const FVector& Location)
	{
		// The ladder, the step onto it, the cell it is in, and two cells before: they join the queue one behind the other.
		constexpr int32 PointsAhead = 6;
		// From one ladder to the next: back from the wall, and to it again. This makes Along the same for all floors.
		constexpr double PerFloor = FloorHeight + 2.0 * (ClimbDistance + BesideOpening);
		FVector Before = Location;
		double Way = 0.0;
		for (int32 Index = Below.Next; Index < FMath::Min(Below.Next + PointsAhead, Below.Points.Num()); ++Index)
		{
			const FVector& Point = Below.Points[Index].Location;
			const FVector Step = Point - Before;
			Way += Step.Size();
			if (FMath::Abs(Step.Z) > Step.Size2D())
			{
				const FIntVector Place = GetPlace(Before, GroundFloor);
				FNextLadder Ladder;
				Ladder.Shaft = FIntPoint(Place.X, Place.Y);
				Ladder.bDown = Step.Z < 0.0;
				Ladder.bOnIt = Index == Below.Next;
				Ladder.ToLadder = FVector::Dist2D(Location, Before);
				Ladder.Along = FMath::RoundToDouble(Point.Z / FloorHeight) * (Ladder.bDown ? -PerFloor : PerFloor) - Way;
				return Ladder;
			}
			Before = Point;
		}
		return {};
	}
}

void UCropoutBelowGroundMoveProcessor::UpdateShaftQueues(FMassExecutionContext& Context)
{
	TMap<FMassEntityHandle, TPair<FIntPoint, FClimber>> Now;
	VillagerQuery.ForEachEntityChunk(Context, [&Now](FMassExecutionContext& ChunkContext)
	{
		const TConstArrayView<FTransformFragment> Transforms = ChunkContext.GetFragmentView<FTransformFragment>();
		const TConstArrayView<FCropoutBelowGroundFragment> Belows = ChunkContext.GetFragmentView<FCropoutBelowGroundFragment>();
		for (FMassExecutionContext::FEntityIterator It = ChunkContext.CreateEntityIterator(); It; ++It)
		{
			const FVector Location = Transforms[It].GetTransform().GetLocation();
			if (const TOptional<FNextLadder> Ladder = FindNextLadder(Belows[It], Location))
			{
				const FMassEntityHandle Entity = ChunkContext.GetEntity(It);
				Now.Add(Entity, TPair<FIntPoint, FClimber>(Ladder->Shaft, FClimber{Entity, Location, Ladder->ToLadder, Ladder->Along, Ladder->bDown, Ladder->bOnIt}));
			}
		}
	});

	for (auto Queue = ShaftQueues.CreateIterator(); Queue; ++Queue)
	{
		for (int32 Index = 0; Index < Queue->Value.Num();)
		{
			FClimber& Climber = Queue->Value[Index];
			const TPair<FIntPoint, FClimber>* Found = Now.Find(Climber.Entity);
			if (Found && Found->Key == Queue->Key && Found->Value.bDown == Climber.bDown)
			{
				const bool bInside = Climber.bInside || Found->Value.bInside;
				Climber = Found->Value;
				Climber.bInside = bInside;
				Now.Remove(Climber.Entity);
				++Index;
			}
			else
			{
				Queue->Value.RemoveAt(Index);
			}
		}
		if (Queue->Value.IsEmpty())
		{
			Queue.RemoveCurrent();
		}
	}
	for (const TPair<FMassEntityHandle, TPair<FIntPoint, FClimber>>& New : Now)
	{
		ShaftQueues.FindOrAdd(New.Value.Key).Add(New.Value.Value);
	}
}

void UCropoutBelowGroundMoveProcessor::UpdateWaiting()
{
	// From feet to feet: a villager with its hat, and its shoulders.
	constexpr double Above = 190.0;
	constexpr double Beside = 90.0;
	// Those who wait for others to come out leave them room to pass: a little more than a cell.
	constexpr double Room = 250.0;
	Waiting.Reset();
	for (TPair<FIntPoint, TArray<FClimber>>& Shaft : ShaftQueues)
	{
		TArray<FClimber>& Queue = Shaft.Value;
		const bool bDown = Queue[0].bDown;
		const bool bAgainstIt = Queue.ContainsByPredicate([bDown](const FClimber& Climber) { return Climber.bInside && Climber.bDown != bDown; });
		for (FClimber& Climber : Queue)
		{
			const bool bLetIn = Climber.bDown == bDown && !bAgainstIt;
			Climber.bInside |= bLetIn && Climber.ToLadder < Beside;
			if (!Climber.bInside && !bLetIn && Climber.ToLadder < Room)
			{
				Waiting.Add(Climber.Entity);
			}
		}
		for (int32 Index = 0; Index < Queue.Num(); ++Index)
		{
			const FClimber& Self = Queue[Index];
			for (int32 OtherIndex = 0; OtherIndex < Queue.Num(); ++OtherIndex)
			{
				const FClimber& Other = Queue[OtherIndex];
				if (OtherIndex == Index || Other.bDown != Self.bDown || FVector::Dist2D(Self.Location, Other.Location) > Beside
					|| FMath::Abs(Self.Location.Z - Other.Location.Z) > Above)
				{
					continue;
				}
				// Those inside first, then by the way they have made, then by the order in which they came.
				const bool bInFront = Other.bInside != Self.bInside ? Other.bInside : Other.Along != Self.Along ? Other.Along > Self.Along : OtherIndex < Index;
				if (bInFront)
				{
					Waiting.Add(Self.Entity);
					break;
				}
			}
		}
	}
}

void UCropoutBelowGroundMoveProcessor::Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context)
{
	UpdateShaftQueues(Context);
	UpdateWaiting();
	VillagerQuery.ForEachEntityChunk(Context, [this](FMassExecutionContext& ChunkContext)
	{
		UMassSignalSubsystem& Signals = ChunkContext.GetMutableSubsystemChecked<UMassSignalSubsystem>();
		const float DeltaTime = ChunkContext.GetDeltaTimeSeconds();
		const TArrayView<FTransformFragment> Transforms = ChunkContext.GetMutableFragmentView<FTransformFragment>();
		const TArrayView<FMassMoveTargetFragment> MoveTargets = ChunkContext.GetMutableFragmentView<FMassMoveTargetFragment>();
		const TArrayView<FMassVelocityFragment> Velocities = ChunkContext.GetMutableFragmentView<FMassVelocityFragment>();
		const TArrayView<FCropoutBelowGroundFragment> Belows = ChunkContext.GetMutableFragmentView<FCropoutBelowGroundFragment>();
		for (FMassExecutionContext::FEntityIterator It = ChunkContext.CreateEntityIterator(); It; ++It)
		{
			FCropoutBelowGroundFragment& Below = Belows[It];
			FTransform& Transform = Transforms[It].GetMutableTransform();
			const FVector Before = Transform.GetLocation();
			FVector Location = Before;
			const bool bWalking = Below.IsWalking() && !Waiting.Contains(ChunkContext.GetEntity(It));
			float TimeLeft = DeltaTime;
			while (bWalking && Below.IsWalking() && TimeLeft > 0.f)
			{
				const FCropoutSegmentPoint& Point = Below.Points[Below.Next];
				const FVector ToNext = Point.Location - Location;
				const double Distance = ToNext.Size();
				const bool bClimbing = FMath::Abs(ToNext.Z) > ToNext.Size2D();
				const double Step = FMath::Max(bClimbing ? Below.ClimbSpeed : Below.WalkSpeed, 1.f) * TimeLeft;
				if (Distance > Step)
				{
					Location += ToNext * (Step / Distance);
					break;
				}
				TimeLeft -= static_cast<float>(TimeLeft * Distance / Step);
				Location = Point.Location;
				Below.Last = Point;
				++Below.Next;
			}
			if (bWalking && !Below.IsWalking())
			{
				Signals.SignalEntityDeferred(ChunkContext, UE::Mass::Signals::NewStateTreeTaskRequired, ChunkContext.GetEntity(It));
			}

			const FVector Direction = bWalking ? (Location - Before).GetSafeNormal2D() : Below.Facing.GetSafeNormal2D();
			FMassMoveTargetFragment& MoveTarget = MoveTargets[It];
			const EMassMovementAction Action = bWalking ? EMassMovementAction::Move : EMassMovementAction::Stand;
			if (MoveTarget.GetCurrentAction() != Action)
			{
				MoveTarget.CreateNewAction(Action, *ChunkContext.GetWorld());
			}
			MoveTarget.Center = Location;
			if (!Direction.IsZero())
			{
				constexpr float TurnSpeed = 540.f;
				MoveTarget.Forward = FMath::RInterpConstantTo(Transform.Rotator(), Direction.Rotation(), DeltaTime, TurnSpeed).Vector().GetSafeNormal2D();
			}
			Transform.SetLocation(Location);
			Velocities[It].Value = DeltaTime > UE_SMALL_NUMBER ? (Location - Before) / DeltaTime : FVector::ZeroVector;
		}
	});
}

bool FCropoutBelowGroundCondition::Link(FStateTreeLinker& Linker)
{
	Linker.LinkExternalData(BelowHandle);
	return true;
}

void FCropoutBelowGroundCondition::GetDependencies(UE::MassBehavior::FStateTreeDependencyBuilder& Builder) const
{
	Builder.AddReadOnly(BelowHandle);
}

bool FCropoutBelowGroundCondition::TestCondition(FStateTreeExecutionContext& Context) const
{
	return Context.GetExternalData(BelowHandle).bBelow;
}

namespace
{
	FMassEntityHandle GetEntity(const FStateTreeExecutionContext& Context)
	{
		return static_cast<const FMassStateTreeExecutionContext&>(Context).GetEntity();
	}

	UCropoutSegmentSubsystem* GetSegments(const FStateTreeExecutionContext& Context)
	{
		UCropoutSegmentSubsystem* Segments = UWorld::GetSubsystem<UCropoutSegmentSubsystem>(Context.GetWorld());
		return Segments && Segments->IsStarted() ? Segments : nullptr;
	}

	/** While others dig everything there is. */
	constexpr float WaitTime = 1.f;
}

bool FCropoutDigTask::Link(FStateTreeLinker& Linker)
{
	Linker.LinkExternalData(BelowHandle);
	return Super::Link(Linker);
}

void FCropoutDigTask::GetDependencies(UE::MassBehavior::FStateTreeDependencyBuilder& Builder) const
{
	Super::GetDependencies(Builder);
	Builder.AddReadWrite(BelowHandle);
}

void FCropoutDigTask::StartStep(FStateTreeExecutionContext& Context) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	Data.Step = ECropoutDigStep::Digging;
	Data.Remaining = Data.StepInterval;
	Context.GetExternalData(VisualHandle).SetAction(ECropoutVillagerAction::Work, Data.StepInterval);
	WakeAfter(Context, Data.StepInterval);
}

EStateTreeRunStatus FCropoutDigTask::Decide(FStateTreeExecutionContext& Context) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	FCropoutBelowGroundFragment& Below = Context.GetExternalData(BelowHandle);
	const FCropoutVillagerFragment& Villager = Context.GetExternalData(VillagerHandle);
	UCropoutSegmentSubsystem* Segments = GetSegments(Context);
	const FMassEntityHandle Entity = GetEntity(Context);
	const FVector Location = Context.GetExternalData(TransformHandle).GetTransform().GetLocation();
	Context.GetExternalData(VisualHandle).SetAction(ECropoutVillagerAction::None);
	Data.Piece = INDEX_NONE;
	if (!Segments)
	{
		return Finish(Context, EStateTreeRunStatus::Failed);
	}

	const bool bDigs = Villager.Job == Data.Job;
	if (!Below.bBelow)
	{
		const ACropoutTunnelEntrance* Target = Cast<ACropoutTunnelEntrance>(Villager.GetTarget(ECropoutVillagerTarget::Work).GetActor());
		if (!bDigs || !Target || !Segments->HasWork(Target->Cell))
		{
			return Finish(Context, EStateTreeRunStatus::Succeeded);
		}
		Below.Entrance = Target->Cell;
		// It stands outside, where its work slot is.
		Below.Last = {Location, INDEX_NONE};
	}
	if (bDigs)
	{
		const bool bOnSurface = Below.Last.Cell == INDEX_NONE;
		Data.Piece = Segments->Claim(Entity, bOnSurface ? Below.Entrance : Below.Last.Cell, bOnSurface);
	}

	const UCropoutSegmentData& Settings = *Segments->GetData();
	Below.WalkSpeed = Settings.WalkSpeed;
	Below.ClimbSpeed = Settings.ClimbSpeed;
	TArray<FCropoutSegmentPoint> Points;
	if (Data.Piece != INDEX_NONE)
	{
		const FCropoutSegmentCell& Cell = Segments->GetNetwork().GetCell(Data.Piece);
		if (Cell.From.Z == CropoutSegments::GroundFloor)
		{
			StandAtWork(Context, FVector(CropoutSegments::GetLocation(Cell.From)));
			StartStep(Context);
			return EStateTreeRunStatus::Running;
		}
		FCropoutSegmentPoint Place;
		Segments->GetDigPlace(Entity, Data.Piece, Place, Below.Facing);
		if (Segments->FindWay(Below.Last, Below.Entrance, Place.Cell, Points))
		{
			if (!Below.bBelow)
			{
				Below.bBelow = true;
				Below.Surface = Location;
				Segments->SetBelowGround(Entity, true);
				LeaveWork(Context); // the next one may come to the entrance
			}
			Points.Add(Place);
			Below.Follow(MoveTemp(Points));
			Data.Step = ECropoutDigStep::Walking;
			return EStateTreeRunStatus::Running; // woken at the end of the way
		}
		Segments->Release(Entity);
		Data.Piece = INDEX_NONE;
	}
	else if (bDigs && Segments->HasWork(Below.Entrance))
	{
		Data.Step = ECropoutDigStep::Waiting;
		WakeAfter(Context, WaitTime);
		return EStateTreeRunStatus::Running;
	}

	if (!Below.bBelow)
	{
		return Finish(Context, EStateTreeRunStatus::Succeeded);
	}
	Data.Step = ECropoutDigStep::Leaving;
	if (!Segments->FindWay(Below.Last, Below.Entrance, INDEX_NONE, Points))
	{
		// Not possible: nothing that was dug is ever closed again. Better a jump than a villager that is lost.
		Points = {{Segments->GetExit(Below.Entrance), INDEX_NONE}};
	}
	Below.Surface = Points.Last().Location;
	Below.Facing = FVector::ZeroVector;
	Below.Follow(MoveTemp(Points));
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FCropoutDigTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	return Decide(Context);
}

EStateTreeRunStatus FCropoutDigTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	FCropoutBelowGroundFragment& Below = Context.GetExternalData(BelowHandle);
	UCropoutSegmentSubsystem* Segments = GetSegments(Context);
	if (!Segments)
	{
		return Finish(Context, EStateTreeRunStatus::Failed);
	}
	switch (Data.Step)
	{
	case ECropoutDigStep::Waiting:
		return Decide(Context);

	case ECropoutDigStep::Walking:
		if (!Below.IsWalking())
		{
			StartStep(Context);
		}
		return EStateTreeRunStatus::Running;

	case ECropoutDigStep::Leaving:
		if (Below.IsWalking())
		{
			return EStateTreeRunStatus::Running;
		}
		Below.bBelow = false;
		Segments->SetBelowGround(GetEntity(Context), false);
		Stand(Context);
		return Finish(Context, EStateTreeRunStatus::Succeeded);

	case ECropoutDigStep::Digging:
		break;
	}

	Data.Remaining -= DeltaTime;
	if (Data.Remaining > UE_KINDA_SMALL_NUMBER)
	{
		WakeAfter(Context, Data.Remaining);
		return EStateTreeRunStatus::Running;
	}
	Segments->Work(Data.Piece, Data.StepInterval);
	if (UCropoutMutantSubsystem* Mutants = UWorld::GetSubsystem<UCropoutMutantSubsystem>(Context.GetWorld()))
	{
		Mutants->ReportWork(Context.GetExternalData(TransformHandle).GetTransform().GetLocation(), Data.NoiseLabel);
	}
	if (Segments->GetNetwork().GetCell(Data.Piece).IsDug())
	{
		return Decide(Context);
	}
	StartStep(Context);
	return EStateTreeRunStatus::Running;
}

void FCropoutDigTask::ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	Context.GetExternalData(VisualHandle).SetAction(ECropoutVillagerAction::None);
	FCropoutBelowGroundFragment& Below = Context.GetExternalData(BelowHandle);
	if (Below.bBelow)
	{
		// Interrupted by an order. The next way begins at the last point it has passed.
		Below.Points.Reset();
		Below.Next = 0;
	}
	if (UCropoutSegmentSubsystem* Segments = GetSegments(Context))
	{
		Segments->Release(GetEntity(Context));
	}
	LeaveWork(Context);
}
