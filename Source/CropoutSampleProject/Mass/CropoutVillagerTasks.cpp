// Read the overview at the top of CropoutVillagerTasks.h first. Suggested order here: Task base, Wait, Gather, then the
// Find tasks.

#include "Mass/CropoutVillagerTasks.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/GameModeBase.h"
#include "Mass/CropoutBlueprintBridge.h"
#include "Mass/CropoutMassSettings.h"
#include "Mass/CropoutNavigation.h"
#include "Mass/CropoutVillagerSubsystem.h"
#include "Mass/CropoutWorldSubsystem.h"
#include "Mass/EntityFragments.h"
#include "Mutants/CropoutMutantSubsystem.h"
#include "MassActorSubsystem.h"
#include "MassCommonFragments.h"
#include "MassMovementFragments.h"
#include "MassNavigationFragments.h"
#include "MassNavMeshNavigationFragments.h"
#include "MassNavMeshNavigationUtils.h"
#include "MassSignalSubsystem.h"
#include "MassStateTreeDependency.h"
#include "MassStateTreeExecutionContext.h"
#include "NavigationData.h"
#include "NavigationSystem.h"
#include "NiagaraFunctionLibrary.h"
#include "NiagaraSystem.h"
#include "StateTreeLinker.h"

namespace
{
	/** Delay before a tree is woken after an instantly finished state. */
	constexpr float FinishWakeDelay = 0.1f;

	/** How far from its work slot a villager may stand while it works. */
	constexpr float SlotArrivalDistance = 30.f;

	// Node functions get the general StateTree context. In a tree with the Mass schema it is always this derived class, which
	// also knows the entity and the command buffer.
	const FMassStateTreeExecutionContext& ToMass(const FStateTreeExecutionContext& Context)
	{
		return static_cast<const FMassStateTreeExecutionContext&>(Context);
	}

