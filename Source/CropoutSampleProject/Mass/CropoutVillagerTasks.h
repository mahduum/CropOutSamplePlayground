#pragma once

// The villager's behaviour: nodes for the StateTree asset ST_VillagerMass. They replace the Behavior Trees, the Blackboard,
// the BTT_ task Blueprints and the AI controllers.
//
// THE TREE. States are tried from top to bottom, the first one whose conditions are true and whose tasks do not fail wins:
//
//   Root        on event Villager.JobChanged: choose again from here
//     Deliver   if Is Carrying        Find Nearest Target (town center)  > Walk > Put Down
//     Collect   if job Food/Wood/Stone  Find Nearest Target (job as label) > Walk > Gather
//     Farming   if job Farming        Work On Crop (Find Nearest Target  > Walk > Farm), else Wait For Crops
//     Build     if job Build          Find Nearest Target (label Build)  > Walk > Construct
//     Idle      always possible       Walk (Find Wander Location) > Nap, or Recover (teleport) if there is no path
//     Back To Idle   Set Job Idle, when nothing is left to do for the job
//     Retry          short Wait, so that a failure cannot repeat every frame
//   Every Walk to a target has a sibling Wait In Line: all work slots taken > stand in line > Walk (CropoutWorkAccess.h).
//   A finished cycle returns to Root. After gathering, Is Carrying is true, so Deliver wins: no explicit "next step".
//
//   Every "Walk" state has two tasks: one of our finders, which writes the destination into the villager's path request
//   (FCropoutPathRequestFragment), then Cropout Walk, which asks for the path and waits until it is walked. No bindings:
//   the request is entity data. The path itself is searched by a processor with a budget per frame, see CropoutNavigation.h.
//
// TARGETS. A target is an interactable ENTITY (tree, crop, building, bridge piece) or an ACTOR (the town center), see
// FCropoutTargetRef. Entities are found and changed through UCropoutWorldSubsystem.
//
// HOW A NODE IS BUILT. A node is a struct that exists ONCE in the asset and is shared by all villagers. Therefore all its
// functions are const, and nothing about a single villager may be stored in it. Data has two other places:
//   - Instance data (the ...InstanceData structs): one copy per villager while the state is active. Categories have a
//     meaning in the editor: Parameter = setting, Input = must be bound, Output = other nodes can bind to it. Members
//     without a category are private working memory, such as the remaining time.
//   - External data: fragments and subsystems that belong to the entity or the world. A node asks for them with a handle
//     (Link), declares how it uses them (GetDependencies) and reads them with Context.GetExternalData(Handle).
//
// SLEEPING TREES. This is the biggest difference to Behavior Trees. A Mass StateTree is not ticked every frame, but only
// when somebody sends a SIGNAL for its entity. A villager that walks for ten seconds costs no decision time at all;
// the path follow processor signals when the path is done. The price: a task that waits for something must arrange its own
// wake-up call (WakeAfter), or the villager sleeps forever. If a villager just stands there, look for a missing signal.
// DeltaTime in Tick is the time since the tree was last ticked, not the frame time, so counting down with it is correct.

#include "Mass/CropoutInteractableTypes.h"
#include "Mass/CropoutMassTypes.h"
#include "Mass/CropoutWorkAccess.h"
#include "MassMovementTypes.h"
#include "MassStateTreeTypes.h"
#include "Templates/SubclassOf.h"
#include "CropoutVillagerTasks.generated.h"

class UCropoutVillagerSubsystem;
class UCropoutWorldSubsystem;
class UMassSignalSubsystem;
struct FCropoutPathRequestFragment;
struct FMassDesiredMovementFragment;
class UNiagaraSystem;
struct FAgentHeightFragment;
struct FAgentRadiusFragment;
struct FMassActorFragment;
struct FMassMovementParameters;
struct FMassMoveTargetFragment;
struct FMassNavMeshShortPathFragment;
struct FMassStateTreeExecutionContext;
struct FTransformFragment;

