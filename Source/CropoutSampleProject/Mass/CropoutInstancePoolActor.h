#pragma once

// The looks of all interactable entities: one instanced static mesh component per mesh.
//
// 10,000 trees of two kinds are two components and, per material, two draw calls, instead of 10,000 actors. An instance is
// identified by a stable id (FPrimitiveInstanceId): instance INDICES change when another instance is removed, ids do not.
//
// The components have collision and affect the NavMesh like the meshes of the old actors: villagers walk around a tree,
// traces of the player and of the bridge planner hit it. Adding or removing an instance updates the NavMesh only where it
// stood.

#include "GameFramework/Actor.h"
#include "InstanceDataSceneProxy.h"
#include "CropoutInstancePoolActor.generated.h"

class UInstancedStaticMeshComponent;
class UMaterialInterface;
class UStaticMesh;

/** One instance in the pool actor. */
struct FCropoutInstanceRef
{
	/** Index of the component in the pool actor. INDEX_NONE: no instance (e.g. an invisible stage). */
	int32 Component = INDEX_NONE;
	FPrimitiveInstanceId Id;

	bool IsValid() const { return Component != INDEX_NONE; }
};

/** How the instances of a pool behave. */
UENUM()
enum class ECropoutPoolKind : uint8
{
	/** Visible, collision, NavMesh. */
	Solid,
	/** Hidden, no traces, NavMesh only: keeps villagers away from buildings. */
	NavBlocker,
	/** Visible, see-through (dithered), nothing else: previews of bridges while placing. */
	Ghost
};

/**
 * Spawned once per world by UCropoutWorldSubsystem. Not placed in levels and not saved: the subsystem fills it from the
 * entities.
 */
UCLASS(NotPlaceable, Transient)
class CROPOUTSAMPLEPROJECT_API ACropoutInstancePoolActor : public AActor
{
	GENERATED_BODY()

public:
	ACropoutInstancePoolActor();

	FCropoutInstanceRef Add(UStaticMesh* Mesh, const FTransform& Transform, ECropoutPoolKind Kind = ECropoutPoolKind::Solid, bool bCastShadow = true);
	void Remove(FCropoutInstanceRef& Ref);

	/** Removes every instance of every pool of this kind. */
	void Clear(ECropoutPoolKind Kind);

	/** Dither strength of the ghosts (material parameter DitherAlpha). */
	UPROPERTY(EditAnywhere, Category = "Cropout")
	float GhostDitherAlpha = 0.3f;

private:
	UInstancedStaticMeshComponent* FindOrAddComponent(UStaticMesh* Mesh, ECropoutPoolKind Kind, bool bCastShadow);

	struct FPoolKey
	{
		TObjectKey<UStaticMesh> Mesh;
		ECropoutPoolKind Kind = ECropoutPoolKind::Solid;
		bool bCastShadow = true;

		bool operator==(const FPoolKey& Other) const { return Mesh == Other.Mesh && Kind == Other.Kind && bCastShadow == Other.bCastShadow; }
		friend uint32 GetTypeHash(const FPoolKey& Key) { return HashCombine(GetTypeHash(Key.Mesh), (static_cast<uint32>(Key.Kind) << 1) | static_cast<uint32>(Key.bCastShadow)); }
	};

	TMap<FPoolKey, int32> ComponentByKey;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UInstancedStaticMeshComponent>> Components;

	TArray<ECropoutPoolKind> ComponentKinds;
};