	/** The mutants under the island may hear it. */
	void MakeNoise(const FStateTreeExecutionContext& Context, const FVector& Location, const FName Label)
	{
		if (UCropoutMutantSubsystem* Mutants = UWorld::GetSubsystem<UCropoutMutantSubsystem>(Context.GetWorld()))
		{
			Mutants->ReportWork(Location, Label);
		}
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// Conditions
// ---------------------------------------------------------------------------------------------------------------------

// Link runs once when the asset is loaded. It turns "I need this type" into an index, so access at runtime is fast.
bool FCropoutJobCondition::Link(FStateTreeLinker& Linker)
{
	Linker.LinkExternalData(VillagerHandle);
	return true;
}

// Declares the access, see FCropoutVillagerTaskBase::GetDependencies. Conditions only read: they can be evaluated several times while a state is selected, so they must not change anything.
void FCropoutJobCondition::GetDependencies(UE::MassBehavior::FStateTreeDependencyBuilder& Builder) const
{
	Builder.AddReadOnly(VillagerHandle);
}

bool FCropoutJobCondition::TestCondition(FStateTreeExecutionContext& Context) const
{
	return Context.GetInstanceData(*this).Jobs.Contains(Context.GetExternalData(VillagerHandle).Job);
}

bool FCropoutCarryingCondition::Link(FStateTreeLinker& Linker)
{
	Linker.LinkExternalData(VillagerHandle);
	return true;
}

void FCropoutCarryingCondition::GetDependencies(UE::MassBehavior::FStateTreeDependencyBuilder& Builder) const
{
	Builder.AddReadOnly(VillagerHandle);
}

bool FCropoutCarryingCondition::TestCondition(FStateTreeExecutionContext& Context) const
{
	return (Context.GetExternalData(VillagerHandle).CarriedQuantity > 0) != bInvert;
}

bool FCropoutMustWaitCondition::Link(FStateTreeLinker& Linker)
{
	Linker.LinkExternalData(AccessHandle);
	return true;
}

void FCropoutMustWaitCondition::GetDependencies(UE::MassBehavior::FStateTreeDependencyBuilder& Builder) const
{
	Builder.AddReadOnly(AccessHandle);
}

bool FCropoutMustWaitCondition::TestCondition(FStateTreeExecutionContext& Context) const
{
	const ECropoutAccessState State = Context.GetExternalData(AccessHandle).State;
	return State == ECropoutAccessState::MustWait || State == ECropoutAccessState::InLine;
}

// ---------------------------------------------------------------------------------------------------------------------
// Task base
// ---------------------------------------------------------------------------------------------------------------------

bool FCropoutVillagerTaskBase::Link(FStateTreeLinker& Linker)
{
	Linker.LinkExternalData(VillagerHandle);
	Linker.LinkExternalData(VisualHandle);
	Linker.LinkExternalData(TransformHandle);
	Linker.LinkExternalData(AgentRadiusHandle);
	Linker.LinkExternalData(AgentHeightHandle);
	Linker.LinkExternalData(MoveTargetHandle);
	Linker.LinkExternalData(ShortPathHandle);
	Linker.LinkExternalData(MovementParamsHandle);
	Linker.LinkExternalData(SignalSubsystemHandle);
	Linker.LinkExternalData(VillagerSubsystemHandle);
	Linker.LinkExternalData(WorldSubsystemHandle);
	Linker.LinkExternalData(PathRequestHandle);
	Linker.LinkExternalData(AccessHandle);
	Linker.LinkExternalData(WorkAccessHandle);
	return true;
}

// Mass creates a processor for this tree, and its schedule is based on the sum of what all nodes declare here. Data that is
// not declared still works, but another processor could use it at the same time on another thread.
void FCropoutVillagerTaskBase::GetDependencies(UE::MassBehavior::FStateTreeDependencyBuilder& Builder) const
{
	Builder.AddReadWrite(VillagerHandle);
	Builder.AddReadWrite(VisualHandle);
	Builder.AddReadWrite(TransformHandle);
	Builder.AddReadOnly(AgentRadiusHandle);
	Builder.AddReadOnly(AgentHeightHandle);
	Builder.AddReadWrite(MoveTargetHandle);
	Builder.AddReadWrite(ShortPathHandle);
	Builder.AddReadOnly(MovementParamsHandle);
	Builder.AddReadWrite(SignalSubsystemHandle);
	Builder.AddReadWrite(VillagerSubsystemHandle);
	Builder.AddReadWrite(WorldSubsystemHandle);
	Builder.AddReadWrite(PathRequestHandle);
	Builder.AddReadWrite(AccessHandle);
	Builder.AddReadWrite(WorkAccessHandle);
}

void FCropoutVillagerTaskBase::WakeAfter(FStateTreeExecutionContext& Context, const float Delay) const
{
	// "Deferred": the request goes into Mass's command buffer and is carried out after processing. Then UMassSignalSubsystem
	// waits for the time to pass and signals the entity, and the StateTree processor ticks the tree.
	// A wake-up cannot be cancelled. If the villager has changed its state by then, the new state just gets an extra Tick. Every
	// Tick here therefore checks its remaining time and never assumes that being called means being done.
	const FMassStateTreeExecutionContext& MassContext = ToMass(Context);
	Context.GetExternalData(SignalSubsystemHandle).DelaySignalEntityDeferred(MassContext.GetMassEntityExecutionContext(),
		UE::Mass::Signals::NewStateTreeTaskRequired, MassContext.GetEntity(), FMath::Max(Delay, UE_KINDA_SMALL_NUMBER));
}

EStateTreeRunStatus FCropoutVillagerTaskBase::Finish(FStateTreeExecutionContext& Context, const EStateTreeRunStatus Status) const
{
	// When a state ends, the tree selects the next one in the same tick, so usually this is not needed. But the engine limits
	// how many states may follow each other in one tick, and a new state could be waiting for a signal that was sent
	// too early. One spare wake-up is cheap insurance against a villager that sleeps forever.
	WakeAfter(Context, FinishWakeDelay);
	return Status;
}

void FCropoutVillagerTaskBase::Stand(FStateTreeExecutionContext& Context, const TOptional<FVector>& FaceLocation) const
{
	// Movement in Mass is data too. The move target says where the villager should be and what it does there; the steering,
	// movement and orientation processors read it every frame. Nobody is told to stop, we only write "Stand, here".
	const FVector Location = Context.GetExternalData(TransformHandle).GetTransform().GetLocation();
	FMassMoveTargetFragment& MoveTarget = Context.GetExternalData(MoveTargetHandle);

	// On its slot or spot, and a last small step if it stands next to it.
	const FCropoutAccessFragment& Access = Context.GetExternalData(AccessHandle);
	const bool bAtPlace = Access.HasPlace() && FVector::Dist2D(Location, Access.Place) <= GetDefault<UCropoutMassSettings>()->PlaceSpacing * 0.5;
	MoveTarget.Center = bAtPlace ? FVector(Access.Place.X, Access.Place.Y, Location.Z) : Location;
	if (FaceLocation.IsSet())
	{
		// Smooth Orientation turns a standing villager to this direction.
		MoveTarget.Forward = (FaceLocation.GetValue() - Location).GetSafeNormal2D(UE_SMALL_NUMBER, MoveTarget.Forward);
	}
	// Stand, not Animate: with Animate the orientation processor ignores the villager and it would not turn to its work.
	// CreateNewAction also gives the action a new number, by which steering notices that something new has started.
	MoveTarget.CreateNewAction(EMassMovementAction::Stand, *Context.GetWorld());
	UE::MassNavigation::ActivateActionStand(Context.GetOwner(), ToMass(Context).GetEntity(),
		Context.GetExternalData(MovementParamsHandle).DefaultDesiredSpeed, MoveTarget, Context.GetExternalData(ShortPathHandle));
}

void FCropoutVillagerTaskBase::StandAtWork(FStateTreeExecutionContext& Context, const FVector& TargetLocation) const
{
	// The slot decides: towards the target, or as the designer turned the access point.
	const FCropoutAccessFragment& Access = Context.GetExternalData(AccessHandle);
	Stand(Context, Access.OwnsSlot() ? Context.GetExternalData(TransformHandle).GetTransform().GetLocation() + Access.Facing * 100.0 : TargetLocation);
}

void FCropoutVillagerTaskBase::LeaveWork(FStateTreeExecutionContext& Context) const
{
	Context.GetExternalData(WorkAccessHandle).Leave(ToMass(Context).GetEntity());
}

void FCropoutVillagerTaskBase::SetDestination(FStateTreeExecutionContext& Context, const FVector& Destination) const
{
	// Only written down. Cropout Walk turns it into a request, the path request processor into a path.
	FCropoutPathRequestFragment& Request = Context.GetExternalData(PathRequestHandle);
	Request.Destination = Destination;
	Request.bHasDestination = true;
	// Not to a target: whatever it worked at is over. From now on others choose a different place.
	LeaveWork(Context);
	Context.GetExternalData(VillagerSubsystemHandle).TakePlace(Destination, ToMass(Context).GetEntity(), Request);
}

bool FCropoutVillagerTaskBase::GetTargetLocation(FStateTreeExecutionContext& Context, const FCropoutTargetRef& Target, FVector& OutLocation) const
{
	FCropoutTargetShape Shape;
	if (!FCropoutTargetShape::Get(Context.GetExternalData(WorldSubsystemHandle), Target, Shape))
	{
		return false;
	}
	OutLocation = Shape.Center;
	return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Find nearest target
// ---------------------------------------------------------------------------------------------------------------------

FCropoutFindNearestActorTask::FCropoutFindNearestActorTask()
{
	// All the work is in EnterState. The task stays active (Running) but is never ticked.
	bShouldCallTick = false;
}

EStateTreeRunStatus FCropoutFindNearestActorTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	const FInstanceDataType& Data = Context.GetInstanceData(*this);
	FCropoutVillagerFragment& Villager = Context.GetExternalData(VillagerHandle);
	const UCropoutWorldSubsystem& World = Context.GetExternalData(WorldSubsystemHandle);
	const FVector Location = Context.GetExternalData(TransformHandle).GetTransform().GetLocation();
	const FCropoutVillagerNav Nav(Context.GetWorld(), World, Location, Context.GetExternalData(AgentRadiusHandle).Radius, Context.GetExternalData(AgentHeightHandle).Height);

	TArray<FName, TInlineAllocator<4>> Tags;
	if (Data.bUseJobAsTag)
	{
		Tags.Add(Villager.Job);
	}
	else
	{
		Tags.Append(Data.Tags);
	}

	// Entities are selected by their archetype (kind tag) and the grids of their type and state; actors by their class.
	const ECropoutInteractableKindFlags Kinds = static_cast<ECropoutInteractableKindFlags>(Data.Kinds);

	FVector Point;
	FCropoutTargetShape Shape;
	UCropoutWorkAccessSubsystem& WorkAccess = Context.GetExternalData(WorkAccessHandle);
	const FMassEntityHandle Entity = ToMass(Context).GetEntity();
	// 1. What the player pointed at, trip after trip, as in the original game.
	if (Data.bPreferCommandTarget)
	{
		const FCropoutTargetRef Commanded = Villager.CommandTarget;
		bool bMatches = false;
		if (Commanded.IsEntity())
		{
			bMatches = World.IsOfKind(Commanded.Entity, Kinds)
				&& (Tags.IsEmpty() || Tags.ContainsByPredicate([&World, &Commanded](const FName Tag) { return World.HasLabel(Commanded.Entity, Tag); }));
		}
		else if (AActor* Actor = Commanded.GetActor())
		{
			bMatches = Data.ActorClass && Actor->IsA(Data.ActorClass)
				&& (Tags.IsEmpty() || Tags.ContainsByPredicate([Actor](const FName Tag) { return Actor->ActorHasTag(Tag); }));
		}
		if (!bMatches || !FCropoutTargetShape::Get(World, Commanded, Shape))
		{
			// Used up, finished, or a crop that has to grow: the order is carried out.
			Villager.SetCommand(FCropoutTargetRef());
		}
		else if (Nav.FindApproach(Shape, Data.Approach, Point)) // blocked for now: another one this time, the order stays
		{
			int32 Waiting = 0;
			const bool bMayLeave = Villager.bCommandTripDone && GetDefault<UCropoutMassSettings>()->bLeaveBusyTargetAfterFirstTrip;
			if (!bMayLeave || WorkAccess.GetForecast(Entity, Commanded, Shape, Data.Approach, Nav, Waiting) == ECropoutSlotForecast::Free)
			{
				Villager.SetTarget(Data.Slot, Commanded);
				return EStateTreeRunStatus::Running;
			}
		}
	}

	// 2. Candidates per tag, nearest first: entities from the spatial grid, and actors of the class (few: the town center).
	// The order of the tags is a priority: farmers look for any crop to harvest before one that only needs care.
	if (Tags.IsEmpty())
	{
		Tags.Add(NAME_None); // anything
	}
	TArray<AActor*> Actors;
	if (Data.ActorClass)
	{
		for (TActorIterator<AActor> It(Context.GetWorld(), Data.ActorClass); It; ++It)
		{
			Actors.Add(*It);
		}
	}
	struct FBusyTarget
	{
		int32 Waiting = 0;
		int32 TagIndex = 0;
		double Distance = 0.0;
		FCropoutTargetRef Target;
	};
	TArray<FBusyTarget> Busy;
	TArray<FMassEntityHandle> Entities;
	TArray<TPair<double, FCropoutTargetRef>> Candidates;
	for (int32 TagIndex = 0; TagIndex < Tags.Num(); ++TagIndex)
	{
		const FName Tag = Tags[TagIndex];
		Candidates.Reset();
		World.FindNearest(Location, Kinds, Tag, Data.MaxCandidates, Entities);
		for (const FMassEntityHandle Found : Entities)
		{
			FCropoutInteractableInfo Info;
			if (World.GetInfo(Found, Info))
			{
				Candidates.Emplace(FVector::DistSquared2D(Info.Location, Location), FCropoutTargetRef::FromEntity(Found));
			}
		}
		for (AActor* Actor : Actors)
		{
			if (Tag.IsNone() || Actor->ActorHasTag(Tag))
			{
				Candidates.Emplace(FVector::DistSquared2D(Actor->GetActorLocation(), Location), FCropoutTargetRef::FromActor(Actor));
			}
		}
		Candidates.Sort([](const TPair<double, FCropoutTargetRef>& A, const TPair<double, FCropoutTargetRef>& B) { return A.Key < B.Key; });

		// 3. The first reachable one where the villager can work at once.
		for (const TPair<double, FCropoutTargetRef>& Candidate : Candidates)
		{
			if (!FCropoutTargetShape::Get(World, Candidate.Value, Shape) || !Nav.FindApproach(Shape, Data.Approach, Point))
			{
				continue;
			}
			int32 Waiting = 0;
			switch (WorkAccess.GetForecast(Entity, Candidate.Value, Shape, Data.Approach, Nav, Waiting))
			{
			case ECropoutSlotForecast::Free:
				Villager.SetTarget(Data.Slot, Candidate.Value);
				return EStateTreeRunStatus::Running;
			case ECropoutSlotForecast::Wait:
				Busy.Add({Waiting, TagIndex, Candidate.Key, Candidate.Value});
				break;
			case ECropoutSlotForecast::Unreachable:
				Busy.Add({MAX_int32, TagIndex, Candidate.Key, Candidate.Value}); // only if there is nothing else: may change soon
				break;
			}
		}
	}

	// 4. Everything is taken: the shortest line. With equal lines the more important tag, then the nearest.
	if (!Busy.IsEmpty())
	{
		const FBusyTarget* Best = &Busy[0];
		for (const FBusyTarget& Other : Busy)
		{
			if (MakeTuple(Other.Waiting, Other.TagIndex, Other.Distance) < MakeTuple(Best->Waiting, Best->TagIndex, Best->Distance))
			{
				Best = &Other;
			}
		}
		Villager.SetTarget(Data.Slot, Best->Target);
		return EStateTreeRunStatus::Running;
	}

	// Failed: the transition of the state decides what that means. For Collect it is "no work left, back to Idle".
	Villager.SetTarget(Data.Slot, FCropoutTargetRef());
	return Finish(Context, EStateTreeRunStatus::Failed);
}

// ---------------------------------------------------------------------------------------------------------------------
// Find approach / wander location
// ---------------------------------------------------------------------------------------------------------------------

FCropoutFindApproachLocationTask::FCropoutFindApproachLocationTask()
{
	bShouldCallTick = false;
}

EStateTreeRunStatus FCropoutFindApproachLocationTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	const FInstanceDataType& Data = Context.GetInstanceData(*this);
	const FCropoutTargetRef Target = Context.GetExternalData(VillagerHandle).GetTarget(Data.Slot);
	if (!Context.GetExternalData(WorkAccessHandle).TakeSlot(ToMass(Context).GetEntity(), Target, Data.Approach))
	{
		return Finish(Context, EStateTreeRunStatus::Failed);
	}
	// The place in the grid of taken places was taken together with the slot.
	FCropoutPathRequestFragment& Request = Context.GetExternalData(PathRequestHandle);
	Request.Destination = Context.GetExternalData(AccessHandle).Place;
	Request.bHasDestination = true;
	return EStateTreeRunStatus::Running;
}

// ---------------------------------------------------------------------------------------------------------------------
// Wait in line
// ---------------------------------------------------------------------------------------------------------------------

EStateTreeRunStatus FCropoutWaitInLineTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	Data.StoodSerial = INDEX_NONE;
	Data.LineEnd = FVector(UE_BIG_NUMBER);
	WakeAfter(Context, FinishWakeDelay);
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FCropoutWaitInLineTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	UCropoutWorkAccessSubsystem& WorkAccess = Context.GetExternalData(WorkAccessHandle);
	const FCropoutAccessFragment& Access = Context.GetExternalData(AccessHandle);
	FCropoutPathRequestFragment& Request = Context.GetExternalData(PathRequestHandle);
	const FMassEntityHandle Entity = ToMass(Context).GetEntity();
	const FCropoutTargetRef Target = Context.GetExternalData(VillagerHandle).GetTarget(Data.Slot);

