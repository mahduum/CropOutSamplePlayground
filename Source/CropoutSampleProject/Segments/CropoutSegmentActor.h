#pragma once

#include "GameFramework/Actor.h"
#include "Segments/CropoutSegmentLayout.h"
#include "CropoutSegmentActor.generated.h"

class UBoxComponent;
class UCropoutSegmentData;
class UDirectionalLightComponent;
class UPostProcessComponent;
class UInstancedStaticMeshComponent;
class UMaterialInterface;
class UPointLightComponent;
class UStaticMesh;
class UStaticMeshComponent;

/**
 * Shows the tunnels: one instanced mesh component per mesh, floor and look (real or hologram), so that a floor can be shown alone. Below ground nothing
 * is visible in the normal view except through the holes at the entrances. Spawned by UCropoutSegmentSubsystem.
 */
UCLASS(NotBlueprintable, Transient)
class CROPOUTSAMPLEPROJECT_API ACropoutSegmentActor : public AActor
{
	GENERATED_BODY()

public:
	ACropoutSegmentActor();

	void SetData(const UCropoutSegmentData& Data);

	/** Shows a cell as it is now. bKnown: the player may see it. */
	void Refresh(const FCropoutSegmentNetwork& Network, int32 Cell, bool bKnown);

	/** GroundFloor: the surface. Otherwise the floor to look at, without ceilings. */
	void SetViewFloor(int32 Floor);

	/** On the surface: whether the tunnels are there to be seen through the holes in the ground. Not in the pictures of an attack. */
	void SetSeenThroughHoles(bool bSeen);

private:
	struct FKey
	{
		FName Piece;
		int32 Floor = 0;
		bool bHologram = false;
		friend bool operator==(const FKey& A, const FKey& B) { return A.Piece == B.Piece && A.Floor == B.Floor && A.bHologram == B.bHologram; }
		friend uint32 GetTypeHash(const FKey& Key) { return HashCombineFast(GetTypeHash(Key.Piece), HashCombineFast(::GetTypeHash(Key.Floor), ::GetTypeHash(Key.bHologram))); }
	};
	struct FPool
	{
		TWeakObjectPtr<UInstancedStaticMeshComponent> Component;
		ECropoutPieceLayer Layer = ECropoutPieceLayer::Room;
		int32 Floor = 0;
		bool bHologram = false;
	};
	struct FInstance
	{
		int32 Pool = INDEX_NONE;
		FPrimitiveInstanceId Id;
	};

	int32 FindOrAddPool(const FCropoutSegmentPiece& Piece, int32 Floor);
	bool IsShown(const FPool& Pool) const;
	void UpdatePools();

	UPROPERTY(VisibleAnywhere, Category = "Tunnels")
	TObjectPtr<UStaticMeshComponent> Backdrop;

	/** Without shadows: whatever lies above is not drawn, and must not darken it. */
	UPROPERTY(VisibleAnywhere, Category = "Tunnels")
	TObjectPtr<UDirectionalLightComponent> Light;

	/** Fixed exposure: the camera would otherwise brighten the picture until the dark around the tunnels is gray. */
	UPROPERTY(VisibleAnywhere, Category = "Tunnels")
	TObjectPtr<UPostProcessComponent> Picture;

	UPROPERTY(Transient)
	TMap<FName, TObjectPtr<UStaticMesh>> Meshes;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> HologramMaterial;

	TMap<FKey, int32> PoolIndices;
	TArray<FPool> Pools;
	/** What shows each cell. */
	TArray<TArray<FInstance>> Instances;
	int32 ViewFloor = CropoutSegments::GroundFloor;
	bool bSeenThroughHoles = true;
};

/**
 * The entrance as something villagers can be sent to. Its first tag names the job, as with everything villagers work at; the
 * second one says that there is something to dig. Only a box: the meshes belong to ACropoutSegmentActor.
 */
UCLASS(NotBlueprintable, Transient)
class CROPOUTSAMPLEPROJECT_API ACropoutTunnelEntrance : public AActor
{
	GENERATED_BODY()

public:
	ACropoutTunnelEntrance();

	static const FName JobTag;
	static const FName WorkTag;

	/** Lights the shaft, in candela. 0: off. */
	void SetLantern(float Intensity, const FLinearColor& Color);

	void SetHasWork(bool bHasWork);

	/** Number of its cell in the network. */
	int32 Cell = INDEX_NONE;

private:
	UPROPERTY(VisibleAnywhere, Category = "Tunnels")
	TObjectPtr<UBoxComponent> Box;

	/** Without shadows, and too weak to reach the surface. */
	UPROPERTY(VisibleAnywhere, Category = "Tunnels")
	TObjectPtr<UPointLightComponent> Lantern;
};
