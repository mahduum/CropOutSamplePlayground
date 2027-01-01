#pragma once

#include "Engine/DeveloperSettings.h"
#include "CropoutMassSettings.generated.h"

class UCropoutInteractableType;
class UCropoutMutantData;
class UDataTable;
class UMassEntityConfigAsset;
class UMaterialInterface;
class UStaticMesh;
class UTextureRenderTarget2D;

/** What the tunnels of the mutants are made of. The tunnels themselves, where mutants dig and walk, are the same in every case. */
UENUM()
enum class ECropoutTunnelShape : uint8
{
	/** Nothing is drawn. */
	None,
	/** A smooth tube along the course of the tunnel, made while playing. */
	Procedural
};

/** How the sonar of the mutants looks in the tunnels. */
UENUM()
enum class ECropoutSonarLook : uint8
{
	/** Green rings painted on the tunnel walls by the echo material. */
	Material,
	/** Violet rings of particles that travel along the tunnels. */
	Particles,
	/** The same, but the rings take the shape of the tunnel mesh, whatever it is. Uses a distance field made from the mesh. */
	ParticlesOnMesh,
	/** One slow ring travels and leaves a trail of rings behind that stay where they are and fade. They take the shape of the mesh too. */
	Trail
};

/** How the player watches a kidnapping. */
UENUM()
enum class ECropoutAttackCamera : uint8
{
	/** From above like the normal camera, but close, and turned to a random point of the compass. */
	PlayerCamera,
	/** Close shots from the side that cut between the mutants. */
	Cinematic
};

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

	/** Day, night and mutants: all their values. Empty: it is always day and there are no mutants. */
	UPROPERTY(Config, EditAnywhere, Category = "Mutants")
	TSoftObjectPtr<UCropoutMutantData> MutantData;

	/** More of them, for maps with other rules. The one that lists the map is used. */
	UPROPERTY(Config, EditAnywhere, Category = "Mutants")
	TArray<TSoftObjectPtr<UCropoutMutantData>> OtherMutantData;

	/** Read when a game starts. */
	UPROPERTY(Config, EditAnywhere, Category = "Mutants")
	ECropoutTunnelShape MutantTunnels = ECropoutTunnelShape::Procedural;

	/** Distances and angles are in the mutant data, under Attack View. Read when an attack starts. */
	UPROPERTY(Config, EditAnywhere, Category = "Mutants")
	ECropoutAttackCamera AttackCamera = ECropoutAttackCamera::PlayerCamera;

	/** Interval, speed and the particle systems are in the mutant data, under Attack View. Read when the picture begins. */
	UPROPERTY(Config, EditAnywhere, Category = "Mutants")
	ECropoutSonarLook MutantSonar = ECropoutSonarLook::Material;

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
	 * Square meters. Connected parts of the NavMesh smaller than this do not count as walkable ground. Such scraps are left inside the hole
	 * that a shrub or a building cuts. A villager standing on one is trapped, and none should be sent there.
	 */
	UPROPERTY(Config, EditAnywhere, Category = "Navigation", meta = (ClampMin = "0"))
	float MinWalkableRegionArea = 20.f;

	/**
	 * A villager whose ground was cut away (something grew or was built next to it) first walks to the nearest walkable
	 * ground within this distance. Larger than half of the largest building; smaller than the width of the water, or
	 * villagers could cross it.
	 */
	UPROPERTY(Config, EditAnywhere, Category = "Navigation", meta = (ClampMin = "0", Units = "cm"))
	float TrappedEscapeRadius = 400.f;

	/**
	 * Diameter of the circle a villager takes up at a tree, a stone or the drop-off, and in a waiting line. A villager can work
	 * if its circle fits between the others in the first row around the target. Smaller lets more work at one target, too
	 * small and they stand inside each other.
	 */
	UPROPERTY(Config, EditAnywhere, Category = "Work Access", meta = (ClampMin = "20", Units = "cm"))
	float PlaceSpacing = 80.f;

	/** A villager that has to wait walks towards the end of the line and gets its spot at this distance: first come, first served. */
	UPROPERTY(Config, EditAnywhere, Category = "Work Access", meta = (ClampMin = "50", Units = "cm"))
	float WaitLineJoinDistance = 250.f;

	/** How far a spot may be to the left or right of the line. */
	UPROPERTY(Config, EditAnywhere, Category = "Work Access", meta = (ClampMin = "0", ClampMax = "40", Units = "cm"))
	float WaitLineSideVariance = 16.f;

	/** When the villager ahead has left its spot, the next one starts after a random time between these two. */
	UPROPERTY(Config, EditAnywhere, Category = "Work Access", meta = (ClampMin = "0", Units = "s"))
	float WaitLineStartDelayMin = 0.15f;

	UPROPERTY(Config, EditAnywhere, Category = "Work Access", meta = (ClampMin = "0", Units = "s"))
	float WaitLineStartDelayMax = 0.8f;

	/**
	 * Off: a villager works at the target the player gave it until that is used up or finished, however long the line is.
	 * On: it does so for the first trip. Before each later trip it checks its target: if it would have to wait there, it takes the
	 * nearest free target of the same kind instead, or the one with the shortest line. When its own is free again, it comes back.
	 */
	UPROPERTY(Config, EditAnywhere, Category = "Work Access")
	bool bLeaveBusyTargetAfterFirstTrip = false;

	/** Speed while moving up in the line, as part of the normal walking speed. */
	UPROPERTY(Config, EditAnywhere, Category = "Work Access", meta = (ClampMin = "0.1", ClampMax = "2"))
	float WaitLineSpeedScale = 0.7f;

	/** A walking villager that does not get ahead for this long is blocked, usually by others that avoid it. */
	UPROPERTY(Config, EditAnywhere, Category = "Navigation", meta = (ClampMin = "0.5", Units = "s"))
	float BlockedTime = 1.5f;

	/**
	 * A blocked villager this close to its goal has arrived; farther away it searches a new path. Not for work slots and
	 * waiting lines: these have to be reached.
	 */
	UPROPERTY(Config, EditAnywhere, Category = "Navigation", meta = (ClampMin = "0", Units = "cm"))
	float BlockedArrivalDistance = 200.f;

	/** After this many new paths without getting ahead the walk fails and the villager chooses again what to do. */
	UPROPERTY(Config, EditAnywhere, Category = "Navigation", meta = (ClampMin = "1"))
	int32 BlockedMaxRetries = 3;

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

	/** Size of the cells of the grid that holds the villagers, for selecting them. About the size of a small group. */
	UPROPERTY(Config, EditAnywhere, Category = "Selection", meta = (ClampMin = "100", Units = "cm"))
	float VillagerGridCellSize = 500.f;

	/** Height of the highest selectable thing (a tree). Higher parts cannot be clicked. */
	UPROPERTY(Config, EditAnywhere, Category = "Selection", meta = (ClampMin = "0", Units = "cm"))
	float SelectableHeight = 1500.f;

	/** How far below height 0 the ground may lie. */
	UPROPERTY(Config, EditAnywhere, Category = "Selection", meta = (ClampMin = "0", Units = "cm"))
	float GroundTolerance = 50.f;

	/** Screen pixels. A click that misses a villager by less still selects it: zoomed out they are very small. */
	UPROPERTY(Config, EditAnywhere, Category = "Selection", meta = (ClampMin = "0"))
	float MinPickRadius = 14.f;

	/** Screen pixels. A press that moves less is a click, more is a drag. */
	UPROPERTY(Config, EditAnywhere, Category = "Selection", meta = (ClampMin = "0"))
	float ClickTolerance = 10.f;

	/** Off: an order ends the selection. On: the villagers stay selected for the next order. */
	UPROPERTY(Config, EditAnywhere, Category = "Selection")
	bool bKeepSelectionAfterOrder = false;

	/** Flat mesh shown under every selected villager. */
	UPROPERTY(Config, EditAnywhere, Category = "Selection|Looks")
	TSoftObjectPtr<UStaticMesh> SelectionMarkerMesh = TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(TEXT("/Engine/BasicShapes/Plane.Plane")));

	UPROPERTY(Config, EditAnywhere, Category = "Selection|Looks")
	TSoftObjectPtr<UMaterialInterface> SelectionMarkerMaterial;

	UPROPERTY(Config, EditAnywhere, Category = "Selection|Looks", meta = (ClampMin = "1", Units = "cm"))
	float SelectionMarkerRadius = 90.f;

	/** Above the feet, so that the marker does not flicker with the ground. */
	UPROPERTY(Config, EditAnywhere, Category = "Selection|Looks", meta = (Units = "cm"))
	float SelectionMarkerHeight = 8.f;

	UPROPERTY(Config, EditAnywhere, Category = "Selection|Looks")
	FLinearColor SelectionBoxFill = FLinearColor(1.f, 1.f, 1.f, 0.12f);

	UPROPERTY(Config, EditAnywhere, Category = "Selection|Looks")
	FLinearColor SelectionBoxBorder = FLinearColor(1.f, 1.f, 1.f, 0.9f);

	/** Screen pixels. */
	UPROPERTY(Config, EditAnywhere, Category = "Selection|Looks", meta = (ClampMin = "1"))
	float SelectionBoxThickness = 2.f;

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