	if (Access.State == ECropoutAccessState::Granted)
	{
		return Finish(Context, EStateTreeRunStatus::Succeeded);
	}
	// None: the line was sent away.
	if (Access.State == ECropoutAccessState::None || !WorkAccess.IsWorkable(Target))
	{
		return Finish(Context, EStateTreeRunStatus::Failed);
	}
	WakeAfter(Context, Data.CheckInterval);

	if (Access.State == ECropoutAccessState::MustWait)
	{
		// Not in line yet. Without a line a slot may have become free meanwhile.
		if (WorkAccess.TakeSlot(Entity, Target, Data.Approach))
		{
			return Finish(Context, EStateTreeRunStatus::Succeeded);
		}
		if (Access.State != ECropoutAccessState::MustWait)
		{
			return Finish(Context, EStateTreeRunStatus::Failed);
		}
		const FVector Location = Context.GetExternalData(TransformHandle).GetTransform().GetLocation();
		FVector LineEnd;
		if (WorkAccess.FindLineEnd(Entity, Target, Data.Approach, LineEnd))
		{
			const UCropoutMassSettings* Settings = GetDefault<UCropoutMassSettings>();
			const bool bNear = FVector::Dist2D(Location, LineEnd) <= Settings->WaitLineJoinDistance;
			if (bNear && WorkAccess.JoinLine(Entity, Target, Data.Approach))
			{
				return EStateTreeRunStatus::Running; // on the way to its spot
			}
			// Follow the end of the line while it grows.
			const bool bWalking = Request.State == ECropoutPathState::Pending || Request.State == ECropoutPathState::Following;
			if (!bNear && (!bWalking || FVector::Dist2D(LineEnd, Data.LineEnd) > Settings->PlaceSpacing))
			{
				Data.LineEnd = LineEnd;
				Request.Destination = LineEnd;
				Request.bHasDestination = false;
				Request.SpeedScale = 1.f;
				Request.EndDistance = Settings->PlaceSpacing;
				Request.ArrivalDistance = -1.f;
				Request.Request(static_cast<uint16>(Request.Serial + 1));
			}
			if (!bNear)
			{
				return EStateTreeRunStatus::Running;
			}
		}
		// No room for a line here: wait where it is and try again.
		if (Data.StoodSerial != Request.Serial)
		{
			Data.StoodSerial = Request.Serial;
			Request.State = ECropoutPathState::None;
			FVector TargetLocation;
			Stand(Context, GetTargetLocation(Context, Target, TargetLocation) ? TOptional<FVector>(TargetLocation) : TOptional<FVector>());
		}
		return EStateTreeRunStatus::Running;
	}

