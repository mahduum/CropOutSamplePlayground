#pragma once

// Trees, stones, shrubs, crops, buildings and bridge pieces as entities ("interactables").
//
// Before this stage every one of them was an actor with a static mesh component, a box, timelines and Blueprint logic. With
// 5,000 to 10,000 of them that is the largest cost of the game, although almost all of them only stand there. Now:
//
//   TYPE        UCropoutInteractableType, a data asset per type (DA_Tree, DA_House, ...): meshes, amounts, times. Designers
//               edit these. Each names the Blueprint class it stands for, which stays the type's identity in the build menu
//               (DT_Buidables), in saves and as the preview while placing.
//   ARCHETYPE   what an entity is, is its composition, so queries and grids select it without looking at single entities:
//                 - the type is a const shared fragment (FCropoutInteractableTypeFragment): entities of one type share
//                   chunks, a processor reads the type once per chunk
//                 - the kind is a tag (FCropoutResourceTag, FCropoutCropTag, FCropoutBuildingTag, FCropoutBridgeSegmentTag)
//                 - the state is a tag (FCropoutReadyTag, FCropoutHarvestTag, FCropoutUnderConstructionTag)
//   STATE       entity fragments below: progress, amount, timers. Changed by processors and villager tasks.
//   WORLD       UCropoutWorldSubsystem: spatial grids for "nearest tree", one per type and state and filled by
//               UCropoutInteractableGridProcessor, the meshes, bridges and save records. See CropoutWorldSubsystem.h.
//
// LOOKS. All interactables that use the same mesh are instances of ONE instanced static mesh component: one draw call per
// mesh and material, whatever the number. The same instance blocks the NavMesh and answers traces, as the actor's mesh did.
// Interactables do not move, so nothing has to be updated per frame: an instance only changes when a crop grows or a
// building advances a stage. (The engine's Mass visualization was not used for them: its instances have no collision and do
// not affect the NavMesh, and it computes a level of detail for every entity in every frame. See Stage4-Plan.md.)

#include "Engine/DataAsset.h"
#include "HierarchicalHashGrid2D.h"
#include "Mass/EntityHandle.h"
#include "MassEntityTypes.h"
#include "Templates/SubclassOf.h"
#include "CropoutInteractableTypes.generated.h"

class UNiagaraSystem;
class UStaticMesh;

/** What an interactable does. Decides which logic applies to it. */
UENUM(BlueprintType)
enum class ECropoutInteractableKind : uint8
{
	/** Tree, stone, shrub: worked on, gives loads until it is used up. */
	Resource,
	/** Field: worked on to advance a stage, gives a load when grown, then starts again. */
	Crop,
	/** House, monument: built in stages by villagers. */
	Building,
	/** One piece of a bridge. Built like a building, one piece after the other from the shore. */
	BridgeSegment
};

/** A set of kinds, for filters (villager searches, bridge placement). */
UENUM(BlueprintType, meta = (Bitflags, UseEnumValuesAsMaskValuesInEditor = "true"))
enum class ECropoutInteractableKindFlags : uint8
{
	None = 0 UMETA(Hidden),
	Resource = 1 << 0,
	Crop = 1 << 1,
	Building = 1 << 2,
	BridgeSegment = 1 << 3,
	All = Resource | Crop | Building | BridgeSegment UMETA(Hidden)
};
ENUM_CLASS_FLAGS(ECropoutInteractableKindFlags);

inline ECropoutInteractableKindFlags ToKindFlag(const ECropoutInteractableKind Kind)
{
	return static_cast<ECropoutInteractableKindFlags>(1 << static_cast<uint8>(Kind));
}

/**
 * State of an interactable that villagers look for. Each is a tag, so it is part of the archetype; Idle has none.
 * The labels "Ready", "Harvest" and "Build" of the old actors name these states.
 */
enum class ECropoutInteractableState : uint8
{
	Idle,
	/** Crop that needs work to grow. */
	Ready,
	/** Crop that is grown. */
	Harvest,
	/** Building or bridge piece that villagers build. */
	UnderConstruction,
	Num
};

