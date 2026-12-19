#pragma once

#include "Engine/DeveloperSettings.h"
#include "CropoutMassSettings.generated.h"

class UDataTable;
class UMassEntityConfigAsset;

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
};
