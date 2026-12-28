#pragma once

// What the player points at, selects and gives orders to.
//
// PICKING. Looking only at the point where the cursor meets the ground picks the wrong one when two villagers overlap on the
// screen: the head of the near villager covers the ground at the feet of the far one. So the cursor is a ray from the
// camera, and it is tested against the volume each candidate fills: an upright capsule for villagers, the box around the
// mesh for interactables. The first one along the ray wins, which is the one the player sees.
// The hash grids keep that cheap: only entities near the short piece of the ray between SelectableHeight and the ground are
// tested, whatever the number of villagers. No actor and no collision is involved, so villagers shown as instances
// can be selected like all others.
//
// GESTURES. BP_Player passes on its input events, the meaning is decided here:
//   press on a villager, drag to a target    the villager (or the whole selection, if it is part of it) goes to work there
//   click on a villager                      selects it
//   box (Begin Box, End Box)                 selects all villagers in the rectangle
//   click on a target with a selection       order for the selection
//   click on the ground                      ends the selection
//
// Orders are queued and written in Tick, when Mass does not process: input events arrive in the middle of the frame.

#include "Mass/CropoutMassTypes.h"
#include "Mass/EntityHandle.h"
#include "Subsystems/WorldSubsystem.h"
#include "CropoutSelectionSubsystem.generated.h"

class AHUD;
class APlayerController;
class UCanvas;
class UInstancedStaticMeshComponent;
struct FMassEntityManager;

/** What can be picked. New selectable things get a flag here and a case in UCropoutSelectionSubsystem::Pick. */
UENUM(BlueprintType, meta = (Bitflags, UseEnumValuesAsMaskValuesInEditor = "true"))
enum class ECropoutSelectableFlags : uint8
{
	None = 0 UMETA(Hidden),
	Villagers = 1 << 0,
	/** Trees, stones, shrubs, crops, buildings, bridge pieces. */
	Interactables = 1 << 1,
	All = Villagers | Interactables UMETA(Hidden)
};
ENUM_CLASS_FLAGS(ECropoutSelectableFlags);

/** What a press began. */
UENUM(BlueprintType)
enum class ECropoutPressResult : uint8
{
	/** An order: show the path from Get Order Start to the cursor until the release. */
	Villager,
	/** Nothing to select here: the player may drag the camera. */
	Ground
};

UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutSelectionSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	/**
	 * Call every frame with the point of the ground under the cursor. Returns the foot of what the cursor really points at,
	 * or GroundPoint if there is nothing. Also remembers the pointer position for the other functions.
	 * @param bScreenCenter  gamepad: the pointer is the center of the screen
	 */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Selection")
	FVector UpdateHover(APlayerController* Player, FVector GroundPoint, bool bScreenCenter = false);

	UFUNCTION(BlueprintCallable, Category = "Cropout|Selection")
	ECropoutPressResult Press(APlayerController* Player);

	/**
	 * The end of a press. Returns true if an order was given.
	 * @param HoverActor  used if nothing is directly under the pointer: the actor highlighted next to it
	 */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Selection")
	bool Release(APlayerController* Player, AActor* HoverActor);

	UFUNCTION(BlueprintCallable, Category = "Cropout|Selection")
	void BeginBox(APlayerController* Player);

	/** Selects the villagers in the box. A box without size, a simple click, ends the selection. Returns how many are selected. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Selection")
	int32 EndBox(APlayerController* Player);

	/** Ends the selection and every gesture, e.g. when building begins. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Selection")
	void ClearSelection();

	/** Where the villager stands that the current order was begun on. False if no order is being given. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Selection")
	bool GetOrderStart(FVector& Location) const;

	UFUNCTION(BlueprintPure, Category = "Cropout|Selection")
	int32 GetSelectedCount() const { return Selection.Num(); }

	/** Positions of the selected villagers. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Selection")
	TArray<FVector> GetSelectedLocations() const;

	//~ The same with an explicit position in viewport pixels.
	UFUNCTION(BlueprintCallable, Category = "Cropout|Selection")
	ECropoutPressResult PressAt(APlayerController* Player, FVector2D ScreenPosition);

	UFUNCTION(BlueprintCallable, Category = "Cropout|Selection")
	bool ReleaseAt(APlayerController* Player, FVector2D ScreenPosition, AActor* HoverActor);

	UFUNCTION(BlueprintCallable, Category = "Cropout|Selection")
	int32 SelectBox(APlayerController* Player, FVector2D CornerA, FVector2D CornerB);

	/** Foot of the selectable at the screen position. False if there is none. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Selection")
	bool PickLocation(APlayerController* Player, FVector2D ScreenPosition,
		UPARAM(meta = (Bitmask, BitmaskEnum = "/Script/CropoutSampleProject.ECropoutSelectableFlags")) int32 Selectables, FVector& Location) const;

	/** First selectable along the ray through the screen position. Invalid handle if there is none. */
	FMassEntityHandle Pick(const APlayerController& Player, const FVector2D& ScreenPosition, ECropoutSelectableFlags Selectables) const;

	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	struct FOrder
	{
		TArray<FMassEntityHandle> Villagers;
		FCropoutTargetRef Target;
	};

	const FMassEntityManager* GetEntityManager() const;
	bool GetLocation(FMassEntityHandle Entity, FVector& OutLocation) const;
	/** Reads the pointer position. False if there is none now (a lifted finger): PointerPosition keeps the last one. */
	bool UpdatePointer(const APlayerController* Player);
	FVector2D GetPointer(const APlayerController* Player) { UpdatePointer(Player); return PointerPosition; }
	/** The pointer is where it was pressed, on the screen and in the world. */
	bool IsClick(const APlayerController& Player, const FVector2D& ScreenPosition) const;
	void FlushOrders();
	void UpdateMarkers();
	void DrawBox(AHUD* HUD, UCanvas* Canvas) const;

	TArray<FMassEntityHandle> Selection;
	TArray<FOrder> Orders;

	/** The villager an order was begun on. */
	FMassEntityHandle OrderVillager;
	bool bPressed = false;
	FVector2D PressPosition = FVector2D::ZeroVector;
	/** The ground under the pointer at the press. */
	FVector PressGround = FVector::ZeroVector;

	/** First corner while a box is drawn. */
	TOptional<FVector2D> BoxStart;

	FVector2D PointerPosition = FVector2D::ZeroVector;
	bool bPointerIsScreenCenter = false;

	/** One instance under every selected villager. Null if the settings name no mesh. */
	UPROPERTY(Transient)
	TObjectPtr<UInstancedStaticMeshComponent> Markers;

	FDelegateHandle DrawHandle;
};