/**
 * Everything about one kind of interactable that does not change while playing. One asset per Blueprint class of the old
 * actors. Listed in Project Settings > Game > Cropout Mass > Interactable Types.
 */
UCLASS(BlueprintType)
class CROPOUTSAMPLEPROJECT_API UCropoutInteractableType : public UPrimaryDataAsset
{
	GENERATED_BODY()

public:
	/** The Blueprint class this type stands for: build menu entries, saves and the placement preview name this class. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Identity")
	TSoftClassPtr<AActor> ActorClass;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Identity")
	ECropoutInteractableKind Kind = ECropoutInteractableKind::Resource;

	/**
	 * Labels villagers look for, like the actor tags before: the resource ("Wood"), "Farming", "Build". The first one is the
	 * job a villager gets when the player sends it here. Crops and buildings add and remove "Ready", "Harvest" and "Build"
	 * themselves.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Identity")
	TArray<FName> Labels;

	/**
	 * Resources: variants, one is picked (see bRandomMesh). Crops: one mesh per growth stage, the last one is ready to harvest.
	 * Buildings and bridge pieces: one mesh per construction stage, the last one is the finished building.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Looks")
	TArray<TObjectPtr<UStaticMesh>> Meshes;

	/** Pick one of Meshes at random when spawned (resources). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Looks")
	bool bRandomMesh = false;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Looks")
	bool bCastShadow = true;

	/** Clear grass and paint dirt under it (the ground blend render target). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Looks")
	bool bGroundBlend = true;

	/** Size of the painted spot relative to the interactable ("Outline Draw" of BP_Interactable). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Looks", meta = (EditCondition = "bGroundBlend", ClampMin = "0"))
	float GroundBlendScale = 1.f;

	/**
	 * Added to the footprint, in grid steps of 100 cm. The footprint is the square used for placement checks and the cursor,
	 * computed from the mesh like the Box of BP_Interactable ("BoundGap").
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Collision")
	float FootprintGap = 0.f;

	/** A box around the building where the NavMesh is removed, so villagers keep a distance (the "Nav Blocker"). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Collision")
	bool bHasNavBlocker = false;

	/** Relative to the entity, unscaled. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Collision", meta = (EditCondition = "bHasNavBlocker"))
	FVector NavBlockerCenter = FVector::ZeroVector;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Collision", meta = (EditCondition = "bHasNavBlocker"))
	FVector NavBlockerExtent = FVector(100.0);

	/** E_ResourceType value given to villagers (0 = none). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resource")
	uint8 ResourceType = 0;

	/** Total that can be taken. -1: never used up. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resource")
	float ResourceAmount = 100.f;

	/** Taken per load. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resource", meta = (ClampMin = "0"))
	int32 CollectionValue = 10;

	/** Seconds of work per load (resources) or per growth step (crops). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resource", meta = (ClampMin = "0", Units = "s"))
	float CollectionTime = 3.f;

	/** Crops: seconds a stage needs to grow before it can be worked on again. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Crop", meta = (ClampMin = "0", Units = "s"))
	float CooldownTime = 3.f;

	/** Buildings: placed by the player, it starts as a construction site. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Building")
	bool bRequiresBuild = false;

	/** Work is divided by this. 2 takes twice as long. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Building", meta = (ClampMin = "0.01"))
	float BuildDifficulty = 1.f;

	/** Villagers that move in when it is finished (houses). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Building", meta = (ClampMin = "0"))
	int32 VillagersOnComplete = 0;

	/** Finishing it wins the game (monument). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Building")
	bool bWinOnComplete = false;

	/**
	 * Bridge pieces: turn of the mesh (degrees, around Z) relative to the bridge direction, at the shore where the bridge was
	 * placed and at the far shore. The bridge meshes are walked along their Y axis, so 90 or 270 lays the walkway along the
	 * bridge (BPC_BridgeSpawn: middle pieces 90, far end 270). Any other value turns the rails across the way and villagers
	 * cannot walk over the finished pieces to build the next one.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Bridge", meta = (EditCondition = "Kind == ECropoutInteractableKind::BridgeSegment", Units = "deg"))
	float BridgeNearYaw = 90.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Bridge", meta = (EditCondition = "Kind == ECropoutInteractableKind::BridgeSegment", Units = "deg"))
	float BridgeFarYaw = 270.f;

	/** Played where it stands when it is used up. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Effects")
	TObjectPtr<UNiagaraSystem> DepletedEffect;

	/** Index of the last mesh: the finished stage of crops and buildings. */
	int32 GetLastStage() const { return FMath::Max(0, Meshes.Num() - 1); }

