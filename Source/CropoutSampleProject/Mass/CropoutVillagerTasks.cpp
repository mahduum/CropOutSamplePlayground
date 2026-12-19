// Read the overview at the top of CropoutVillagerTasks.h first. Suggested order here: Task base, Wait, Gather, then the
// Find tasks.

#include "Mass/CropoutVillagerTasks.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/GameModeBase.h"
#include "Mass/CropoutBlueprintBridge.h"
#include "Mass/CropoutMassSettings.h"
#include "Mass/CropoutVillagerSubsystem.h"
#include "Mass/EntityFragments.h"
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

	/**
	 * NavMesh queries for one villager. Path Follow walks to any point it is given, but fails if there is no path. The
	 * finders ask for a path beforehand, so a villager picks another target instead of failing at one across the river.
	 */
	struct FVillagerNav
	{
		FVillagerNav(UWorld* InWorld, const FVector& InLocation, const float Radius, const float Height)
			: Location(InLocation)
			, Extent(GetDefault<UCropoutMassSettings>()->NavProjectionExtent)
		{
			System = FNavigationSystem::GetCurrent<UNavigationSystemV1>(InWorld);
			// A level can have one NavMesh per agent size. Pick the one that Path Follow will use later: same radius and height.
			Data = System ? System->GetNavDataForProps(FNavAgentProperties(Radius, Height), Location) : nullptr;
		}

		bool ProjectReachable(const FVector& Point, FVector& OutPoint) const
		{
			FNavLocation Projected;
			if (!Data || !System->ProjectPointToNavigation(Point, Projected, Extent, Data))
			{
				return false;
			}
			// A partial path ends at the closest reachable point instead of the target. For us that means "not reachable".
			const FPathFindingResult Result = System->FindPathSync(FPathFindingQuery(nullptr, *Data, Location, Projected.Location));
			if (!Result.IsSuccessful() || !Result.Path.IsValid() || Result.Path->IsPartial())
			{
				return false;
			}
			OutPoint = Projected.Location;
			return true;
		}

		bool Project(const FVector& Point, FVector& OutPoint) const
		{
			FNavLocation Projected;
			if (!Data || !System->ProjectPointToNavigation(Point, Projected, Extent, Data))
			{
				return false;
			}
			OutPoint = Projected.Location;
			return true;
		}

		/** Reachable point at the side of Target that is closest to the villager. */
		bool FindApproach(const AActor& Target, const FCropoutApproachSettings& Settings, FVector& OutPoint) const
		{
			// The actor itself usually blocks the NavMesh, so there is no path to its center. Try points around it.
			FVector Center = Target.GetActorLocation();
			FVector BoundsExtent = FVector::ZeroVector;
			if (Settings.bFromBounds)
			{
				FVector BoundsCenter;
				Target.GetActorBounds(false, BoundsCenter, BoundsExtent);
				Center = FVector(BoundsCenter.X, BoundsCenter.Y, Center.Z);
			}

			const FVector ToVillager = (Location - Center).GetSafeNormal2D(UE_SMALL_NUMBER, FVector::ForwardVector);
			const int32 NumDirections = FMath::Max(1, Settings.NumDirections);
			for (int32 Index = 0; Index < NumDirections; ++Index)
			{
				// 0, +1, -1, +2, -2, ... steps away from the villager's side
				const int32 Step = (Index % 2 ? 1 : -1) * ((Index + 1) / 2);
				const FVector Direction = ToVillager.RotateAngleAxis(360.0 * Step / NumDirections, FVector::UpVector);

				double Edge = 0.0;
				if (Settings.bFromBounds)
				{
					// Distance from the center to the edge of the bounding box in this direction: the nearer one of its two sides.
					const double EdgeX = FMath::IsNearlyZero(Direction.X) ? UE_BIG_NUMBER : BoundsExtent.X / FMath::Abs(Direction.X);
					const double EdgeY = FMath::IsNearlyZero(Direction.Y) ? UE_BIG_NUMBER : BoundsExtent.Y / FMath::Abs(Direction.Y);
					Edge = FMath::Min(EdgeX, EdgeY);
				}
				if (ProjectReachable(Center + Direction * (Edge + Settings.Distance), OutPoint))
				{
					return true;
				}
			}
			return false;
		}

		const UNavigationSystemV1* GetSystem() const { return System; }

	private:
		UNavigationSystemV1* System = nullptr;
		const ANavigationData* Data = nullptr;
		FVector Location;
		FVector Extent;
	};

	// Node functions get the general StateTree context. In a tree with the Mass schema it is always this derived class, which
	// also knows the entity and the command buffer.
	const FMassStateTreeExecutionContext& ToMass(const FStateTreeExecutionContext& Context)
	{
		return static_cast<const FMassStateTreeExecutionContext&>(Context);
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
	// We never use this one. NavMesh Path Follow in the same tree writes it, but in 5.9 the engine's NavMesh tasks declare
	// nothing themselves, so we do it for them (also for the move target and the short path).
	Builder.AddReadWrite<FMassNavMeshCachedPathFragment>();
	Builder.AddReadOnly(MovementParamsHandle);
	Builder.AddReadWrite(SignalSubsystemHandle);
	Builder.AddReadWrite(VillagerSubsystemHandle);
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

	MoveTarget.Center = Location;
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

void FCropoutVillagerTaskBase::SetDestination(FStateTreeExecutionContext& Context, const FVector& Destination, FMassTargetLocation& OutTarget) const
{
	OutTarget.EndOfPathPosition = Destination;
	OutTarget.EndOfPathIntent = EMassMovementAction::Stand;

	// Special case "already there". For a path with a single point the engine's Path Follow starts no move, and as nothing
	// moves, nothing signals the end: the villager would stand in its Walk state forever. Two steps solve it. Path Follow
	// succeeds when the short path is done, and an empty path counts as done, so clear it. Then make sure the tree is ticked,
	// so that Path Follow gets to check it. For a real path this reset does no harm, Path Follow fills it again right after.
	Context.GetExternalData(ShortPathHandle).Reset();
	const FVector Location = Context.GetExternalData(TransformHandle).GetTransform().GetLocation();
	if (FVector::Dist2D(Location, Destination) < Context.GetExternalData(AgentRadiusHandle).Radius)
	{
		WakeAfter(Context, FinishWakeDelay);
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// Find nearest actor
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
	const FVector Location = Context.GetExternalData(TransformHandle).GetTransform().GetLocation();
	const FVillagerNav Nav(Context.GetWorld(), Location, Context.GetExternalData(AgentRadiusHandle).Radius, Context.GetExternalData(AgentHeightHandle).Height);

	TArray<FName, TInlineAllocator<4>> Tags;
	if (Data.bUseJobAsTag)
	{
		Tags.Add(Villager.Job);
	}
	else
	{
		Tags.Append(Data.Tags);
	}

	FVector Point;
	// 1. The actor the player pointed at. Used once: afterwards the villager goes on with the nearest ones.
	if (Data.bPreferCommandTarget)
	{
		AActor* Commanded = Villager.CommandTarget.Get();
		Villager.CommandTarget = nullptr;
		const bool bMatches = Commanded && Data.ActorClass && Commanded->IsA(Data.ActorClass)
			&& (Tags.IsEmpty() || Tags.ContainsByPredicate([Commanded](const FName Tag) { return Commanded->ActorHasTag(Tag); }));
		if (bMatches && Nav.FindApproach(*Commanded, Data.Approach, Point))
		{
			Villager.SetTarget(Data.Slot, Commanded);
			return EStateTreeRunStatus::Running;
		}
	}

	// 2. All candidates, nearest first. Going through all actors of a class is fine for something that happens every few
	// seconds per villager. With thousands of villagers this is the first thing to replace with a spatial lookup.
	TArray<AActor*> Actors;
	if (Data.ActorClass)
	{
		for (TActorIterator<AActor> It(Context.GetWorld(), Data.ActorClass); It; ++It)
		{
			Actors.Add(*It);
		}
	}
	Actors.Sort([&Location](const AActor& A, const AActor& B)
	{
		return FVector::DistSquared2D(A.GetActorLocation(), Location) < FVector::DistSquared2D(B.GetActorLocation(), Location);
	});

	// 3. The first reachable one. A path query is expensive, so it comes last and stops at the first success. The order of the
	// tags is a priority: farmers look for any crop to harvest before one that only needs care.
	if (Tags.IsEmpty())
	{
		Tags.Add(NAME_None); // any actor
	}
	for (const FName Tag : Tags)
	{
		int32 PathTests = 0;
		for (AActor* Actor : Actors)
		{
			if (!Tag.IsNone() && !Actor->ActorHasTag(Tag))
			{
				continue;
			}
			if (Nav.FindApproach(*Actor, Data.Approach, Point))
			{
				Villager.SetTarget(Data.Slot, Actor);
				return EStateTreeRunStatus::Running;
			}
			if (++PathTests >= Data.MaxPathTests)
			{
				break;
			}
		}
	}

	// Failed: the transition of the state decides what that means. For Collect it is "no work left, back to Idle".
	Villager.SetTarget(Data.Slot, nullptr);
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
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	const AActor* Target = Context.GetExternalData(VillagerHandle).GetTarget(Data.Slot);
	const FVillagerNav Nav(Context.GetWorld(), Context.GetExternalData(TransformHandle).GetTransform().GetLocation(),
		Context.GetExternalData(AgentRadiusHandle).Radius, Context.GetExternalData(AgentHeightHandle).Height);

	FVector Point;
	if (!Target || !Nav.FindApproach(*Target, Data.Approach, Point))
	{
		return Finish(Context, EStateTreeRunStatus::Failed);
	}
	SetDestination(Context, Point, Data.TargetLocation);
	return EStateTreeRunStatus::Running;
}

FCropoutFindWanderLocationTask::FCropoutFindWanderLocationTask()
{
	bShouldCallTick = false;
}

EStateTreeRunStatus FCropoutFindWanderLocationTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	FTransformFragment& Transform = Context.GetExternalData(TransformHandle);
	const FVector Location = Transform.GetTransform().GetLocation();
	const FVillagerNav Nav(Context.GetWorld(), Location, Context.GetExternalData(AgentRadiusHandle).Radius, Context.GetExternalData(AgentHeightHandle).Height);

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
			SetDestination(Context, Point, Data.TargetLocation);
			return EStateTreeRunStatus::Running;
		}
	}
	return Finish(Context, EStateTreeRunStatus::Failed);
}

