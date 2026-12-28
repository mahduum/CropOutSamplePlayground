#pragma once

// START HERE - how the villagers work as Mass entities
//
// Before the conversion a villager was an actor (BP_Villager) with a character movement component, an AI controller and
// a Behavior Tree. Now a villager is an ENTITY: just an id. Everything about it is split in three:
//
//   DATA       fragments - plain structs, defined in this file and by the engine (transform, velocity, path, ...)
//   BEHAVIOUR  processors - run every frame over all entities that have certain fragments, and a StateTree for decisions
//   LOOKS      far away an instance of a static mesh, near the cursor an avatar actor. Both only copy what the entity does,
//              and Mass may swap them at any time
//
// Entities with the same set of fragments and tags form an ARCHETYPE. Mass stores an archetype in fixed-size memory
// CHUNKS, where all values of one fragment lie next to each other. Processors walk through these arrays instead of
// jumping from actor to actor, which is what makes large numbers cheap.
//
// Kinds of data, and the example in this file:
//   FMassFragment             one value per entity                       FCropoutVillagerFragment
//   FMassTag                  no data, only marks entities for queries   FCropoutVillagerTag
//   FMassConstSharedFragment  one read-only value for many entities      FCropoutVillagerParameters
//
// Life of a villager:
//   1. CropoutVillagerTrait          describes which data a villager consists of (used by the asset DA_VillagerEntityConfig)
//   2. CropoutVillagerSubsystem      spawns the entity; also the API for Blueprints (orders, saving)
//   3. CropoutVillagerTasks          what it decides and does (nodes of the StateTree asset ST_VillagerMass)
//   4. CropoutVillagerProcessors     hunger, and copying the entity to its avatar
//   5. CropoutVillagerVisualization  decides when a villager is an avatar and when an instance
//   6. CropoutVillagerAvatar         the actor you see up close, animated by UAF
//   7. CropoutInstancedAnimation     the instances, animated by textures (AnimToTexture); also sounds and effects of all
// CropoutBlueprintBridge calls the gameplay that is still in Blueprint; CropoutMassSettings holds the project settings.
// Reading the files in this order works well.
//
// One frame, in the order of the processor groups (engine processors in brackets):
//   [LOD collector] > [LOD] > StateTree, hunger > [path follow] > [steering] > [apply forces] > [movement, orientation]
//   > [height] > avatar sync. Avatars are created and removed somewhere after [LOD]; the instances follow after that.

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Mass/EntityElementTypes.h"
#include "Mass/EntityHandle.h"
#include "NativeGameplayTags.h"
#include "CropoutMassTypes.generated.h"

DECLARE_LOG_CATEGORY_EXTERN(LogCropoutMass, Log, All);

namespace CropoutTags
{
	/** StateTree event: the villager got a new job or target, select a state again from the root. */
	CROPOUTSAMPLEPROJECT_API UE_DECLARE_GAMEPLAY_TAG_EXTERN(Villager_JobChanged);
}

//~ Why one fragment remembers the targets instead of the StateTree: a tree can only pass values to later tasks of the same
//~ state and to child states. The work target has to survive longer (walk, gather, walk again), so it is entity data.
/** Which remembered actor of a villager a StateTree task reads or writes. */
UENUM()
enum class ECropoutVillagerTarget : uint8
{
	/** Resource, crop or building being worked on. */
	Work,
	/** Building that receives carried resources. */
	DropOff
};

/** One-shot actions the avatar plays. */
UENUM(BlueprintType)
enum class ECropoutVillagerAction : uint8
{
	None,
	Work,
	Deliver
};

/**
 * Something a villager works at or delivers to: an interactable ENTITY (trees, crops, buildings, bridge pieces) or an
 * ACTOR (the town center, which is still an actor).
 *
 * Neither reference keeps its target alive, and both notice when it is gone: the weak pointer becomes null when the actor
 * is destroyed, and an entity handle carries a serial number, so a removed tree is never mistaken for a new entity that
 * reuses its index. Ask UCropoutWorldSubsystem whether an entity still exists before using it.
 */
USTRUCT()
struct FCropoutTargetRef
{
	GENERATED_BODY()

	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	FMassEntityHandle Entity;

	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	TWeakObjectPtr<AActor> Actor;

	static FCropoutTargetRef FromEntity(const FMassEntityHandle InEntity) { FCropoutTargetRef Ref; Ref.Entity = InEntity; return Ref; }
	static FCropoutTargetRef FromActor(AActor* InActor) { FCropoutTargetRef Ref; Ref.Actor = InActor; return Ref; }

	bool IsEntity() const { return Entity.IsSet(); }
	AActor* GetActor() const { return Actor.Get(); }
	void Reset() { *this = FCropoutTargetRef(); }
	bool operator==(const FCropoutTargetRef& Other) const { return Entity == Other.Entity && Actor == Other.Actor; }
};

/**
 * Marks an entity as a villager. A tag has no members and costs no memory per entity: it is part of the archetype, so
 * "all entities with this tag" is answered per chunk, without looking at single entities.
 */
USTRUCT()
struct FCropoutVillagerTag : public FMassTag
{
	GENERATED_BODY()
};

/**
 * Simulation state of one villager: what used to be variables of BP_Villager and keys of its Blackboard.
 * Position and speed are not here, the engine has fragments for them (FTransformFragment, FMassVelocityFragment).
 */
