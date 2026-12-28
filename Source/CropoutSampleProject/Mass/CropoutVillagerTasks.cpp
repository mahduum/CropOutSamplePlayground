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

	/** Footprint of a target: an interactable entity or an actor. */
	struct FTargetShape
	{
		FVector Center = FVector::ZeroVector;
		FVector2D HalfSize = FVector2D::ZeroVector;
		float Yaw = 0.f;
		/** Bridge pieces: may only be approached from this side (towards the finished part). */
		TOptional<FVector> OnlyFrom;
	};

	bool GetShape(const UCropoutWorldSubsystem& World, const FCropoutTargetRef& Target, FTargetShape& Out)
	{
		if (Target.IsEntity())
		{
			FCropoutInteractableInfo Info;
			if (!World.GetInfo(Target.Entity, Info))
			{
				return false;
			}
			Out.Center = Info.Location;
			Out.HalfSize = Info.HalfSize;
			Out.Yaw = Info.Yaw;
			if (Info.bBridgeSegment)
			{
				Out.OnlyFrom = -Info.BridgeDirection;
			}
			return true;
		}
		const AActor* Actor = Target.GetActor();
		if (!Actor)
		{
			return false;
		}
		FVector BoundsCenter, BoundsExtent;
		Actor->GetActorBounds(false, BoundsCenter, BoundsExtent);
		Out.Center = FVector(BoundsCenter.X, BoundsCenter.Y, Actor->GetActorLocation().Z);
		Out.HalfSize = FVector2D(BoundsExtent);
		return true;
	}

	/**
	 * NavMesh queries for one villager. Walk fails if there is no path, so the finders only pick points that can be reached:
	 * a villager then picks another target instead of failing at one across the river. "Reachable" is answered by the NavMesh
	 * regions of UCropoutWorldSubsystem, which costs a polygon lookup instead of a path search.
	 */
	struct FVillagerNav
	{
		FVillagerNav(UWorld* InWorld, const UCropoutWorldSubsystem& InRegions, const FVector& InLocation, const float Radius, const float Height)
			: Regions(InRegions)
			, Location(InLocation)
			, Start(InLocation)
			, Extent(GetDefault<UCropoutMassSettings>()->NavProjectionExtent)
		{
			System = FNavigationSystem::GetCurrent<UNavigationSystemV1>(InWorld);
			// A level can have one NavMesh per agent size. Pick the one that the path request will use: same radius and height.
			Data = System ? System->GetNavDataForProps(FNavAgentProperties(Radius, Height), Location) : nullptr;
			// The same start as the path request processor will use, so that "reachable" here means "path found" there, also for
			// a villager whose ground was cut away.
			Regions.FindWalkableStart(Location, Start);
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

		bool ProjectReachable(const FVector& Point, FVector& OutPoint) const
		{
			return Project(Point, OutPoint) && Regions.AreConnected(Start, OutPoint);
		}

		/** Reachable point at the side of the target that is closest to the villager. */
		bool FindApproach(const FTargetShape& Target, const FCropoutApproachSettings& Settings, FVector& OutPoint) const
		{
			// The target itself usually blocks the NavMesh, so there is no path to its center. Try points around it.
			const FVector FirstDirection = Target.OnlyFrom.IsSet() ? Target.OnlyFrom.GetValue()
				: (Location - Target.Center).GetSafeNormal2D(UE_SMALL_NUMBER, FVector::ForwardVector);
			// A bridge piece is approached from the finished part only, a little to the left or right at most.
			const int32 NumDirections = Target.OnlyFrom.IsSet() ? 3 : FMath::Max(1, Settings.NumDirections);
			const double AngleStep = Target.OnlyFrom.IsSet() ? 25.0 : 360.0 / NumDirections;
			const FQuat ToLocal = FQuat(FVector::UpVector, -FMath::DegreesToRadians(Target.Yaw));
			for (int32 Index = 0; Index < NumDirections; ++Index)
			{
				// 0, +1, -1, +2, -2, ... steps away from the first direction
				const int32 Step = (Index % 2 ? 1 : -1) * ((Index + 1) / 2);
				const FVector Direction = FirstDirection.RotateAngleAxis(AngleStep * Step, FVector::UpVector);

				double Edge = 0.0;
				if (Settings.bFromBounds || Target.OnlyFrom.IsSet())
				{
					// Distance from the center to the edge of the (rotated) footprint in this direction: the nearer of its two sides.
					const FVector Local = ToLocal.RotateVector(Direction);
					const double EdgeX = FMath::IsNearlyZero(Local.X) ? UE_BIG_NUMBER : Target.HalfSize.X / FMath::Abs(Local.X);
					const double EdgeY = FMath::IsNearlyZero(Local.Y) ? UE_BIG_NUMBER : Target.HalfSize.Y / FMath::Abs(Local.Y);
					Edge = FMath::Min(EdgeX, EdgeY);
				}
				if (ProjectReachable(Target.Center + Direction * (Edge + Settings.Distance), OutPoint))
				{
					return true;
				}
			}
			return false;
		}

		/** A place at the target that no other villager stands at or walks to. False if all are taken. */
		bool FindFreePlace(const FTargetShape& Target, const FCropoutApproachSettings& Settings, const UCropoutVillagerSubsystem& Villagers,
			const FMassEntityHandle Villager, FVector& OutPoint) const
		{
			const UCropoutMassSettings* MassSettings = GetDefault<UCropoutMassSettings>();
			const double Spacing = MassSettings->PlaceSpacing;
			const bool bOneSide = Target.OnlyFrom.IsSet(); // bridge pieces, see FindApproach
			const FVector FirstDirection = bOneSide ? Target.OnlyFrom.GetValue()
				: (Location - Target.Center).GetSafeNormal2D(UE_SMALL_NUMBER, FVector::ForwardVector);
			const FQuat ToLocal = FQuat(FVector::UpVector, -FMath::DegreesToRadians(Target.Yaw));

			// Every place in all rows, then the one with the shortest way first. A row farther out costs a detour, so a tree is
			// surrounded before a second row forms, but nobody walks around a whole building for the front row.
			TArray<TPair<double, FVector>, TInlineAllocator<128>> Candidates;
			for (int32 Row = 0; Row < MassSettings->PlaceRows; ++Row)
			{
				const double Distance = Settings.Distance + Row * Spacing;
				const double Radius = Distance + (Settings.bFromBounds || bOneSide ? Target.HalfSize.GetMax() : 0.0);
				constexpr int32 MaxPlacesPerRow = 64;
				const int32 NumPlaces = bOneSide ? 3 : FMath::Clamp(FMath::FloorToInt32(UE_DOUBLE_TWO_PI * Radius / Spacing), 1, MaxPlacesPerRow);
				const double AngleStep = bOneSide ? 25.0 : 360.0 / NumPlaces;
				for (int32 Index = 0; Index < NumPlaces; ++Index)
				{
					const int32 Step = (Index % 2 ? 1 : -1) * ((Index + 1) / 2);
					const FVector Direction = FirstDirection.RotateAngleAxis(AngleStep * Step, FVector::UpVector);
					double Edge = 0.0;
					if (Settings.bFromBounds || bOneSide)
					{
						const FVector Local = ToLocal.RotateVector(Direction);
						Edge = FMath::Min(Target.HalfSize.X / FMath::Max(FMath::Abs(Local.X), UE_KINDA_SMALL_NUMBER),
							Target.HalfSize.Y / FMath::Max(FMath::Abs(Local.Y), UE_KINDA_SMALL_NUMBER));
					}
					const FVector Point = Target.Center + Direction * (Edge + Distance);
					Candidates.Emplace(FVector::Dist2D(Location, Point) + Row * MassSettings->PlaceRowDetour, Point);
				}
			}
			Candidates.Sort([](const TPair<double, FVector>& A, const TPair<double, FVector>& B) { return A.Key < B.Key; });
			for (const TPair<double, FVector>& Candidate : Candidates)
			{
				// The grid first, it is cheaper than the NavMesh. Then again, because the projection moves the point.
				if (Villagers.IsPlaceFree(Candidate.Value, Villager) && ProjectReachable(Candidate.Value, OutPoint) && Villagers.IsPlaceFree(OutPoint, Villager))
				{
					return true;
				}
			}
			return false;
		}

	private:
		const UCropoutWorldSubsystem& Regions;
		UNavigationSystemV1* System = nullptr;
		const ANavigationData* Data = nullptr;
		FVector Location;
		FVector Start;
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
	Linker.LinkExternalData(WorldSubsystemHandle);
	Linker.LinkExternalData(PathRequestHandle);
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

void FCropoutVillagerTaskBase::SetDestination(FStateTreeExecutionContext& Context, const FVector& Destination) const
{
	// Only written down. Cropout Walk turns it into a request, the path request processor into a path.
	FCropoutPathRequestFragment& Request = Context.GetExternalData(PathRequestHandle);
	Request.Destination = Destination;
	Request.bHasDestination = true;
	// From now on others choose a different place.
	Context.GetExternalData(VillagerSubsystemHandle).TakePlace(Destination, ToMass(Context).GetEntity(), Request);
}

bool FCropoutVillagerTaskBase::GetTargetLocation(FStateTreeExecutionContext& Context, const FCropoutTargetRef& Target, FVector& OutLocation) const
{
	FTargetShape Shape;
	if (!GetShape(Context.GetExternalData(WorldSubsystemHandle), Target, Shape))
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
	const FVillagerNav Nav(Context.GetWorld(), World, Location, Context.GetExternalData(AgentRadiusHandle).Radius, Context.GetExternalData(AgentHeightHandle).Height);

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
	FTargetShape Shape;
	// 1. What the player pointed at. Used once: afterwards the villager goes on with the nearest ones.
	if (Data.bPreferCommandTarget)
	{
		const FCropoutTargetRef Commanded = Villager.CommandTarget;
		Villager.CommandTarget.Reset();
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
		if (bMatches && GetShape(World, Commanded, Shape) && Nav.FindApproach(Shape, Data.Approach, Point))
		{
			Villager.SetTarget(Data.Slot, Commanded);
			return EStateTreeRunStatus::Running;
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
	TArray<FMassEntityHandle> Entities;
	TArray<TPair<double, FCropoutTargetRef>> Candidates;
	for (const FName Tag : Tags)
	{
		Candidates.Reset();
		World.FindNearest(Location, Kinds, Tag, Data.MaxPathTests, Entities);
		for (const FMassEntityHandle Entity : Entities)
		{
			FCropoutInteractableInfo Info;
			if (World.GetInfo(Entity, Info))
			{
				Candidates.Emplace(FVector::DistSquared2D(Info.Location, Location), FCropoutTargetRef::FromEntity(Entity));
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

		// 3. The first reachable one.
		for (int32 Index = 0; Index < Candidates.Num() && Index < Data.MaxPathTests; ++Index)
		{
			if (GetShape(World, Candidates[Index].Value, Shape) && Nav.FindApproach(Shape, Data.Approach, Point))
			{
				Villager.SetTarget(Data.Slot, Candidates[Index].Value);
				return EStateTreeRunStatus::Running;
			}
		}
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
	const UCropoutWorldSubsystem& World = Context.GetExternalData(WorldSubsystemHandle);
	const FVillagerNav Nav(Context.GetWorld(), World, Context.GetExternalData(TransformHandle).GetTransform().GetLocation(),
		Context.GetExternalData(AgentRadiusHandle).Radius, Context.GetExternalData(AgentHeightHandle).Height);

	FVector Point;
	FTargetShape Shape;
	if (!GetShape(World, Context.GetExternalData(VillagerHandle).GetTarget(Data.Slot), Shape)
		|| (!Nav.FindFreePlace(Shape, Data.Approach, Context.GetExternalData(VillagerSubsystemHandle), ToMass(Context).GetEntity(), Point)
			&& !Nav.FindApproach(Shape, Data.Approach, Point))) // all taken: share one
	{
		return Finish(Context, EStateTreeRunStatus::Failed);
	}
	SetDestination(Context, Point);
	return EStateTreeRunStatus::Running;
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
	const FVillagerNav Nav(Context.GetWorld(), Context.GetExternalData(WorldSubsystemHandle), Location,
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
	Request.CorridorWidth = Data.CorridorWidth;
	Request.OffsetFromBoundaries = Data.OffsetFromBoundaries;
	Data.Serial = static_cast<uint16>(Request.Serial + 1);
	Request.Request(Data.Serial);
	// Nothing else: the path request processor answers in this frame or one of the next, and wakes the tree when it has to
	// decide (no path, or already there). A villager on its way is woken by the end of the path.
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FCropoutWalkTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	const FInstanceDataType& Data = Context.GetInstanceData(*this);
	const FCropoutPathRequestFragment& Request = Context.GetExternalData(PathRequestHandle);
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
	return ShortPath.IsDone() && !ShortPath.bPartialResult ? EStateTreeRunStatus::Succeeded : EStateTreeRunStatus::Running;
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
	Stand(Context, TargetLocation);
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

	Data.Remaining = Duration;
	Stand(Context, CropLocation);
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
	Stand(Context, SiteLocation);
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
	Stand(Context, DropOffLocation);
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