	// In line. The line processor made the request for the walk to the spot; at its end, stand and look ahead.
	const FMassNavMeshShortPathFragment& ShortPath = Context.GetExternalData(ShortPathHandle);
	const bool bArrived = Request.State == ECropoutPathState::Following && ShortPath.IsDone() && !ShortPath.bPartialResult;
	const double ToSpot = FVector::Dist2D(Context.GetExternalData(TransformHandle).GetTransform().GetLocation(), Access.Place);
	if (bArrived && ToSpot > Request.ArrivalDistance)
	{
		Request.Request(static_cast<uint16>(Request.Serial + 1)); // ended next to the spot, see Cropout Walk
	}
	else if (bArrived)
	{
		Request.State = ECropoutPathState::None;
		Stand(Context, Context.GetExternalData(TransformHandle).GetTransform().GetLocation() + Access.Facing * 100.0);
	}
	else if (Request.State == ECropoutPathState::Failed)
	{
		Request.Request(static_cast<uint16>(Request.Serial + 1)); // somebody was in the way, try again
	}
	return EStateTreeRunStatus::Running;
}

void FCropoutWaitInLineTask::ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	// The spot is not given back here: a new order may send the villager to the same target. Everything else a villager can do
	// next gives it back (TakeSlot at another target, SetDestination, Cropout Wait).
	if (Context.GetExternalData(AccessHandle).State != ECropoutAccessState::InLine)
	{
		Context.GetExternalData(PathRequestHandle).State = ECropoutPathState::None;
	}
}

