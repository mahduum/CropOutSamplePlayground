#pragma once

#include "GameFramework/PlayerController.h"
#include "ZoneRoadTool.h"
#include "ZoneRoadDemoPlayerController.generated.h"

class AZoneRoadDemoView;
class UInputAction;
class UInputMappingContext;
class UZoneRoadLaneSelector;

/** Mouse and keys for UZoneRoadTool, seen from above. Make a Blueprint of it for the input assets and the lanes of the roads. */
UCLASS()
class ZONEGRAPHREGIONSDEMO_API AZoneRoadDemoPlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	AZoneRoadDemoPlayerController();

	//~ Begin AActor interface
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
	//~ End AActor interface

	//~ Begin APlayerController interface
	virtual void SetupInputComponent() override;
	virtual void PlayerTick(float DeltaTime) override;
	//~ End APlayerController interface

	UZoneRoadTool* GetRoadTool() const { return Tool; }
	UZoneRoadLaneSelector* GetLaneSelector() const { return LaneSelector; }

	/** Used instead of the place under the mouse, for tests. */
	TOptional<FVector> CursorOverride;

protected:
	UPROPERTY(EditDefaultsOnly, Category = Input)
	TObjectPtr<UInputMappingContext> InputContext;

	/** Sets the start, builds the road, or removes roads: held and moved it removes a part. */
	UPROPERTY(EditDefaultsOnly, Category = Input)
	TObjectPtr<UInputAction> ClickAction;

	/** While it is held a click adds a bend. */
	UPROPERTY(EditDefaultsOnly, Category = Input)
	TObjectPtr<UInputAction> BendAction;

	/** Next way to connect the end at the cursor. */
	UPROPERTY(EditDefaultsOnly, Category = Input)
	TObjectPtr<UInputAction> NextOptionAction;

	/** Next way to connect the start. */
	UPROPERTY(EditDefaultsOnly, Category = Input)
	TObjectPtr<UInputAction> NextStartOptionAction;

	UPROPERTY(EditDefaultsOnly, Category = Input)
	TObjectPtr<UInputAction> CancelAction;

	/** Changes between building and removing. */
	UPROPERTY(EditDefaultsOnly, Category = Input)
	TObjectPtr<UInputAction> ModeAction;

	/** Two axes: right and forward. */
	UPROPERTY(EditDefaultsOnly, Category = Input)
	TObjectPtr<UInputAction> MoveAction;

	/** One axis. */
	UPROPERTY(EditDefaultsOnly, Category = Input)
	TObjectPtr<UInputAction> ZoomAction;

	/** How wide lanes are and which tags they have. The player chooses how many a road has and where they lead. */
	UPROPERTY(EditDefaultsOnly, Category = Roads)
	FZoneLaneProfileRef RoadProfile;

	UPROPERTY(EditDefaultsOnly, Category = Roads)
	FZoneRoadConnectOptions ConnectOptions;

	/** Shows the roads. Only used if the level has none. */
	UPROPERTY(EditDefaultsOnly, Category = Roads)
	TSubclassOf<AZoneRoadDemoView> ViewClass;

	/** Buttons for the lanes of new roads. Make a Blueprint of it for other colors and sizes. */
	UPROPERTY(EditDefaultsOnly, Category = Interface)
	TSubclassOf<UZoneRoadLaneSelector> LaneSelectorClass;

	/** Height above the ground at the start. */
	UPROPERTY(EditDefaultsOnly, Category = Camera, meta = (ClampMin = 100, ForceUnits = "cm"))
	double Height = 9000.0;

	UPROPERTY(EditDefaultsOnly, Category = Camera, meta = (ForceUnits = "cm"))
	FVector2D HeightRange = FVector2D(2000.0, 30000.0);

	/** Part of the height moved per second. */
	UPROPERTY(EditDefaultsOnly, Category = Camera, meta = (ClampMin = 0))
	double MoveSpeed = 1.0;

	/** Part of the height for one step of the wheel. */
	UPROPERTY(EditDefaultsOnly, Category = Camera, meta = (ClampMin = 0, ClampMax = 0.9))
	double ZoomStep = 0.15;

	UPROPERTY(EditDefaultsOnly, Category = Camera, meta = (ClampMin = -90, ClampMax = -20, ForceUnits = "deg"))
	double Pitch = -65.0;

private:
	void OnClick();
	void OnRelease();
	void OnNextOption();
	void OnNextStartOption();
	void OnCancel();
	void OnMode();
	void OnMove(const struct FInputActionValue& Value);
	void OnZoom(const struct FInputActionValue& Value);
	bool FindCursor(FVector& OutPosition) const;
	void PlaceCamera();
	void UpdateLaneSelector();

	UPROPERTY(Transient)
	TObjectPtr<UZoneRoadTool> Tool;

	UPROPERTY(Transient)
	TObjectPtr<AZoneRoadDemoView> View;

	UPROPERTY(Transient)
	TObjectPtr<UZoneRoadLaneSelector> LaneSelector;

	/** The road stays where it was while the mouse is over the interface. */
	FVector LastCursor = FVector::ZeroVector;

	/** Place on the ground the camera looks at. */
	FVector Focus = FVector::ZeroVector;
};
