#pragma once

#include "GameFramework/Actor.h"
#include "ZoneRoadDemoView.generated.h"

class UDynamicMeshComponent;
class UMaterialInterface;
class UZoneRoadTool;

UENUM()
enum class EZoneRoadDemoLayer : uint8
{
	LevelRoads,
	PlayerRoads,
	Junctions,
	Arrows,
	NewRoad,
	Problem,
	Removed,
	NewArrows,
};

/** Draws the lanes that are published and the plan of the tool as flat strips. A game would show meshes instead, made from the same data. */
UCLASS()
class ZONEGRAPHREGIONSDEMO_API AZoneRoadDemoView : public AActor
{
	GENERATED_BODY()

public:
	AZoneRoadDemoView();

	//~ Begin AActor interface
	virtual void BeginPlay() override;
	//~ End AActor interface

	void ShowTool(const UZoneRoadTool& Tool);

protected:
	/** Has to have the color parameter. */
	UPROPERTY(EditAnywhere, Category = Look)
	TObjectPtr<UMaterialInterface> Material;

	UPROPERTY(EditAnywhere, Category = Look)
	FName ColorParameter = TEXT("Color");

	UPROPERTY(EditAnywhere, Category = Look)
	TMap<EZoneRoadDemoLayer, FLinearColor> Colors;

	/** Space between lanes. */
	UPROPERTY(EditAnywhere, Category = Look, meta = (ClampMin = 0, ForceUnits = "cm"))
	double Gap = 20.0;

	/** Of the arrows that show the direction of the lanes. Junctions have none: their lanes cross each other. */
	UPROPERTY(EditAnywhere, Category = Look, meta = (ClampMin = 100, ForceUnits = "cm"))
	double ArrowDistance = 800.0;

private:
	UFUNCTION()
	void ShowRoads();

	UPROPERTY(Transient)
	TMap<EZoneRoadDemoLayer, TObjectPtr<UDynamicMeshComponent>> LayerMeshes;
};