// ---------------------------------------------------------------------------------------------------------------------
// Conditions
// ---------------------------------------------------------------------------------------------------------------------

USTRUCT()
struct FCropoutJobConditionInstanceData
{
	GENERATED_BODY()

	//~ EditAnywhere in instance data makes this a field of the node in the StateTree editor.
	/** Job table rows this state handles. */
	UPROPERTY(EditAnywhere, Category = Parameter)
	TArray<FName> Jobs;
};

/**
 * The villager has one of the jobs.
 * Replaces one Behavior Tree asset per job: the job is now data, and this condition on a state selects the branch.
 */
USTRUCT(meta = (DisplayName = "Cropout Has Job"))
struct FCropoutJobCondition : public FMassStateTreeConditionBase
{
	GENERATED_BODY()

	using FInstanceDataType = FCropoutJobConditionInstanceData;

protected:
	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual bool Link(FStateTreeLinker& Linker) override;
	virtual void GetDependencies(UE::MassBehavior::FStateTreeDependencyBuilder& Builder) const override;
	virtual bool TestCondition(FStateTreeExecutionContext& Context) const override;

	//~ Not data, but the way to find it. The template type says what is needed, Link fills the handle when the asset loads.
	TStateTreeExternalDataHandle<FCropoutVillagerFragment> VillagerHandle;
};

//~ Empty, as the condition has no settings per villager. Every node still needs an instance data type: without it
//~ Context.GetInstanceData(*this) would fail, and the pattern stays the same everywhere.
USTRUCT()
struct FCropoutCarryingConditionInstanceData
{
	GENERATED_BODY()
};

/** The villager carries a resource that has to be delivered. */
USTRUCT(meta = (DisplayName = "Cropout Is Carrying"))
struct FCropoutCarryingCondition : public FMassStateTreeConditionBase
{
	GENERATED_BODY()

	using FInstanceDataType = FCropoutCarryingConditionInstanceData;

protected:
	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual bool Link(FStateTreeLinker& Linker) override;
	virtual void GetDependencies(UE::MassBehavior::FStateTreeDependencyBuilder& Builder) const override;
	virtual bool TestCondition(FStateTreeExecutionContext& Context) const override;

	UPROPERTY(EditAnywhere, Category = Parameter)
	bool bInvert = false;

	TStateTreeExternalDataHandle<FCropoutVillagerFragment> VillagerHandle;
};

USTRUCT()
struct FCropoutMustWaitConditionInstanceData
{
	GENERATED_BODY()
};

/** All work slots of the target are taken, or others are already waiting. For the transition from Walk to Wait In Line. */
USTRUCT(meta = (DisplayName = "Cropout Must Wait In Line"))
struct FCropoutMustWaitCondition : public FMassStateTreeConditionBase
{
	GENERATED_BODY()

	using FInstanceDataType = FCropoutMustWaitConditionInstanceData;

protected:
	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual bool Link(FStateTreeLinker& Linker) override;
	virtual void GetDependencies(UE::MassBehavior::FStateTreeDependencyBuilder& Builder) const override;
	virtual bool TestCondition(FStateTreeExecutionContext& Context) const override;

	TStateTreeExternalDataHandle<FCropoutAccessFragment> AccessHandle;
};

// ---------------------------------------------------------------------------------------------------------------------
// Tasks
// ---------------------------------------------------------------------------------------------------------------------

/**
 * Shared data access and helpers of all villager tasks.
 *
 * Every task gets the same data, even if it does not use all of it. This costs nothing at runtime: a tree is run by one
 * processor, and the needs of all its nodes are added up for it anyway.
 *
 * May tasks touch actors? Only on the game thread. In UE 5.9 the processor that runs the trees is always there, because
 * it uses UMassStateTreeSubsystem, which is game thread only. If Epic ever changes that, these tasks have to be revised.
 */