// ---------------------------------------------------------------------------------------------------------------------
// Wait
// ---------------------------------------------------------------------------------------------------------------------

EStateTreeRunStatus FCropoutWaitTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	// Instance data may still hold values of the last visit, so set everything that Tick uses.
	Data.Remaining = FMath::Max(0.f, Data.Duration + FMath::FRandRange(-Data.RandomDeviation, Data.RandomDeviation));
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

	AActor* Target = Context.GetExternalData(VillagerHandle).GetTarget(ECropoutVillagerTarget::Work);
	double Duration = 0.0;
	if (!Target || !CropoutBlueprintBridge::Interact(*Target, Duration))
	{
		return Finish(Context, EStateTreeRunStatus::Failed);
	}

	// From here on the pattern is: start the effects, remember the time, stand, tell the avatar, order the wake-up.
	CropoutBlueprintBridge::PlayWobble(*Target, Context.GetExternalData(TransformHandle).GetTransform().GetLocation());
	Data.WobblingActor = Target;
	Data.Remaining = static_cast<float>(Duration);
	Stand(Context, Target->GetActorLocation());
	// Only the wish is written. If an avatar exists, the sync processor passes it on and the Blueprint plays the montage.
	Context.GetExternalData(VisualHandle).SetAction(ECropoutVillagerAction::Work, Data.Remaining);
	WakeAfter(Context, Data.Remaining);
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FCropoutGatherTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	FCropoutVillagerFragment& Villager = Context.GetExternalData(VillagerHandle);
	// Ask again every time. The resource may have been destroyed since the last tick.
	AActor* Target = Villager.GetTarget(ECropoutVillagerTarget::Work);
	if (!Target)
	{
		return Finish(Context, EStateTreeRunStatus::Failed); // used up by another villager
	}

	Data.Remaining -= DeltaTime;
	if (Data.Remaining > UE_KINDA_SMALL_NUMBER)
	{
		WakeAfter(Context, Data.Remaining);
		return EStateTreeRunStatus::Running;
	}

	Data.WobblingActor = nullptr; // Remove Resource ends the wobble itself, and may destroy the target
	const bool bTaken = CropoutBlueprintBridge::TakeResource(*Target, Villager.CarriedResource, Villager.CarriedQuantity);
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
}