FCropoutFindWanderLocationTask::FCropoutFindWanderLocationTask()
{
	bShouldCallTick = false;
}

EStateTreeRunStatus FCropoutFindWanderLocationTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	const FInstanceDataType& Data = Context.GetInstanceData(*this);
	FTransformFragment& Transform = Context.GetExternalData(TransformHandle);
	const FVector Location = Transform.GetTransform().GetLocation();
	const FCropoutVillagerNav Nav(Context.GetWorld(), Context.GetExternalData(WorldSubsystemHandle), Location,
		Context.GetExternalData(AgentRadiusHandle).Radius, Context.GetExternalData(AgentHeightHandle).Height);

	// Around an actor and not around the villager, so that villagers stay near the town center and do not drift away.
	const AActor* Around = nullptr;
	if (Data.AroundClass)
	{
		for (TActorIterator<AActor> It(Context.GetWorld(), Data.AroundClass); It; ++It)
		{
			if (!Around || FVector::DistSquared2D(It->GetActorLocation(), Location) < FVector::DistSquared2D(Around->GetActorLocation(), Location))
			{
				Around = *It;
			}
		}
	}

	for (int32 Try = 0; Around && Try < Data.MaxTries; ++Try)
	{
		const double Distance = FMath::FRandRange(FMath::Min(Data.MinRadius, Data.MaxRadius), Data.MaxRadius);
		const FVector Candidate = Around->GetActorLocation() + FVector::ForwardVector.RotateAngleAxis(FMath::FRandRange(0.f, 360.f), FVector::UpVector) * Distance;

		FVector Point;
		if (Data.bTeleport && Nav.Project(Candidate, Point))
		{
			// The entity is moved, not an actor. The avatar follows with the next sync. The old move target has to be replaced as
			// well (Stand), or the villager would walk back to it.
			Transform.GetMutableTransform().SetLocation(Point);
			Stand(Context);
			return Finish(Context, EStateTreeRunStatus::Succeeded);
		}
		if (!Data.bTeleport && Nav.ProjectReachable(Candidate, Point))
		{
			SetDestination(Context, Point);
			return EStateTreeRunStatus::Running;
		}
	}
	return Finish(Context, EStateTreeRunStatus::Failed);
}

// ---------------------------------------------------------------------------------------------------------------------
// Walk
// ---------------------------------------------------------------------------------------------------------------------