USTRUCT(meta = (Hidden))
struct FCropoutVillagerTaskBase : public FMassStateTreeTaskBase
{
	GENERATED_BODY()

protected:
	virtual bool Link(FStateTreeLinker& Linker) override;
	virtual void GetDependencies(UE::MassBehavior::FStateTreeDependencyBuilder& Builder) const override;

	//~ The helpers are const and get the context passed in: see "How a node is built" at the top.
	/** Wakes the villager's tree again after Delay. Mass trees only tick when signalled. */
	void WakeAfter(FStateTreeExecutionContext& Context, float Delay) const;

	/** Returns Status and makes sure the tree is ticked again, even after a long chain of instantly finished states. */
	EStateTreeRunStatus Finish(FStateTreeExecutionContext& Context, EStateTreeRunStatus Status) const;

	/** Stops moving and turns to FaceLocation, if set. */
	void Stand(FStateTreeExecutionContext& Context, const TOptional<FVector>& FaceLocation = {}) const;

	/** Stands at work: turned as the villager's work slot says. */
	void StandAtWork(FStateTreeExecutionContext& Context, const FVector& TargetLocation) const;

	/** Gives back the work slot, or the spot in a line. */
	void LeaveWork(FStateTreeExecutionContext& Context) const;

	/** Writes the destination for the next Cropout Walk. */
	void SetDestination(FStateTreeExecutionContext& Context, const FVector& Destination) const;

	/** Location of a target, or false if it is gone. */
	bool GetTargetLocation(FStateTreeExecutionContext& Context, const FCropoutTargetRef& Target, FVector& OutLocation) const;

	TStateTreeExternalDataHandle<FCropoutVillagerFragment> VillagerHandle;
	TStateTreeExternalDataHandle<FCropoutVillagerVisualFragment> VisualHandle;
	TStateTreeExternalDataHandle<FTransformFragment> TransformHandle;
	TStateTreeExternalDataHandle<FAgentRadiusFragment> AgentRadiusHandle;
	TStateTreeExternalDataHandle<FAgentHeightFragment> AgentHeightHandle;
	TStateTreeExternalDataHandle<FMassMoveTargetFragment> MoveTargetHandle;
	TStateTreeExternalDataHandle<FMassNavMeshShortPathFragment> ShortPathHandle;
	TStateTreeExternalDataHandle<FMassMovementParameters> MovementParamsHandle;
	TStateTreeExternalDataHandle<UMassSignalSubsystem> SignalSubsystemHandle;
	TStateTreeExternalDataHandle<UCropoutVillagerSubsystem> VillagerSubsystemHandle;
	TStateTreeExternalDataHandle<UCropoutWorldSubsystem> WorldSubsystemHandle;
	TStateTreeExternalDataHandle<FCropoutPathRequestFragment> PathRequestHandle;
	TStateTreeExternalDataHandle<FCropoutAccessFragment> AccessHandle;
	TStateTreeExternalDataHandle<UCropoutWorkAccessSubsystem> WorkAccessHandle;
};

USTRUCT()
struct FCropoutFindNearestActorInstanceData
{
	GENERATED_BODY()

	/** Remember the found target as work target or drop-off. */
	UPROPERTY(EditAnywhere, Category = Parameter)
	ECropoutVillagerTarget Slot = ECropoutVillagerTarget::Work;

