#pragma once

// The world of the interactables: trees, stones, shrubs, crops, buildings and bridges as entities.
// Read CropoutInteractableTypes.h first.
//
// What this class owns:
//   ENTITIES     spawning, removing, saving and loading them (SpawnInteractable, GetInteractableRecords, ...)
//   GRID         spatial hash grids: "nearest stone" and "is anything here?" look at a few cells, not at 10,000 entities.
//                One grid per type and state, the same partition as the archetypes and chunks (type = const shared
//                fragment, state = tag). A filter (kinds, label) picks grids once per search; the entities found need no
//                test. UCropoutInteractableGridProcessor keeps the grids up to date, as the engine's obstacle grid does.
//   LOOKS        ACropoutInstancePoolActor, one instanced mesh per mesh asset
//   REGIONS      connected parts of the NavMesh (FCropoutNavRegions), to answer "can I walk there?" without a path search
//   CURSOR       a few invisible stand-in actors (ACropoutInteractableProxy) at the interactables next to the cursor: the
//                player Blueprint hovers and selects actors, and keeps doing so without knowing about entities
//   BRIDGES      the pieces of every bridge, built one after the other from the shore where it was placed
//
// Everything here runs on the game thread. Villager tasks call it from the StateTree processor, which is on the game thread
// in 5.9 (see CropoutVillagerTasks.h). The entity changes that Mass does not allow during processing (create, destroy, tags)
// are deferred by the entity manager.

#include "Mass/CropoutInstancePoolActor.h"
#include "Mass/CropoutInteractableTypes.h"
#include "Mass/CropoutNavigation.h"
#include "Mass/EntityHandle.h"
#include "MassArchetypeTypes.h"
#include "StructUtils/SharedStruct.h"
#include "MassSubsystemBase.h"
#include "CropoutWorldSubsystem.generated.h"

class ACropoutInteractableProxy;
class ARecastNavMesh;
class UMaterialInterface;
class UTextureRenderTarget2D;
struct FMassEntityManager;
struct FMassExecutionContext;

/** Everything a villager task needs to know about an interactable. */
struct FCropoutInteractableInfo
{
	FMassEntityHandle Entity;
	const UCropoutInteractableType* Type = nullptr;
	FVector Location = FVector::ZeroVector;
	float Yaw = 0.f;
	/** Half size of the footprint, world units. */
	FVector2D HalfSize = FVector2D::ZeroVector;
	bool bBridgeSegment = false;
	/** Bridges: direction from the shore where it was placed towards the other shore. */
	FVector BridgeDirection = FVector::ForwardVector;
};

/** Where a bridge goes and how far it is built. */
struct FCropoutBridge
{
	TArray<FTransform> Segments;
	TArray<int32> SegmentTypes;
	int32 Completed = 0;
	/** Footprint of the whole bridge, also of the parts not built yet. */
	FVector2D Center = FVector2D::ZeroVector;
	FVector2D Axis = FVector2D(1.0, 0.0);
	FVector2D HalfSize = FVector2D::ZeroVector;
	bool bAlive = false;
};

UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutWorldSubsystem : public UMassTickableSubsystemBase
{
	GENERATED_BODY()

public:
	// -----------------------------------------------------------------------------------------------------------------
	// Blueprint API
	// -----------------------------------------------------------------------------------------------------------------

	/** True if ActorClass is listed as an interactable type: spawn it with SpawnInteractable, not as an actor. */
	UFUNCTION(BlueprintPure, Category = "Cropout|Interactables")
	bool IsInteractableClass(TSubclassOf<AActor> ActorClass) const;

	/**
	 * Spawns an interactable entity of the type that stands for ActorClass. Returns false if there is no such type.
	 * @param bUnderConstruction  buildings placed by the player: start as a construction site
	 */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Interactables")
	bool SpawnInteractable(TSubclassOf<AActor> ActorClass, FTransform Transform, bool bUnderConstruction = false);

	/** Places a bridge along Path (segment centers from the shore where it was placed). Only the first piece is spawned. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Interactables")
	bool PlaceBridge(const TArray<FVector>& Path, TSubclassOf<AActor> EndClass, TSubclassOf<AActor> MiddleClass);

	/**
	 * False if a bridge along Path would cross another bridge (also one that is not built yet). Then the bridges in the way
	 * are shown as see-through previews until the next call or ClearBridgeGhosts.
	 */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Interactables")
	bool CheckBridgePlacement(const TArray<FVector>& Path, float HalfWidth = 150.f);

	UFUNCTION(BlueprintCallable, Category = "Cropout|Interactables")
	void ClearBridgeGhosts();

	/** False if an interactable or a bridge stands in the rectangle. Yaw in degrees. */
	UFUNCTION(BlueprintPure, Category = "Cropout|Interactables")
	bool IsAreaFree(FVector Center, FVector2D HalfSize, float Yaw = 0.f) const;

	/** IsAreaFree, but only interactables of these kinds count (bridges: with their whole path, also the parts not built). */
	UFUNCTION(BlueprintPure, Category = "Cropout|Interactables")
	bool IsAreaFreeOf(FVector Center, FVector2D HalfSize, float Yaw,
		UPARAM(meta = (Bitmask, BitmaskEnum = "/Script/CropoutSampleProject.ECropoutInteractableKindFlags")) int32 Kinds) const;

	/** Footprint of the interactable a cursor stand-in shows. False for other actors. */
	UFUNCTION(BlueprintPure, Category = "Cropout|Interactables")
	bool GetProxyFootprint(const AActor* Proxy, FVector& Center, FVector2D& HalfSize, float& Yaw) const;

	/** For saving. Bridge pieces are not in it: they are in GetBridgeRecords. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Interactables")
	TArray<FCropoutInteractableRecord> GetInteractableRecords() const;

	UFUNCTION(BlueprintCallable, Category = "Cropout|Interactables")
	TArray<FCropoutBridgeRecord> GetBridgeRecords() const;

	/** Removes everything and spawns the saved interactables and bridges. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Interactables")
	void LoadInteractables(const TArray<FCropoutInteractableRecord>& Interactables, const TArray<FCropoutBridgeRecord>& Bridges);

	UFUNCTION(BlueprintPure, Category = "Cropout|Interactables")
	int32 GetInteractableCount() const;

	// -----------------------------------------------------------------------------------------------------------------
	// C++ API for villagers and processors
	// -----------------------------------------------------------------------------------------------------------------

	/** Entity a cursor stand-in shows, or an invalid handle. */
	FMassEntityHandle GetProxyEntity(const AActor* Actor) const;

	bool GetInfo(FMassEntityHandle Entity, FCropoutInteractableInfo& OutInfo) const;

	/**
	 * Label as the old actor tags: a state ("Ready", "Harvest", "Build") or a label of the type ("Wood", "Farming").
	 * Reads the state the game thread set last, also when its tag is still waiting in the deferred commands.
	 */
	bool HasLabel(FMassEntityHandle Entity, FName Label) const;
	FName GetFirstLabel(FMassEntityHandle Entity) const;

	/** True if the entity is an interactable of one of Kinds: a test of its archetype's kind tag. */
	bool IsOfKind(FMassEntityHandle Entity, ECropoutInteractableKindFlags Kinds) const;

	/**
	 * Interactables of one of Kinds with Label (any, if None), nearest first, at most MaxResults. Searches only the grids of
	 * the matching types and states, in growing squares around Location: a near result costs a few grid cells.
	 */
	void FindNearest(const FVector& Location, ECropoutInteractableKindFlags Kinds, FName Label, int32 MaxResults, TArray<FMassEntityHandle>& OutEntities) const;

	/** Interactables of Kinds whose grid cells touch Box: may contain some that lie a little outside. */
	void FindInBox(const FBox& Box, ECropoutInteractableKindFlags Kinds, TArray<FMassEntityHandle>& OutEntities) const;

	/** Bounds of the mesh shown, in the space of the entity's transform. */
	bool GetMeshBounds(FMassEntityHandle Entity, FTransform& OutTransform, FBox& OutBounds) const;

	/** Grids that hold the interactables of Kinds with Label (any, if None). The filter for FindNearest and IsAreaFreeOf. */
	void GetGridKeys(ECropoutInteractableKindFlags Kinds, FName Label, TArray<int32>& OutKeys) const;

	/** Region of the NavMesh at Location (agent of the villagers), INDEX_NONE if off the NavMesh or not known yet. */
	int32 GetNavRegion(const FVector& Location) const;

	/** False only if both points are on the NavMesh and in different regions. Unknown counts as reachable. */
	bool AreConnected(const FVector& From, const FVector& To) const;

	/**
	 * Where a path of a villager at Location can begin: Location itself, or the nearest walkable ground if it stands in a hole
	 * of the NavMesh or on a scrap of it (see MinWalkableRegionArea). Returns false, and Location, if there is none within
	 * TrappedEscapeRadius. Costs one polygon lookup for a villager that is not trapped.
	 */
	bool FindWalkableStart(const FVector& Location, FVector& OutStart) const;

	/** Starts work: resources return CollectionTime, crops advance a stage. Returns false if there is nothing to do now. */
	bool BeginWork(FMassEntityHandle Entity, float& OutDuration);

	/** One load. False if used up. Removes the interactable when nothing is left. */
	bool TakeResource(FMassEntityHandle Entity, uint8& OutResource, int32& OutQuantity);

	/** Adds construction work. Returns the work still needed after it, 0 if finished (or not under construction). */
	float AddConstructionWork(FMassEntityHandle Entity, float Work);

	/** Called by the timer processor (game thread). */
	void OnTimerExpired(FMassEntityHandle Entity);

	/** Called by the construction processor (game thread) for every site with pending work. */
	void ApplyConstruction(FMassEntityHandle Entity, const UCropoutInteractableType& Type, FCropoutInteractableFragment& Data, const FTransform& Transform);

	const UCropoutInteractableType* GetType(int32 TypeIndex) const { return Types.IsValidIndex(TypeIndex) ? Types[TypeIndex] : nullptr; }

	//~ Grids, for UCropoutInteractableGridProcessor and its remover (game thread).
	static int32 GetGridKey(const int32 TypeIndex, const ECropoutInteractableState State)
	{
		return TypeIndex * static_cast<int32>(ECropoutInteractableState::Num) + static_cast<int32>(State);
	}
	FCropoutEntityGrid* GetGrid(const int32 GridKey) { return Grids.IsValidIndex(GridKey) ? Grids[GridKey].Get() : nullptr; }
	/** Footprint cover of an entity of the type: what the grids store. */
	FBox GetFootprintBox(int32 TypeIndex, const FTransform& Transform) const;

	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	/** An interactable to create as soon as Mass allows it. */
	struct FPendingSpawn
	{
		int32 TypeIndex = INDEX_NONE;
		FTransform Transform;
		float Progress = 0.f;
		float Amount = 0.f;
		int32 MeshIndex = 0;
		bool bUnderConstruction = false;
		int32 Bridge = INDEX_NONE;
		int32 BridgeSegment = INDEX_NONE;
	};

	struct FPendingGroundBlend
	{
		int32 TypeIndex = INDEX_NONE;
		FTransform Transform;
	};

	void RequestSpawn(const FPendingSpawn& Spawn);
	FMassEntityManager* GetEntityManager() const;
	int32 FindType(const UClass* ActorClass) const;
	/** The type of an interactable, from its shared fragment. Null for other entities. */
	const FCropoutInteractableTypeFragment* GetTypeFragment(FMassEntityHandle Entity) const;
	/** Runs Function for every interactable, chunk by chunk, with the chunk's type. Not while Mass processes. */
	void ForEachInteractableChunk(TFunctionRef<void(FMassExecutionContext&, const FCropoutInteractableTypeFragment&)> Function) const;

	FMassEntityHandle CreateInteractable(int32 TypeIndex, const FTransform& Transform, float Progress, float Amount, int32 MeshIndex, bool bUnderConstruction);
	void DestroyInteractable(FMassEntityHandle Entity);

	/** Sets the state now, and its tag through the deferred commands if Mass is processing; the grid processor refiles it. */
	void SetState(FMassEntityHandle Entity, FCropoutInteractableFragment& Data, ECropoutInteractableState State);
	void ShowMesh(const UCropoutInteractableType& Type, FCropoutInteractableFragment& Data, const FTransform& Transform, int32 MeshIndex);
	FVector2D GetHalfSize(int32 TypeIndex, const FTransform& Transform) const;
	void SpawnNextBridgeSegment(int32 BridgeIndex, float Progress);
	void AttachToBridge(FMassEntityHandle Entity, int32 BridgeIndex, int32 Segment);
	void UpdateBridgeFootprint(FCropoutBridge& Bridge) const;
	void FlushGroundBlend();
	void CompleteConstruction(FMassEntityHandle Entity, const UCropoutInteractableType& Type, FCropoutInteractableFragment& Data, const FTransform& Transform);
	void UpdateCursorProxies();
	void UpdateNavRegions(float DeltaTime);
	const ARecastNavMesh* GetNavMesh() const;
	void RemoveAll();

	UPROPERTY(Transient)
	TArray<TObjectPtr<UCropoutInteractableType>> Types;

	TMap<TObjectKey<UClass>, int32> TypeByClass;
	TArray<TObjectPtr<UClass>> TypeClasses;
	/** Per type: footprint half size of an unscaled instance. */
	TArray<FVector2D> TypeHalfSizes;
	/** Per type: its FCropoutInteractableTypeFragment, the shared value its entities are created with. */
	TArray<FConstSharedStruct> TypeFragments;

	/** Per kind (ECropoutInteractableKind): the archetype, with the kind's tag. */
	TArray<FMassArchetypeHandle> KindArchetypes;

	/** Per GetGridKey(type, state). */
	TArray<TUniquePtr<FCropoutEntityGrid>> Grids;

	/** Saving was asked for while Mass processed (a building was finished): done in Tick. */
	bool bSaveRequested = false;

	UPROPERTY(Transient)
	TObjectPtr<ACropoutInstancePoolActor> Pool;

	UPROPERTY(Transient)
	TArray<TObjectPtr<ACropoutInteractableProxy>> Proxies;

	UPROPERTY(Transient)
	TObjectPtr<UStaticMesh> NavBlockerMesh;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> GroundBlendMaterial;

	UPROPERTY(Transient)
	TObjectPtr<UTextureRenderTarget2D> GroundBlendTarget;

	TArray<FPendingSpawn> PendingSpawns;
	TArray<FPendingGroundBlend> PendingGroundBlend;

	TArray<FCropoutBridge> Bridges;
	TArray<FCropoutInstanceRef> GhostInstances;
	TArray<int32> GhostBridges;

	FCropoutNavRegions NavRegions;
	uint64 SeenNavUpdateCount = 0;
	float NavQuietTime = 0.f;

	float GridCellSize = 1000.f;
};