EStateTreeRunStatus FCropoutWalkTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	FCropoutPathRequestFragment& Request = Context.GetExternalData(PathRequestHandle);
	if (!Request.bHasDestination)
	{
		return Finish(Context, EStateTreeRunStatus::Failed); // no finder before this task
	}
	// The destination is used once. A later Walk without a new finder fails instead of walking to an old point.
	Request.bHasDestination = false;
	Request.MovementStyle = Data.MovementStyle;
	Request.SpeedScale = Data.SpeedScale;
	Request.EndDistance = Data.EndDistanceThreshold;
	// A slot has to be reached: nobody works from farther away.
	Request.ArrivalDistance = Context.GetExternalData(AccessHandle).OwnsSlot() ? SlotArrivalDistance : -1.f;
	Request.CorridorWidth = Data.CorridorWidth;
	Request.OffsetFromBoundaries = Data.OffsetFromBoundaries;
	Data.Serial = static_cast<uint16>(Request.Serial + 1);
	Data.Corrections = 0;
	Request.Request(Data.Serial);
	// Nothing else: the path request processor answers in this frame or one of the next, and wakes the tree when it has to
	// decide (no path, or already there). A villager on its way is woken by the end of the path.
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FCropoutWalkTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	FCropoutPathRequestFragment& Request = Context.GetExternalData(PathRequestHandle);
	if (Request.Serial != Data.Serial || Request.State == ECropoutPathState::Failed || Request.State == ECropoutPathState::None)
	{
		return Finish(Context, EStateTreeRunStatus::Failed);
	}
	if (Request.State == ECropoutPathState::Pending)
	{
		return EStateTreeRunStatus::Running;
	}
	// Following. A long path is walked in pieces; UCropoutPathContinueProcessor hands out the next piece, so a done piece with
	// more to come (partial) is not the end.
	const FMassNavMeshShortPathFragment& ShortPath = Context.GetExternalData(ShortPathHandle);
	if (!ShortPath.IsDone() || ShortPath.bPartialResult)
	{
		return EStateTreeRunStatus::Running;
	}
	// For the engine a path ends as soon as the villager has passed its end, also far to the side of it when it had to avoid
	// others. A work slot has to be reached itself: walk the rest.
	const FCropoutAccessFragment& Access = Context.GetExternalData(AccessHandle);
	if (Access.OwnsSlot() && FVector::Dist2D(Context.GetExternalData(TransformHandle).GetTransform().GetLocation(), Access.Place) > SlotArrivalDistance)
	{
		constexpr uint8 MaxCorrections = 6;
		if (Data.Corrections >= MaxCorrections)
		{
			return Finish(Context, EStateTreeRunStatus::Failed);
		}
		++Data.Corrections;
		Request.Request(Data.Serial);
		return EStateTreeRunStatus::Running;
	}
	return EStateTreeRunStatus::Succeeded;
}

void FCropoutWalkTask::ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	// Interrupted or done: the request is over, the continue processor must not lead the villager further along this path.
	FCropoutPathRequestFragment& Request = Context.GetExternalData(PathRequestHandle);
	if (Request.Serial == Context.GetInstanceData(*this).Serial)
	{
		Request.State = ECropoutPathState::None;
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// Wait
// ---------------------------------------------------------------------------------------------------------------------

EStateTreeRunStatus FCropoutWaitTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	// Instance data may still hold values of the last visit, so set everything that Tick uses.
	Data.Remaining = FMath::Max(0.f, Data.Duration + FMath::FRandRange(-Data.RandomDeviation, Data.RandomDeviation));
	LeaveWork(Context); // a retry, or nothing to do
	Stand(Context);
	// Without this line the villager would wait forever: nothing else ticks the tree.
	WakeAfter(Context, Data.Remaining);
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FCropoutWaitTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	// Time since the last tick of this tree, which can be several seconds.
	Data.Remaining -= DeltaTime;
	if (Data.Remaining <= UE_KINDA_SMALL_NUMBER)
	{
		return EStateTreeRunStatus::Succeeded;
	}
	// Woken too early, by a signal meant for something else. Order a new wake-up for the rest.
	WakeAfter(Context, Data.Remaining);
	return EStateTreeRunStatus::Running;
}

// ---------------------------------------------------------------------------------------------------------------------
// Gather
// ---------------------------------------------------------------------------------------------------------------------