// ---------------------------------------------------------------------------------------------------------------------
// Farm
// ---------------------------------------------------------------------------------------------------------------------

EStateTreeRunStatus FCropoutFarmTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	AActor* Crop = Context.GetExternalData(VillagerHandle).GetTarget(ECropoutVillagerTarget::Work);

	// Read the tags first: Interact removes them while the crop changes its stage.
	Data.bHarvest = Crop && Crop->ActorHasTag(Data.HarvestTag);
	const bool bReady = Crop && (Data.bHarvest || Crop->ActorHasTag(Data.ReadyTag));
	double Duration = 0.0;
	if (!bReady || !CropoutBlueprintBridge::Interact(*Crop, Duration))
	{
		return Finish(Context, EStateTreeRunStatus::Failed); // another villager was faster
	}

	Data.Remaining = static_cast<float>(Duration);
	Stand(Context, Crop->GetActorLocation());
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
	AActor* Crop = Villager.GetTarget(ECropoutVillagerTarget::Work);
	const bool bDone = Crop && (!Data.bHarvest || CropoutBlueprintBridge::TakeResource(*Crop, Villager.CarriedResource, Villager.CarriedQuantity));
	return Finish(Context, bDone ? EStateTreeRunStatus::Succeeded : EStateTreeRunStatus::Failed);
}

