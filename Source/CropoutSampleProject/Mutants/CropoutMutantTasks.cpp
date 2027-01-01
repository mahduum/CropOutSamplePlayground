#include "Mutants/CropoutMutantTasks.h"
#include "Mass/EntityFragments.h"
#include "MassSignalSubsystem.h"
#include "MassStateTreeDependency.h"
#include "MassStateTreeExecutionContext.h"
#include "Mutants/CropoutMutantSubsystem.h"
#include "StateTreeLinker.h"

namespace
{
	/** Delay before a tree is woken after a state has finished at once. */
	constexpr float FinishWakeDelay = 0.1f;

	const FMassStateTreeExecutionContext& ToMass(const FStateTreeExecutionContext& Context)
	{
		return static_cast<const FMassStateTreeExecutionContext&>(Context);
	}
}

bool FCropoutMutantTaskBase::Link(FStateTreeLinker& Linker)
{
	Linker.LinkExternalData(MutantHandle);
	Linker.LinkExternalData(PathHandle);
	Linker.LinkExternalData(TransformHandle);
	Linker.LinkExternalData(ParametersHandle);
	Linker.LinkExternalData(SignalSubsystemHandle);
	Linker.LinkExternalData(MutantSubsystemHandle);
	return true;
}

void FCropoutMutantTaskBase::GetDependencies(UE::MassBehavior::FStateTreeDependencyBuilder& Builder) const
{
	Builder.AddReadWrite(MutantHandle);
	Builder.AddReadWrite(PathHandle);
	Builder.AddReadWrite(TransformHandle);
	Builder.AddReadOnly(ParametersHandle);
	Builder.AddReadWrite(SignalSubsystemHandle);
	Builder.AddReadWrite(MutantSubsystemHandle);
}

void FCropoutMutantTaskBase::WakeAfter(FStateTreeExecutionContext& Context, const float Delay) const
{
	const FMassStateTreeExecutionContext& MassContext = ToMass(Context);
	Context.GetExternalData(SignalSubsystemHandle).DelaySignalEntityDeferred(MassContext.GetMassEntityExecutionContext(),
		UE::Mass::Signals::NewStateTreeTaskRequired, MassContext.GetEntity(), FMath::Max(Delay, UE_KINDA_SMALL_NUMBER));
}

EStateTreeRunStatus FCropoutMutantTaskBase::Finish(FStateTreeExecutionContext& Context, const EStateTreeRunStatus Status) const
{
	WakeAfter(Context, FinishWakeDelay);
	return Status;
}

float FCropoutMutantTaskBase::GetLane(FStateTreeExecutionContext& Context) const
{
	return Context.GetExternalData(ParametersHandle).Radius;
}

// ---------------------------------------------------------------------------------------------------------------------
// Rest
// ---------------------------------------------------------------------------------------------------------------------

EStateTreeRunStatus FCropoutMutantRestTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FCropoutMutantFragment& Mutant = Context.GetExternalData(MutantHandle);
	Mutant.Place = ECropoutMutantPlace::Nest;
	Context.GetExternalData(PathHandle).Follow({}, 0.f, 0.f);
	// Hands over the captive, and ends the attack when it is the last one.
	Context.GetExternalData(MutantSubsystemHandle).NoteHome(Mutant);
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FCropoutMutantRestTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	// No wake-up of its own: the subsystem signals who is called.
	return Context.GetExternalData(MutantHandle).bRaiding ? Finish(Context, EStateTreeRunStatus::Succeeded) : EStateTreeRunStatus::Running;
}

// ---------------------------------------------------------------------------------------------------------------------
// Go to hole
// ---------------------------------------------------------------------------------------------------------------------

EStateTreeRunStatus FCropoutMutantGoToHoleTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	const FInstanceDataType& Data = Context.GetInstanceData(*this);
	const UCropoutMutantSubsystem& Mutants = Context.GetExternalData(MutantSubsystemHandle);
	TArray<FVector> Route = Mutants.GetRouteOut();
	if (Route.IsEmpty())
	{
		return Finish(Context, EStateTreeRunStatus::Failed);
	}
	FCropoutMutantFragment& Mutant = Context.GetExternalData(MutantHandle);
	Mutant.Place = ECropoutMutantPlace::Tunnel;
	FCropoutMutantPathFragment& Path = Context.GetExternalData(PathHandle);
	Path.Location = Route[0];
	Context.GetExternalData(TransformHandle).GetMutableTransform().SetLocation(Route[0]);
	Path.Follow(MoveTemp(Route), Data.Speed, GetLane(Context), Mutant.RaidIndex * Data.Spacing);
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FCropoutMutantGoToHoleTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	return Context.GetExternalData(PathHandle).IsDone() ? Finish(Context, EStateTreeRunStatus::Succeeded) : EStateTreeRunStatus::Running;
}