EStateTreeRunStatus FCropoutGatherTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	Data.WobblingActor = nullptr;

	const FCropoutTargetRef& Target = Context.GetExternalData(VillagerHandle).GetTarget(ECropoutVillagerTarget::Work);
	UCropoutWorldSubsystem& World = Context.GetExternalData(WorldSubsystemHandle);
	FVector TargetLocation;
	float Duration = 0.f;
	if (Target.IsEntity())
	{
		if (!World.BeginWork(Target.Entity, Duration) || !GetTargetLocation(Context, Target, TargetLocation))
		{
			return Finish(Context, EStateTreeRunStatus::Failed);
		}
		MakeNoise(Context, TargetLocation, World.GetFirstLabel(Target.Entity));
	}
	else
	{
		// An actor that is not an interactable type (yet): its Blueprint still does the work.
		AActor* Actor = Target.GetActor();
		double ActorDuration = 0.0;
		if (!Actor || !CropoutBlueprintBridge::Interact(*Actor, ActorDuration))
		{
			return Finish(Context, EStateTreeRunStatus::Failed);
		}
		CropoutBlueprintBridge::PlayWobble(*Actor, Context.GetExternalData(TransformHandle).GetTransform().GetLocation());
		Data.WobblingActor = Actor;
		Duration = static_cast<float>(ActorDuration);
		TargetLocation = Actor->GetActorLocation();
	}

	// From here on the pattern is: remember the time, stand, tell the avatar, order the wake-up.
	Data.Remaining = Duration;
	StandAtWork(Context, TargetLocation);
	// Only the wish is written. If an avatar exists, the sync processor passes it on and the Blueprint plays the montage.
	Context.GetExternalData(VisualHandle).SetAction(ECropoutVillagerAction::Work, Data.Remaining);
	WakeAfter(Context, Data.Remaining);
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FCropoutGatherTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	FCropoutVillagerFragment& Villager = Context.GetExternalData(VillagerHandle);
	UCropoutWorldSubsystem& World = Context.GetExternalData(WorldSubsystemHandle);
	// Ask again every time. The resource may have been used up by another villager since the last tick.
	const FCropoutTargetRef Target = Villager.GetTarget(ECropoutVillagerTarget::Work);
	FVector TargetLocation;
	if (!GetTargetLocation(Context, Target, TargetLocation))
	{
		return Finish(Context, EStateTreeRunStatus::Failed);
	}

	Data.Remaining -= DeltaTime;
	if (Data.Remaining > UE_KINDA_SMALL_NUMBER)
	{
		WakeAfter(Context, Data.Remaining);
		return EStateTreeRunStatus::Running;
	}

	bool bTaken = false;
	if (Target.IsEntity())
	{
		bTaken = World.TakeResource(Target.Entity, Villager.CarriedResource, Villager.CarriedQuantity);
	}
	else if (AActor* Actor = Target.GetActor())
	{
		Data.WobblingActor = nullptr; // Remove Resource ends the wobble itself, and may destroy the target
		bTaken = CropoutBlueprintBridge::TakeResource(*Actor, Villager.CarriedResource, Villager.CarriedQuantity);
	}
	if (bTaken)
	{
		Villager.NoteTripDone();
	}
	return Finish(Context, bTaken ? EStateTreeRunStatus::Succeeded : EStateTreeRunStatus::Failed);
}

// ExitState runs however the state ends: done, failed, or interrupted by a new order. So this is the place to clean up.
// Do not use the villager's work target for that: an order for a different job has already cleared it (ApplyJob).
void FCropoutGatherTask::ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	if (AActor* Wobbling = Data.WobblingActor.Get())
	{
		CropoutBlueprintBridge::EndWobble(*Wobbling);
	}
	Data.WobblingActor = nullptr;
	Context.GetExternalData(VisualHandle).SetAction(ECropoutVillagerAction::None);
	LeaveWork(Context);
}

// ---------------------------------------------------------------------------------------------------------------------
// Farm
// ---------------------------------------------------------------------------------------------------------------------

EStateTreeRunStatus FCropoutFarmTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	const FCropoutTargetRef& Crop = Context.GetExternalData(VillagerHandle).GetTarget(ECropoutVillagerTarget::Work);
	UCropoutWorldSubsystem& World = Context.GetExternalData(WorldSubsystemHandle);

	// Read the labels first: starting the work removes them while the crop changes its stage.
	Data.bHarvest = Crop.IsEntity() && World.HasLabel(Crop.Entity, Data.HarvestTag);
	const bool bReady = Data.bHarvest || (Crop.IsEntity() && World.HasLabel(Crop.Entity, Data.ReadyTag));
	float Duration = 0.f;
	FVector CropLocation;
	if (!bReady || !GetTargetLocation(Context, Crop, CropLocation) || !World.BeginWork(Crop.Entity, Duration))
	{
		return Finish(Context, EStateTreeRunStatus::Failed); // another villager was faster
	}
	if (Data.bHarvest)
	{
		MakeNoise(Context, CropLocation, Data.HarvestTag); // looking after a crop is silent
	}

	Data.Remaining = Duration;
	StandAtWork(Context, CropLocation);
	Context.GetExternalData(VisualHandle).SetAction(ECropoutVillagerAction::Work, Data.Remaining);
	WakeAfter(Context, Data.Remaining);
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FCropoutFarmTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	Data.Remaining -= DeltaTime;
	if (Data.Remaining > UE_KINDA_SMALL_NUMBER)
	{
		WakeAfter(Context, Data.Remaining);
		return EStateTreeRunStatus::Running;
	}

	FCropoutVillagerFragment& Villager = Context.GetExternalData(VillagerHandle);
	const FCropoutTargetRef& Crop = Villager.GetTarget(ECropoutVillagerTarget::Work);
	UCropoutWorldSubsystem& World = Context.GetExternalData(WorldSubsystemHandle);
	const bool bDone = Crop.IsEntity() && (!Data.bHarvest || World.TakeResource(Crop.Entity, Villager.CarriedResource, Villager.CarriedQuantity));
	if (bDone)
	{
		Villager.NoteTripDone();
	}
	return Finish(Context, bDone ? EStateTreeRunStatus::Succeeded : EStateTreeRunStatus::Failed);
}

void FCropoutFarmTask::ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	Context.GetExternalData(VisualHandle).SetAction(ECropoutVillagerAction::None);
	LeaveWork(Context);
}

// ---------------------------------------------------------------------------------------------------------------------
// Construct
// ---------------------------------------------------------------------------------------------------------------------