void FCropoutFarmTask::ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	Context.GetExternalData(VisualHandle).SetAction(ECropoutVillagerAction::None);
}

// ---------------------------------------------------------------------------------------------------------------------
// Construct
// ---------------------------------------------------------------------------------------------------------------------

// Unlike gathering, the total time is not known: others may build at the same time. So the work is done in steps, and after
// each one the building says how much is left.
void FCropoutConstructTask::StartStep(FStateTreeExecutionContext& Context) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	Data.Remaining = Data.StepInterval;
	Context.GetExternalData(VisualHandle).SetAction(ECropoutVillagerAction::Work, Data.StepInterval);
	WakeAfter(Context, Data.StepInterval);
}

EStateTreeRunStatus FCropoutConstructTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	const AActor* Building = Context.GetExternalData(VillagerHandle).GetTarget(ECropoutVillagerTarget::Work);
	if (!Building)
	{
		return Finish(Context, EStateTreeRunStatus::Failed);
	}
	Stand(Context, Building->GetActorLocation());
	StartStep(Context);
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FCropoutConstructTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	AActor* Building = Context.GetExternalData(VillagerHandle).GetTarget(ECropoutVillagerTarget::Work);
	if (!Building || !Building->ActorHasTag(Data.BuildTag))
	{
		return Finish(Context, EStateTreeRunStatus::Succeeded); // removed, or finished by another villager
	}

	Data.Remaining -= DeltaTime;
	if (Data.Remaining > UE_KINDA_SMALL_NUMBER)
	{
		WakeAfter(Context, Data.Remaining);
		return EStateTreeRunStatus::Running;
	}

	double RemainingWork = 0.0;
	if (!CropoutBlueprintBridge::Interact(*Building, RemainingWork))
	{
		return Finish(Context, EStateTreeRunStatus::Failed);
	}
	if (RemainingWork <= 0.0)
	{
		return Finish(Context, EStateTreeRunStatus::Succeeded);
	}
	StartStep(Context);
	return EStateTreeRunStatus::Running;
}

void FCropoutConstructTask::ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	Context.GetExternalData(VisualHandle).SetAction(ECropoutVillagerAction::None);
}

// ---------------------------------------------------------------------------------------------------------------------
// Deliver
// ---------------------------------------------------------------------------------------------------------------------

EStateTreeRunStatus FCropoutDeliverTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	const AActor* DropOff = Context.GetExternalData(VillagerHandle).GetTarget(ECropoutVillagerTarget::DropOff);
	if (!DropOff)
	{
		return Finish(Context, EStateTreeRunStatus::Failed);
	}
	Data.Remaining = Data.Duration;
	Stand(Context, DropOff->GetActorLocation());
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
