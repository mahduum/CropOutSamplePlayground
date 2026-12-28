#pragma once

#include "Engine/DeveloperSettings.h"
#include "CropoutMassSettings.generated.h"

class UCropoutInteractableType;
class UDataTable;
class UMassEntityConfigAsset;
class UMaterialInterface;
class UStaticMesh;
class UTextureRenderTarget2D;

/**
 * Project Settings > Game > Cropout Mass. Saved in Config/DefaultGame.ini.
 * The villager subsystem is created by the engine, not placed in a level, so it has no details panel where a designer
 * could assign assets. Developer settings are the usual place for what such a class needs.
 * The references are soft: reading the settings does not load the assets, UCropoutVillagerSubsystem does when play begins.
 */
UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "Cropout Mass"))
class CROPOUTSAMPLEPROJECT_API UCropoutMassSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	virtual FName GetCategoryName() const override { return TEXT("Game"); }

	/** Entity config used for every villager. */
	UPROPERTY(Config, EditAnywhere, Category = "Villagers")
	TSoftObjectPtr<UMassEntityConfigAsset> VillagerConfig;

	/** Its row names are the valid jobs. A villager sent to an actor takes the job named by the actor's first tag. */
	UPROPERTY(Config, EditAnywhere, Category = "Villagers")
	TSoftObjectPtr<UDataTable> JobTable;

	/** Half size of the box searched when a point is projected on the NavMesh. */
	UPROPERTY(Config, EditAnywhere, Category = "Navigation")
	FVector NavProjectionExtent = FVector(100.0, 100.0, 400.0);

	/**
	 * Path searches per frame, for all villagers together. More requests wait for the next frames. Higher: villagers start to
	 * walk a little sooner after a decision; lower: flatter frame time. One search on the island takes roughly 0.05-0.3 ms.
	 */
	UPROPERTY(Config, EditAnywhere, Category = "Navigation", meta = (ClampMin = "1"))
	int32 MaxPathSearchesPerFrame = 24;

	/**
	 * Seconds the NavMesh must stay unchanged before its regions are numbered again. A building placed or a tree cut changes
	 * NavMesh tiles, often several in a row; this waits until they are done.
	 */
	UPROPERTY(Config, EditAnywhere, Category = "Navigation", meta = (ClampMin = "0", Units = "s"))
	float NavRegionRebuildDelay = 0.5f;

	/**
	 * Every kind of tree, stone, shrub, crop, building and bridge piece. Spawning an actor class listed here makes an entity
	 * of that type instead of the actor (see UCropoutWorldSubsystem::SpawnInteractable).
	 */
	UPROPERTY(Config, EditAnywhere, Category = "Interactables")
	TArray<TSoftObjectPtr<UCropoutInteractableType>> InteractableTypes;

	/** Size of the cells of the grid that answers "nearest tree" and "anything here?". About the size of a large building. */
	UPROPERTY(Config, EditAnywhere, Category = "Interactables", meta = (ClampMin = "100", Units = "cm"))
	float GridCellSize = 1000.f;

	/** Interactables near the cursor get an invisible stand-in actor, so the player's hover and orders work as with actors. */
	UPROPERTY(Config, EditAnywhere, Category = "Interactables", meta = (ClampMin = "0", Units = "cm"))
	float CursorProxyRadius = 400.f;

	/** Largest number of stand-ins at a time. */
	UPROPERTY(Config, EditAnywhere, Category = "Interactables", meta = (ClampMin = "1", ClampMax = "64"))
	int32 MaxCursorProxies = 8;

	/** Render target that removes grass and paints dirt under interactables (RT_Draw of BP_Interactable). */
	UPROPERTY(Config, EditAnywhere, Category = "Interactables")
	TSoftObjectPtr<UTextureRenderTarget2D> GroundBlendTarget;

	/** Material drawn into GroundBlendTarget for every interactable (M_ShapeDraw). */
	UPROPERTY(Config, EditAnywhere, Category = "Interactables")
	TSoftObjectPtr<UMaterialInterface> GroundBlendMaterial;

	/** Side length of the square of the world the ground blend target covers, centered on the origin. */
	UPROPERTY(Config, EditAnywhere, Category = "Interactables", meta = (Units = "cm"))
	float GroundBlendWorldSize = 20000.f;

	/** Simple box used as the invisible NavMesh blocker of buildings. */
	UPROPERTY(Config, EditAnywhere, Category = "Interactables")
	TSoftObjectPtr<UStaticMesh> NavBlockerMesh = TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(TEXT("/Engine/BasicShapes/Cube.Cube")));
};
