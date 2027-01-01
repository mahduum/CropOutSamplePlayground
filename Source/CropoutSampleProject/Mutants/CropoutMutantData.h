#pragma once

#include "Engine/DataAsset.h"
#include "Mutants/CropoutDayClock.h"
#include "Mutants/CropoutMutantTypes.h"
#include "Mutants/CropoutSenses.h"
#include "Mutants/CropoutTunnelTypes.h"
#include "CropoutMutantData.generated.h"

class ADynamicMeshActor;
class UMassEntityConfigAsset;
class UCropoutSegmentData;
class UMaterialInterface;

/** Every value of the day, the night and the mutants that a designer sets. Chosen in Project Settings > Game > Cropout Mass. */
UCLASS(BlueprintType)
class CROPOUTSAMPLEPROJECT_API UCropoutMutantData : public UDataAsset
{
	GENERATED_BODY()

public:
	/** Maps with day, night and mutants. All others, such as the main menu, keep their light as it is. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Game")
	TArray<TSoftObjectPtr<UWorld>> Maps;

	/**
	 * Tunnels made of pieces on a grid, where villagers can dig too, instead of the smooth ones. Empty: smooth tunnels. With
	 * segments, set Height to 200 cm and Nest Radius to half of the chamber. Depth and course of the smooth tunnels do not count.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Game")
	TSoftObjectPtr<UCropoutSegmentData> Segments;

	/** Name of the saved game. Maps that are not listed anywhere use the same as the normal game. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Game")
	FString SaveSlot = TEXT("SAVE");

	/** The island. Tunnels stay under the surface of its mesh. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Game")
	TSoftClassPtr<ADynamicMeshActor> IslandClass;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Day and Night", meta = (ShowOnlyInnerProperties))
	FCropoutDaySettings Day;

	/** Lower parts of the island are shore or sea floor: no tunnels below them. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nest", meta = (Units = "cm"))
	float MinLandHeight = -30.f;

	/** Accuracy with which the shape of the island is known. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nest", meta = (ClampMin = "50", Units = "cm"))
	float LandCellSize = 200.f;

	/** The nest is at least this far from the town center. On an island too small for it, as far away as possible. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nest", meta = (ClampMin = "0", Units = "cm"))
	float NestMinTownDistance = 6000.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Tunnels", meta = (ShowOnlyInnerProperties))
	FCropoutTunnelSettings Tunnels;

	/** Material of the tunnels. Only the echo vision of the mutants shows them. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Tunnels|Shape")
	TSoftObjectPtr<UMaterialInterface> TunnelMaterial;

	/** What a mutant consists of and what it does (StateTree). Speeds are set in the StateTree. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Mutants")
	TSoftObjectPtr<UMassEntityConfigAsset> MutantConfig;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Mutants|Hearing", meta = (ShowOnlyInnerProperties))
	FCropoutHearingSettings Hearing;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Mutants|Attack", meta = (ShowOnlyInnerProperties))
	FCropoutRaidSettings Raids;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Mutants|Captives", meta = (ShowOnlyInnerProperties))
	FCropoutCaptiveSettings Captives;

	/** What the player sees during an attack. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Mutants|Attack View", meta = (ShowOnlyInnerProperties))
	FCropoutAttackViewSettings View;

	/** The data asset of the project settings if it applies to World, otherwise null. */
	static const UCropoutMutantData* FindFor(const UWorld& World);

	/** Name of the saved game of the current map. */
	UFUNCTION(BlueprintPure, Category = "Cropout|Save", meta = (WorldContext = "WorldContext"))
	static FString GetSaveSlotForMap(const UObject* WorldContext);

#if WITH_EDITOR
	virtual EDataValidationResult IsDataValid(class FDataValidationContext& Context) const override;
#endif
};