	/**
	 * Interactable entities of these kinds (trees and stones are resources, fields are crops, houses are buildings). Selected
	 * by the kind tag of their archetype. None: no entities, only actors of ActorClass.
	 */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (Bitmask, BitmaskEnum = "/Script/CropoutSampleProject.ECropoutInteractableKindFlags"))
	int32 Kinds = static_cast<int32>(ECropoutInteractableKindFlags::None);

	/** Actors of this class, for what is still an actor (the town center). None: no actors. */
	UPROPERTY(EditAnywhere, Category = Parameter)
	TSubclassOf<AActor> ActorClass;

	/**
	 * Labels (actor tags) in order of preference: the next one is only tried when nothing with the previous one is reachable.
	 * Empty: anything.
	 */
	UPROPERTY(EditAnywhere, Category = Parameter)
	TArray<FName> Tags;

	/** Look for the villager's job as label instead of Tags. */
	UPROPERTY(EditAnywhere, Category = Parameter)
	bool bUseJobAsTag = false;

	/** First try what the player sent the villager to, if it matches the class and one of the tags. */
	UPROPERTY(EditAnywhere, Category = Parameter)
	bool bPreferCommandTarget = false;

	UPROPERTY(EditAnywhere, Category = Parameter)
	FCropoutApproachSettings Approach;

	/**
	 * How many targets per tag are looked at, nearest first, for one where nobody waits. If there is none among them, the one with
	 * the shortest line is taken.
	 */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "1"))
	int32 MaxCandidates = 128;
};

/**
 * Finds a target that can be reached:
 *   1. what the player ordered, on every trip until it is used up or finished, even if the villager has to wait there
 *      (unless bLeaveBusyTargetAfterFirstTrip in the project settings lets it go elsewhere)
 *   2. the nearest one where nobody waits and a work slot is free
 *   3. the one with the shortest line, the nearest of these
 * Put it on a parent state: it keeps running, or fails if there is none.
 * On the parent (Collect) and not on a child (Walk) because a failing parent task rejects the whole branch at once, and
 * because the children then only deal with a target that exists. Replaces the EQS queries and BTT_FindNearestOfClass.
 * Entities come from the spatial grid of UCropoutWorldSubsystem; "reachable" means "in the same NavMesh region", no path
 * search is needed.
 */
USTRUCT(meta = (DisplayName = "Cropout Find Nearest Target"))
struct FCropoutFindNearestActorTask : public FCropoutVillagerTaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FCropoutFindNearestActorInstanceData;

	FCropoutFindNearestActorTask();

protected:
	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
};

USTRUCT()
struct FCropoutFindApproachLocationInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = Parameter)
	ECropoutVillagerTarget Slot = ECropoutVillagerTarget::Work;

	UPROPERTY(EditAnywhere, Category = Parameter)
	FCropoutApproachSettings Approach;
};

/**
 * Takes a work slot at the remembered target, as destination for Cropout Walk (place it before Walk in the same state).
 * Fails if none is free. Then Cropout Must Wait In Line is true, and the tree goes to the state Wait In Line.
 * It returns Running, although its work is done at once: a task that returns Succeeded completes the whole state, and the
 * villager would never start to walk. Walk is the task that completes the state.
 * Bridge pieces are approached only from the side of the finished part, so nobody builds from the far shore.
 */
USTRUCT(meta = (DisplayName = "Cropout Take Work Slot"))
struct FCropoutFindApproachLocationTask : public FCropoutVillagerTaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FCropoutFindApproachLocationInstanceData;

	FCropoutFindApproachLocationTask();

protected:
	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
};

USTRUCT()
struct FCropoutWaitInLineInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = Parameter)
	ECropoutVillagerTarget Slot = ECropoutVillagerTarget::Work;

	/** The same as in Cropout Take Work Slot. */
	UPROPERTY(EditAnywhere, Category = Parameter)
	FCropoutApproachSettings Approach;

	/** How often the villager looks up while nothing happens. What matters wakes it at once. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.1", Units = "s"))
	float CheckInterval = 0.5f;

	/** Number of the walk this task has already reacted to by standing still. */
	UPROPERTY()
	int32 StoodSerial = INDEX_NONE;

	UPROPERTY()
	FVector LineEnd = FVector::ZeroVector;
};

/**
 * Walks to the end of the waiting line of the target, takes a spot and stands there. UCropoutWaitLineProcessor moves the
 * villager up. Succeeds when it has got a work slot (go to Walk), fails if there is nothing to wait for any more.
 */