// ---------------------------------------------------------------------------------------------------------------------
// Hunt
// ---------------------------------------------------------------------------------------------------------------------

EStateTreeRunStatus FCropoutMutantHuntTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	Data.TimeLeft = Context.GetExternalData(MutantSubsystemHandle).GetMaxHuntTime();
	Context.GetExternalData(MutantHandle).Place = ECropoutMutantPlace::Surface;
	WakeAfter(Context, UE_KINDA_SMALL_NUMBER);
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FCropoutMutantHuntTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	FCropoutMutantFragment& Mutant = Context.GetExternalData(MutantHandle);
	FCropoutMutantPathFragment& Path = Context.GetExternalData(PathHandle);
	UCropoutMutantSubsystem& Mutants = Context.GetExternalData(MutantSubsystemHandle);
	if (Mutant.bCarrying)
	{
		return Finish(Context, EStateTreeRunStatus::Succeeded);
	}
	Data.TimeLeft -= DeltaTime;
	if (Data.TimeLeft <= 0.f || Mutants.MustRetreat())
	{
		return Finish(Context, EStateTreeRunStatus::Failed);
	}

	// Ask again every time: the villager can be gone, or out of reach.
	const FMassEntityHandle Entity = ToMass(Context).GetEntity();
	FVector Victim;
	if (!Mutants.GetVictimLocation(Mutant.Target, Victim))
	{
		Mutant.Target = Mutants.ChooseVictim(Entity, Path.Location);
		if (!Mutants.GetVictimLocation(Mutant.Target, Victim))
		{
			return Finish(Context, EStateTreeRunStatus::Failed); // nobody is left
		}
		Data.PathEnd = FVector(UE_BIG_NUMBER);
	}
	if (FVector::Dist2D(Path.Location, Victim) <= Data.GrabDistance)
	{
		// Entities must not be removed while Mass runs: the subsystem does it with its next tick and signals this tree.
		Path.Follow({}, 0.f, 0.f);
		Mutants.RequestGrab(Entity, Mutant.Target);
	}
	else if (FVector::Dist2D(Victim, Data.PathEnd) > Data.RepathDistance)
	{
		TArray<FVector> Points;
		if (!Mutants.FindGroundPath(Path.Location, Victim, Points))
		{
			Mutants.GiveUpVictim(Mutant.Target);
			Mutant.Target = FMassEntityHandle();
		}
		else
		{
			Data.PathEnd = Victim;
			Path.Follow(MoveTemp(Points), Data.Speed, 0.f);
		}
	}
	WakeAfter(Context, Data.LookInterval);
	return EStateTreeRunStatus::Running;
}

void FCropoutMutantHuntTask::ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	Context.GetExternalData(MutantHandle).Target = FMassEntityHandle();
}

// ---------------------------------------------------------------------------------------------------------------------
// Go home
// ---------------------------------------------------------------------------------------------------------------------

EStateTreeRunStatus FCropoutMutantGoHomeTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	Data.bInTunnel = false;
	const UCropoutMutantSubsystem& Mutants = Context.GetExternalData(MutantSubsystemHandle);
	FCropoutMutantPathFragment& Path = Context.GetExternalData(PathHandle);
	TArray<FVector> Points;
	if (Context.GetExternalData(MutantHandle).Place == ECropoutMutantPlace::Surface && !Mutants.FindGroundPath(Path.Location, Mutants.GetHole(), Points))
	{
		Points = {Mutants.GetHole()}; // it came from there: better through a bush than never home
	}
	Path.Follow(MoveTemp(Points), Data.Speed, 0.f);
	WakeAfter(Context, FinishWakeDelay); // it may stand at the hole already
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FCropoutMutantGoHomeTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	FCropoutMutantPathFragment& Path = Context.GetExternalData(PathHandle);
	if (!Path.IsDone())
	{
		return EStateTreeRunStatus::Running;
	}
	if (Data.bInTunnel)
	{
		return Finish(Context, EStateTreeRunStatus::Succeeded);
	}
	Data.bInTunnel = true;
	Context.GetExternalData(MutantHandle).Place = ECropoutMutantPlace::Tunnel;
	Path.Follow(Context.GetExternalData(MutantSubsystemHandle).GetRouteHome(), Data.Speed, GetLane(Context));
	WakeAfter(Context, FinishWakeDelay); // also if there is no route
	return EStateTreeRunStatus::Running;
}