	bool IsConstructible() const { return Kind == ECropoutInteractableKind::Building || Kind == ECropoutInteractableKind::BridgeSegment; }
};

/** Marks every interactable entity. */
USTRUCT()
struct FCropoutInteractableTag : public FMassTag
{
	GENERATED_BODY()
};

//~ Kind tags: one per ECropoutInteractableKind, set at creation. Processors select a kind by tag.
USTRUCT()
struct FCropoutResourceTag : public FMassTag
{
	GENERATED_BODY()
};

USTRUCT()
struct FCropoutCropTag : public FMassTag
{
	GENERATED_BODY()
};

USTRUCT()
struct FCropoutBuildingTag : public FMassTag
{
	GENERATED_BODY()
};

USTRUCT()
struct FCropoutBridgeSegmentTag : public FMassTag
{
	GENERATED_BODY()
};

//~ State tags (ECropoutInteractableState). FCropoutUnderConstructionTag is below.
USTRUCT()
struct FCropoutReadyTag : public FMassTag
{
	GENERATED_BODY()
};

USTRUCT()
struct FCropoutHarvestTag : public FMassTag
{
	GENERATED_BODY()
};

/**
 * The type of an interactable, shared by all entities of the type. Being a const shared fragment, it puts each type in its
 * own chunks: processors read it per chunk (FMassExecutionContext::GetConstSharedFragment), never per entity.
 */
USTRUCT()
struct FCropoutInteractableTypeFragment : public FMassConstSharedFragment
{
	GENERATED_BODY()

	UPROPERTY()
	TObjectPtr<const UCropoutInteractableType> Type;

	/** Index in UCropoutWorldSubsystem's table of types: picks the type's spatial grids. */
	UPROPERTY()
	int32 TypeIndex = INDEX_NONE;
};

/** What a spatial grid stores: the entity, and where it stands, so a search measures distances without visiting entities. */
struct FCropoutGridItem
{
	FMassEntityHandle Entity;
	FVector2f Location = FVector2f::ZeroVector;

	bool operator==(const FCropoutGridItem& Other) const { return Entity == Other.Entity; }
};

/** Spatial grid of interactables. Two levels: cells of GridCellSize and four times that. */
using FCropoutEntityGrid = THierarchicalHashGrid2D<2, 4, FCropoutGridItem>;

/**
 * Where the entity is in the spatial grids. Written by UCropoutInteractableGridProcessor only, read by the remover when the
 * entity is destroyed. The pattern of the engine's obstacle grid (FMassNavigationObstacleGridCellLocationFragment).
 */
USTRUCT()
struct FCropoutGridCellFragment : public FMassFragment
{
	GENERATED_BODY()

	FCropoutEntityGrid::FCellLocation Cell;

	/** Grid the entity is in (UCropoutWorldSubsystem::GetGridKey), INDEX_NONE for none. */
	int32 GridKey = INDEX_NONE;
};

/** In the grid of its current type and state. Removed when the state changes, so the grid processor files it again. */
USTRUCT()
struct FCropoutInGridTag : public FMassTag
{
	GENERATED_BODY()
};

/** A timer is running (crop growth). Only these entities are visited by the timer processor. */
USTRUCT()
struct FCropoutTimerActiveTag : public FMassTag
{
	GENERATED_BODY()
};

/**
 * Simulation state of one interactable. Only changed on the game thread (villager tasks, construction), except Timer which
 * the timer processor counts down.
 */
USTRUCT()
struct FCropoutInteractableFragment : public FMassFragment
{
	GENERATED_BODY()

