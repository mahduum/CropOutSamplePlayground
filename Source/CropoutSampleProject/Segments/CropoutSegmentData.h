#pragma once

#include "Engine/DataAsset.h"
#include "Segments/CropoutSegmentTypes.h"
#include "CropoutSegmentData.generated.h"

class UTextureRenderTarget2D;
class UInputAction;
class UInputMappingContext;
class UMaterialInterface;
class UStaticMesh;

/** Keys for the tunnels. */
USTRUCT(BlueprintType)
struct FCropoutSegmentInput
{
	GENERATED_BODY()

	/** Always active in a level with segments. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Input")
	TSoftObjectPtr<UInputMappingContext> ViewContext;

	/** Active while tunnels are drawn or the player looks below ground. Has to take the mouse buttons from the normal ones. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Input")
	TSoftObjectPtr<UInputMappingContext> DrawContext;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Input", meta = (ClampMin = "0"))
	int32 DrawContextPriority = 10;

	/** Between the surface and the floor looked at last. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Input|Actions")
	TSoftObjectPtr<UInputAction> ToggleView;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Input|Actions")
	TSoftObjectPtr<UInputAction> FloorUp;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Input|Actions")
	TSoftObjectPtr<UInputAction> FloorDown;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Input|Actions")
	TSoftObjectPtr<UInputAction> DrawShaft;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Input|Actions")
	TSoftObjectPtr<UInputAction> DrawCorridor;
	/** Start here, and then build. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Input|Actions")
	TSoftObjectPtr<UInputAction> Place;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Input|Actions")
	TSoftObjectPtr<UInputAction> NextEndOption;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Input|Actions")
	TSoftObjectPtr<UInputAction> NextSideOption;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Input|Actions")
	TSoftObjectPtr<UInputAction> Cancel;
};

/** Tunnels made of pieces: what they look like and the rules of digging. Chosen per level in the mutant data. */
UCLASS(BlueprintType)
class CROPOUTSAMPLEPROJECT_API UCropoutSegmentData : public UDataAsset
{
	GENERATED_BODY()

public:
	/** The meshes, by their names without SM_TunnelCell_. Pivot in the middle of the cell on its floor. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pieces")
	TMap<FName, TSoftObjectPtr<UStaticMesh>> Pieces;

	/**
	 * Where the ground has holes, one texel per cell. The material function MF_TunnelHole reads it and cuts the ground and the
	 * water of the level at the entrances. Empty: no holes.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "View")
	TSoftObjectPtr<UTextureRenderTarget2D> HoleTarget;

	/** Seen below and beside the tunnels when looking in from above. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "View")
	TSoftObjectPtr<UMaterialInterface> BackdropMaterial;

	/** Planned pieces are shown finished in this material until somebody begins to dig them. Has to allow instanced meshes. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "View")
	TSoftObjectPtr<UMaterialInterface> HologramMaterial;

	/** Light while the player looks below ground. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "View", meta = (ClampMin = "0", Units = "lux"))
	float LightIntensity = 3.f;

	/** Lantern in the shaft below each entrance, seen from the surface through the hole. 0: none, the shaft is dark. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "View", meta = (ClampMin = "0"))
	float ShaftLightIntensity = 12.f;

	/** The brightness the camera is set to below ground. More: a darker picture. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "View", meta = (ClampMin = "0.01"))
	float Exposure = 1.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "View")
	FLinearColor LightColor = FLinearColor(1.f, 0.86f, 0.68f);

	/** Off: tunnels of the mutants are seen only after the villagers' tunnels have met them. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "View")
	bool bShowMutantTunnels = false;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Digging")
	bool bVillagersDig = true;

	/** Longest run that can be drawn at once, in cells of 2 m, or floors for a shaft. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Digging", meta = (ClampMin = "1", ClampMax = "200"))
	int32 MaxRunLength = 40;

	/** Time one villager needs for one piece. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Digging", meta = (ClampMin = "0.5", Units = "s"))
	float SecondsPerPiece = 16.f;

	/** Villagers who dig the same piece. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Digging", meta = (ClampMin = "1", ClampMax = "2"))
	int32 DiggersPerPiece = 2;

	/** The same for the first piece of a shaft, which is dug from the surface. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Digging", meta = (ClampMin = "1", ClampMax = "8"))
	int32 DiggersAtEntrance = 4;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Villagers", meta = (ClampMin = "10", Units = "cm/s"))
	float WalkSpeed = 200.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Villagers", meta = (ClampMin = "10", Units = "cm/s"))
	float ClimbSpeed = 120.f;

	/** The chamber of the mutants is on this floor: 1 is 4 m below the ground, 2 is 8 m. They dig on the same floor. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nest", meta = (ClampMin = "1", ClampMax = "20"))
	int32 NestFloor = 2;

	/** Cells on each side of it. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nest", meta = (ClampMin = "1", ClampMax = "9"))
	int32 NestCells = 3;

	/** Cells closer than this to the water, sideways or to its bottom, fill up. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Water", meta = (ClampMin = "0", Units = "cm"))
	float FloodMargin = 200.f;

	/** Bottom of the water where the island has no mesh. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Water", meta = (Units = "cm"))
	float SeaFloor = -390.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Input", meta = (ShowOnlyInnerProperties))
	FCropoutSegmentInput Input;

#if WITH_EDITOR
	virtual EDataValidationResult IsDataValid(class FDataValidationContext& Context) const override;
#endif
};