USTRUCT()
struct FCropoutVillagerFragment : public FMassFragment
{
	GENERATED_BODY()

	/** Row of the job table (Idle, Food, Wood, ...). */
	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	FName Job;

	/**
	 * What the player sent the villager to. The villager comes back to it after every delivery, until it is used up or finished
	 * or the player gives another order.
	 */
	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	FCropoutTargetRef CommandTarget;

	/** It has taken something from CommandTarget at least once. See UCropoutMassSettings::bLeaveBusyTargetAfterFirstTrip. */
	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	bool bCommandTripDone = false;

	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	FCropoutTargetRef WorkTarget;

	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	FCropoutTargetRef DropOffTarget;

	//~ E_ResourceType is a Blueprint enum, which C++ cannot name. Its values are stored as plain numbers.
	/** E_ResourceType value. Only meaningful while CarriedQuantity > 0. */
	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	uint8 CarriedResource = 0;

	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	int32 CarriedQuantity = 0;

	/** Seconds. Counted down by UCropoutVillagerHungerProcessor. */
	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	float TimeToNextMeal = 0.f;

	const FCropoutTargetRef& GetTarget(const ECropoutVillagerTarget Slot) const
	{
		return Slot == ECropoutVillagerTarget::Work ? WorkTarget : DropOffTarget;
	}

	void SetTarget(const ECropoutVillagerTarget Slot, const FCropoutTargetRef& Target)
	{
		(Slot == ECropoutVillagerTarget::Work ? WorkTarget : DropOffTarget) = Target;
	}

	void SetCommand(const FCropoutTargetRef& Target)
	{
		CommandTarget = Target;
		bCommandTripDone = false;
	}

	/** Call when something was taken from the work target. */
	void NoteTripDone()
	{
		bCommandTripDone |= WorkTarget == CommandTarget;
	}

	void ClearCarried()
	{
		CarriedResource = 0;
		CarriedQuantity = 0;
	}
};

/**
 * What the avatar has to show. Written by the simulation, read by the avatar sync processor.
 * The simulation never calls the avatar: there may be none right now. It only writes its state here, and whichever
 * avatar shows the villager later picks that state up.
 */
USTRUCT()
struct FCropoutVillagerVisualFragment : public FMassFragment
{
	GENERATED_BODY()

	/** Stable per-villager seed for hair and colour variation. */
	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	int32 AppearanceSeed = 0;

	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	ECropoutVillagerAction Action = ECropoutVillagerAction::None;

	/**
	 * Incremented for every new action. The avatar compares it with the last number it has seen, which turns "state"
	 * into "something happened": the same action can be played twice in a row (Action alone would not change).
	 */
	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	int32 ActionSerial = 0;

	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	float ActionDuration = 0.f;

	void SetAction(const ECropoutVillagerAction InAction, const float InDuration = 0.f)
	{
		// Stopping when nothing runs is not a change. Tasks may call this on every exit without causing events.
		if (Action == InAction && InAction == ECropoutVillagerAction::None)
		{
			return;
		}
		Action = InAction;
		ActionDuration = InDuration;
		++ActionSerial;
	}
};

/**
 * Designer settings shared by all villagers of one entity config. Edited on the Cropout Villager trait.
 * A const shared fragment exists once in memory, however many villagers use it, and cannot be changed by them. All
 * entities of a chunk have the same one, so processors read it once per chunk and not once per villager.
 */
USTRUCT()
struct FCropoutVillagerParameters : public FMassConstSharedFragment
{
	GENERATED_BODY()

	/** Job of a newly spawned villager. */
	UPROPERTY(EditAnywhere, Category = "Cropout|Job")
	FName DefaultJob = TEXT("Idle");

	/** Seconds between two meals. 0 disables hunger. */
	UPROPERTY(EditAnywhere, Category = "Cropout|Hunger", meta = (ClampMin = "0", Units = "s"))
	float EatInterval = 24.f;

	/** Amount removed from the stock per meal. */
	UPROPERTY(EditAnywhere, Category = "Cropout|Hunger", meta = (ClampMin = "0"))
	int32 FoodPerMeal = 3;

	/** Index in E_ResourceType of the resource that is eaten (0 = none, 1 = Food). */
	UPROPERTY(EditAnywhere, Category = "Cropout|Hunger")
	uint8 FoodResource = 1;

	/**
	 * Villagers this close to the player's cursor always get an avatar, whatever their level of detail: only an actor can be
	 * selected with the mouse. Keep it larger than the cursor's collision sphere (120 cm), or an avatar appears too late
	 * to be hovered. Every villager inside costs an actor. 0 disables it.
	 */
	UPROPERTY(EditAnywhere, Category = "Cropout|Interaction", meta = (ClampMin = "0", Units = "cm"))
	float InteractionRadius = 300.f;

	/** Size used for NavMesh queries. Match the agent in Project Settings > Navigation System (Main: 50 x 144). */
	UPROPERTY(EditAnywhere, Category = "Cropout|Navigation", meta = (ClampMin = "1", Units = "cm"))
	float AgentRadius = 50.f;

	UPROPERTY(EditAnywhere, Category = "Cropout|Navigation", meta = (ClampMin = "1", Units = "cm"))
	float AgentHeight = 144.f;
};