USTRUCT(meta = (DisplayName = "Cropout Wait In Line"))
struct FCropoutWaitInLineTask : public FCropoutVillagerTaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FCropoutWaitInLineInstanceData;

protected:
	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const override;
	virtual void ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
};

USTRUCT()
struct FCropoutFindWanderLocationInstanceData
{
	GENERATED_BODY()

	/** Wander around the nearest actor of this class. */
	UPROPERTY(EditAnywhere, Category = Parameter)
	TSubclassOf<AActor> AroundClass;

	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0", Units = "cm"))
	float MinRadius = 400.f;

	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0", Units = "cm"))
	float MaxRadius = 1000.f;

	/** Random points tried before the task fails. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "1"))
	int32 MaxTries = 8;

	/** Put the villager there at once instead of walking. Use it to recover a villager that has no path. */
	UPROPERTY(EditAnywhere, Category = Parameter)
	bool bTeleport = false;
};

/** Random point around an actor, to walk to (with Cropout Walk after it) or to teleport to. */
USTRUCT(meta = (DisplayName = "Cropout Find Wander Location"))
struct FCropoutFindWanderLocationTask : public FCropoutVillagerTaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FCropoutFindWanderLocationInstanceData;

	FCropoutFindWanderLocationTask();

protected:
	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
};

USTRUCT()
struct FCropoutWalkInstanceData
{
	GENERATED_BODY()

	/** Speed style of Project Settings > Mass > Movement. */
	UPROPERTY(EditAnywhere, Category = Parameter)
	FMassMovementStyleRef MovementStyle;

	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0"))
	float SpeedScale = 1.f;

	/** Distance to the destination that counts as arrived. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0", Units = "cm"))
	float EndDistanceThreshold = 20.f;

	/** Width of the corridor around the path in which the villager may avoid others. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0", Units = "cm"))
	float CorridorWidth = 600.f;

	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0", Units = "cm"))
	float OffsetFromBoundaries = 10.f;

	/** Number of this task's request, to recognize it in the fragment. */
	UPROPERTY()
	uint16 Serial = 0;

	/** How often the path ended next to the work slot instead of on it. */
	UPROPERTY()
	uint8 Corrections = 0;
};

/**
 * Walks to the destination a finder task wrote before it in the same state. Replaces the engine's NavMesh Path Follow.
 *
 * It searches no path itself. EnterState files a request, UCropoutPathRequestProcessor answers it within its budget per
 * frame and starts the move, and the engine's path follow processor signals the end of the path. Tick only reads the
 * result: Failed if there is no path, Succeeded at the end.
 */
USTRUCT(meta = (DisplayName = "Cropout Walk"))
struct FCropoutWalkTask : public FCropoutVillagerTaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FCropoutWalkInstanceData;

protected:
	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const override;
	virtual void ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
};

USTRUCT()
struct FCropoutWaitInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0", Units = "s"))
	float Duration = 1.f;

	/** Random time added or removed. The result is never negative. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0", Units = "s"))
	float RandomDeviation = 0.f;

	UPROPERTY()
	float Remaining = 0.f;
};

/**
 * Stands still for a while.
 * The simplest example of a waiting task and a good first one to read: EnterState starts the countdown and orders a wake-up
 * call, Tick counts down and succeeds. Gather, Farm, Construct and Deliver follow the same pattern.
 */
USTRUCT(meta = (DisplayName = "Cropout Wait"))
struct FCropoutWaitTask : public FCropoutVillagerTaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FCropoutWaitInstanceData;

protected:
	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const override;
};

USTRUCT()
struct FCropoutGatherInstanceData
{
	GENERATED_BODY()

	UPROPERTY()
	float Remaining = 0.f;

	//~ Kept here and not looked up in the villager: a new order clears the villager's targets before this task is exited.
	/** Actor whose wobble this task started and still has to end. Only actors wobble, see Stage4-Plan.md. */
	UPROPERTY()
	TWeakObjectPtr<AActor> WobblingActor;
};