// Unlike gathering, the total time is not known: others may build at the same time. So the work is done in steps, and after
// each one the building says how much is left. The stages themselves are changed by UCropoutConstructionProcessor.
void FCropoutConstructTask::StartStep(FStateTreeExecutionContext& Context) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	Data.Remaining = Data.StepInterval;
	Context.GetExternalData(VisualHandle).SetAction(ECropoutVillagerAction::Work, Data.StepInterval);
	WakeAfter(Context, Data.StepInterval);
}

EStateTreeRunStatus FCropoutConstructTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FVector SiteLocation;
	if (!GetTargetLocation(Context, Context.GetExternalData(VillagerHandle).GetTarget(ECropoutVillagerTarget::Work), SiteLocation))
	{
		return Finish(Context, EStateTreeRunStatus::Failed);
	}
	StandAtWork(Context, SiteLocation);
	StartStep(Context);
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FCropoutConstructTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	const FCropoutTargetRef& Site = Context.GetExternalData(VillagerHandle).GetTarget(ECropoutVillagerTarget::Work);
	UCropoutWorldSubsystem& World = Context.GetExternalData(WorldSubsystemHandle);
	if (!Site.IsEntity() || !World.HasLabel(Site.Entity, Data.BuildTag))
	{
		return Finish(Context, EStateTreeRunStatus::Succeeded); // removed, or finished by another villager
	}

	Data.Remaining -= DeltaTime;
	if (Data.Remaining > UE_KINDA_SMALL_NUMBER)
	{
		WakeAfter(Context, Data.Remaining);
		return EStateTreeRunStatus::Running;
	}

	if (World.AddConstructionWork(Site.Entity, Data.WorkPerStep) <= 0.f)
	{
		return Finish(Context, EStateTreeRunStatus::Succeeded);
	}
	StartStep(Context);
	return EStateTreeRunStatus::Running;
}

void FCropoutConstructTask::ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	Context.GetExternalData(VisualHandle).SetAction(ECropoutVillagerAction::None);
	LeaveWork(Context);
}

// ---------------------------------------------------------------------------------------------------------------------
// Deliver
// ---------------------------------------------------------------------------------------------------------------------

EStateTreeRunStatus FCropoutDeliverTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	FVector DropOffLocation;
	if (!GetTargetLocation(Context, Context.GetExternalData(VillagerHandle).GetTarget(ECropoutVillagerTarget::DropOff), DropOffLocation))
	{
		return Finish(Context, EStateTreeRunStatus::Failed);
	}
	Data.Remaining = Data.Duration;
	StandAtWork(Context, DropOffLocation);
	Context.GetExternalData(VisualHandle).SetAction(ECropoutVillagerAction::Deliver, Data.Duration);
	WakeAfter(Context, Data.Duration);
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FCropoutDeliverTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	Data.Remaining -= DeltaTime;
	if (Data.Remaining > UE_KINDA_SMALL_NUMBER)
	{
		WakeAfter(Context, Data.Remaining);
		return EStateTreeRunStatus::Running;
	}

	FCropoutVillagerFragment& Villager = Context.GetExternalData(VillagerHandle);
	// The stock belongs to the game mode Blueprint, as before the conversion.
	AGameModeBase* GameMode = Context.GetWorld()->GetAuthGameMode();
	const bool bDelivered = GameMode && Villager.CarriedQuantity > 0
		&& CropoutBlueprintBridge::AddResource(*GameMode, Villager.CarriedResource, Villager.CarriedQuantity);
	// Also cleared if the delivery failed. Otherwise Is Carrying stays true and the villager would try it again forever.
	Villager.ClearCarried();
	return Finish(Context, bDelivered ? EStateTreeRunStatus::Succeeded : EStateTreeRunStatus::Failed);
}

void FCropoutDeliverTask::ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	Context.GetExternalData(VisualHandle).SetAction(ECropoutVillagerAction::None);
	LeaveWork(Context);
}

// ---------------------------------------------------------------------------------------------------------------------
// Niagara, job
// ---------------------------------------------------------------------------------------------------------------------

FCropoutSpawnNiagaraTask::FCropoutSpawnNiagaraTask()
{
	bShouldCallTick = false;
}

bool FCropoutSpawnNiagaraTask::Link(FStateTreeLinker& Linker)
{
	// A task may need more than the base class offers. Extend both functions, and call the base in both.
	Linker.LinkExternalData(ActorHandle);
	return FCropoutVillagerTaskBase::Link(Linker);
}

void FCropoutSpawnNiagaraTask::GetDependencies(UE::MassBehavior::FStateTreeDependencyBuilder& Builder) const
{
	FCropoutVillagerTaskBase::GetDependencies(Builder);
	Builder.AddReadWrite(ActorHandle);
}

EStateTreeRunStatus FCropoutSpawnNiagaraTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	UNiagaraSystem* System = Context.GetInstanceData(*this).System;
	const AActor* Avatar = Context.GetExternalData(ActorHandle).GetMutable();
	// No avatar, no effect: nobody is near enough to see it. The behaviour must never depend on an avatar.
	if (System && Avatar && Avatar->GetRootComponent())
	{
		UNiagaraFunctionLibrary::SpawnSystemAttached(System, Avatar->GetRootComponent(), NAME_None,
			FVector::ZeroVector, FRotator::ZeroRotator, EAttachLocation::KeepRelativeOffset, true);
	}
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FCropoutSetJobTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	UCropoutVillagerSubsystem::ApplyJob(Context.GetExternalData(VillagerHandle), Context.GetInstanceData(*this).Job);
	return Finish(Context, EStateTreeRunStatus::Succeeded);
}
