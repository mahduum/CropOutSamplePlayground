#pragma once

// What the player does with the tunnels: looks at a floor below ground, draws shafts and corridors, chooses how they connect.
// Works like the road tool of ZoneGraph Regions: what is shown is exactly what gets built.

#include "Segments/CropoutSegmentPlanner.h"
#include "Subsystems/WorldSubsystem.h"
#include "CropoutSegmentViewSubsystem.generated.h"

class AHUD;
class APlayerController;
class UCanvas;
class UCropoutSegmentSubsystem;
class UEnhancedInputComponent;
class UPrimitiveComponent;

UENUM(BlueprintType)
enum class ECropoutSegmentTool : uint8
{
	None,
	Shaft,
	Corridor
};

UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutSegmentViewSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	/** 0: the surface. -1: the first floor below, and so on. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Tunnels")
	void SetViewFloor(int32 Floor);
	UFUNCTION(BlueprintPure, Category = "Cropout|Tunnels")
	int32 GetViewFloor() const { return ViewFloor; }

	UFUNCTION(BlueprintCallable, Category = "Cropout|Tunnels")
	void SetTool(ECropoutSegmentTool InTool);
	UFUNCTION(BlueprintPure, Category = "Cropout|Tunnels")
	ECropoutSegmentTool GetTool() const { return Tool; }

	//~ The same as the keys. For buttons and tests.
	UFUNCTION(BlueprintCallable, Category = "Cropout|Tunnels")
	void ToggleView();
	UFUNCTION(BlueprintCallable, Category = "Cropout|Tunnels")
	void Place();
	UFUNCTION(BlueprintCallable, Category = "Cropout|Tunnels")
	void NextEndOption();
	UFUNCTION(BlueprintCallable, Category = "Cropout|Tunnels")
	void NextSideOption();
	UFUNCTION(BlueprintCallable, Category = "Cropout|Tunnels")
	void Cancel();

	/** Points at a place on the screen instead of the mouse. For tests. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Tunnels")
	void PointAt(FVector2D ScreenPosition) { FixedPointer = ScreenPosition; }

	/** The tunnels can be seen from the surface through the holes at the entrances. Not while an attack is shown. */
	bool AreHolesOpen() const { return ViewFloor == CropoutSegments::GroundFloor && !bAttackShown; }

	const FCropoutSegmentPlan& GetPlan() const { return Plan; }

	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	void BindInput(APlayerController& Player);
	void UpdateDrawContext();
	void ChangeFloor(int32 Change);
	/** Point of the line under the mouse pointer. */
	bool GetPointerRay(FVector& OutOrigin, FVector& OutDirection) const;
	void UpdatePlan();
	/** A shaft that exists is continued: the cell its next piece hangs on. Otherwise Place. */
	FIntVector FindShaftStart(const FIntVector& Place) const;
	/** Sets the plan to whether a corridor can begin at the cursor. Dug or only planned makes no difference. */
	void CheckCorridorStart();
	void HideSurface();
	void ShowSurface();
	void Draw(AHUD* HUD, UCanvas* Canvas) const;
	void DrawCell(AHUD& HUD, const FIntVector& Place, const FLinearColor& Color, float Fill) const;
	static void NextOption(const TArray<FCropoutSegmentOption>& Options, int32 Selected, TOptional<ECropoutSegmentChoice>& Wanted);

	UPROPERTY(Transient)
	TObjectPtr<UCropoutSegmentSubsystem> Segments;

	TWeakObjectPtr<APlayerController> Player;
	TWeakObjectPtr<UEnhancedInputComponent> Input;
	FDelegateHandle DrawHandle;

	int32 ViewFloor = CropoutSegments::GroundFloor;
	int32 LastFloor = CropoutSegments::GroundFloor - 1;
	TSet<TWeakObjectPtr<UPrimitiveComponent>> HiddenComponents;
	/** The corridor goes on from the last one, but the pointer is on another tunnel: a click begins a new one there. */
	bool bBeginsAnew = false;
	float TimeToHide = 0.f;
	bool bAttackShown = false;

	ECropoutSegmentTool Tool = ECropoutSegmentTool::None;
	bool bDrawContextActive = false;
	TOptional<FVector2D> FixedPointer;
	/** The cell under the pointer. */
	TOptional<FIntVector> Cursor;
	TOptional<FIntVector> Start;
	TOptional<ECropoutSegmentChoice> WantedEnd;
	TOptional<ECropoutSegmentChoice> WantedSide;
	FCropoutSegmentPlan Plan;
};