/**
 * Works on the resource for the time given by its Interact, then picks up one load.
 * Nothing starts a delivery here. The load is entity data (CarriedQuantity), and the Deliver state reacts to it.
 */
USTRUCT(meta = (DisplayName = "Cropout Gather"))
struct FCropoutGatherTask : public FCropoutVillagerTaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FCropoutGatherInstanceData;

protected:
	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const override;
	virtual void ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
};

USTRUCT()
struct FCropoutFarmInstanceData
{
	GENERATED_BODY()

	/** Crop tag: needs work, gives nothing yet. */
	UPROPERTY(EditAnywhere, Category = Parameter)
	FName ReadyTag = TEXT("Ready");

	/** Crop tag: grown, gives its resource after the work. */
	UPROPERTY(EditAnywhere, Category = Parameter)
	FName HarvestTag = TEXT("Harvest");

	UPROPERTY()
	float Remaining = 0.f;

	UPROPERTY()
	bool bHarvest = false;
};

/** Advances a crop by one stage. A grown crop is picked up, so the villager carries it afterwards. */
USTRUCT(meta = (DisplayName = "Cropout Farm"))
struct FCropoutFarmTask : public FCropoutVillagerTaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FCropoutFarmInstanceData;

protected:
	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const override;
	virtual void ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
};

USTRUCT()
struct FCropoutConstructInstanceData
{
	GENERATED_BODY()

	/** Time between two construction steps. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.1", Units = "s"))
	float StepInterval = 1.f;

	/** Tag of an unfinished building. */
	UPROPERTY(EditAnywhere, Category = Parameter)
	FName BuildTag = TEXT("Build");

	/** Work added per step ("Invested Time" of BP_BuildingBase), divided by the building's difficulty. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0"))
	float WorkPerStep = 0.4f;

	UPROPERTY()
	float Remaining = 0.f;
};

/** Works on the building until it is finished (possibly by others). */
USTRUCT(meta = (DisplayName = "Cropout Construct"))
struct FCropoutConstructTask : public FCropoutVillagerTaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FCropoutConstructInstanceData;

protected:
	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const override;
	virtual void ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;

	void StartStep(FStateTreeExecutionContext& Context) const;
};

USTRUCT()
struct FCropoutDeliverInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0", Units = "s"))
	float Duration = 1.f;

	UPROPERTY()
	float Remaining = 0.f;
};

/** Puts the carried load down at the drop-off and adds it to the stock of the game mode. */
USTRUCT(meta = (DisplayName = "Cropout Deliver Resource"))
struct FCropoutDeliverTask : public FCropoutVillagerTaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FCropoutDeliverInstanceData;

protected:
	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const override;
	virtual void ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
};

USTRUCT()
struct FCropoutSpawnNiagaraInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = Parameter)
	TObjectPtr<UNiagaraSystem> System;
};

/** Plays a one-shot effect on the villager's avatar, if it has one. Never ends the state by itself. */
USTRUCT(meta = (DisplayName = "Cropout Spawn Niagara"))
struct FCropoutSpawnNiagaraTask : public FCropoutVillagerTaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FCropoutSpawnNiagaraInstanceData;

	FCropoutSpawnNiagaraTask();

protected:
	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual bool Link(FStateTreeLinker& Linker) override;
	virtual void GetDependencies(UE::MassBehavior::FStateTreeDependencyBuilder& Builder) const override;
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;

	TStateTreeExternalDataHandle<FMassActorFragment> ActorHandle;
};

USTRUCT()
struct FCropoutSetJobInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = Parameter)
	FName Job = TEXT("Idle");
};

/** Changes the villager's job, e.g. back to Idle when there is nothing left to do. */
USTRUCT(meta = (DisplayName = "Cropout Set Job"))
struct FCropoutSetJobTask : public FCropoutVillagerTaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FCropoutSetJobInstanceData;

protected:
	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
};