	/** Removed this frame: processors that still see it before it is destroyed skip it. */
	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	bool bRemoved = false;

	/**
	 * ECropoutInteractableState. The state tag says the same for archetype queries, but tags change when deferred commands
	 * run: this copy is right at once, so two villagers in one frame cannot both start work on the same crop.
	 */
	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	uint8 State = 0;

	/** Crops: growth stage. Buildings: construction progress, the integer part is the stage shown. */
	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	float Progress = 0.f;

	/** What is left to take. -1: never used up. */
	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	float Amount = 0.f;

	/** Construction work done by villagers since the construction processor last ran. */
	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	float PendingWork = 0.f;

	/** Index in the type's Meshes of the mesh shown. */
	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	int32 MeshIndex = 0;

	/** Bridge this piece belongs to (UCropoutWorldSubsystem's bridges), INDEX_NONE for others. */
	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	int32 Bridge = INDEX_NONE;

	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	int32 BridgeSegment = INDEX_NONE;

	//~ Instances in ACropoutInstancePoolActor (component index and instance id), INDEX_NONE for none.
	int32 MeshComponent = INDEX_NONE;
	int32 MeshInstanceId = INDEX_NONE;
	int32 BlockerComponent = INDEX_NONE;
	int32 BlockerInstanceId = INDEX_NONE;

	ECropoutInteractableState GetState() const { return static_cast<ECropoutInteractableState>(State); }
};

/** Villagers work on it: it changes stage through UCropoutConstructionProcessor. */
USTRUCT()
struct FCropoutUnderConstructionTag : public FMassTag
{
	GENERATED_BODY()
};

/** Counted down by UCropoutInteractableTimerProcessor while FCropoutTimerActiveTag is present. */
USTRUCT()
struct FCropoutTimerFragment : public FMassFragment
{
	GENERATED_BODY()

	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	float Remaining = 0.f;
};

/** What is saved about an interactable. */
USTRUCT(BlueprintType)
struct FCropoutInteractableRecord
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadWrite, EditAnywhere, SaveGame, Category = "Cropout|Interactable")
	TSoftClassPtr<AActor> ActorClass;

	UPROPERTY(BlueprintReadWrite, EditAnywhere, SaveGame, Category = "Cropout|Interactable")
	FTransform Transform;

	UPROPERTY(BlueprintReadWrite, EditAnywhere, SaveGame, Category = "Cropout|Interactable")
	float Progress = 0.f;

	UPROPERTY(BlueprintReadWrite, EditAnywhere, SaveGame, Category = "Cropout|Interactable")
	float Amount = 0.f;

	/** Mesh shown (resources: the variant). */
	UPROPERTY(BlueprintReadWrite, EditAnywhere, SaveGame, Category = "Cropout|Interactable")
	int32 Mesh = 0;

	UPROPERTY(BlueprintReadWrite, EditAnywhere, SaveGame, Category = "Cropout|Interactable")
	bool bUnderConstruction = false;
};

/** What is saved about a bridge: where its pieces go and how far it is built. */
USTRUCT(BlueprintType)
struct FCropoutBridgeRecord
{
	GENERATED_BODY()

	/** Every piece, in the order of construction: the first stands on the shore where it was placed. */
	UPROPERTY(BlueprintReadWrite, EditAnywhere, SaveGame, Category = "Cropout|Bridge")
	TArray<FTransform> Segments;

	/** Type of each piece (end pieces on the shores, middle pieces between), same order as Segments. */
	UPROPERTY(BlueprintReadWrite, EditAnywhere, SaveGame, Category = "Cropout|Bridge")
	TArray<TSoftClassPtr<AActor>> SegmentClasses;

	/** Pieces that are finished. */
	UPROPERTY(BlueprintReadWrite, EditAnywhere, SaveGame, Category = "Cropout|Bridge")
	int32 CompletedSegments = 0;

	/** Progress of the piece under construction. */
	UPROPERTY(BlueprintReadWrite, EditAnywhere, SaveGame, Category = "Cropout|Bridge")
	float CurrentProgress = 0.f;
};
