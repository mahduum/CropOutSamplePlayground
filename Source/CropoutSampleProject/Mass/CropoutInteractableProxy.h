#pragma once

// An invisible stand-in for the interactable entity next to the player's cursor.
//
// The player Blueprint finds what is under the cursor with an overlap of its collision sphere, and sends villagers to the
// actor it found. Entities cannot be overlapped. UCropoutWorldSubsystem therefore moves a few of these actors to the
// interactables closest to the cursor: same footprint, same tags (labels) as the old actor. The Blueprint keeps working
// unchanged, and an order given to a stand-in reaches the entity (UCropoutVillagerSubsystem::CommandVillager).

#include "GameFramework/Actor.h"
#include "Mass/EntityHandle.h"
#include "CropoutInteractableProxy.generated.h"

class UBoxComponent;

UCLASS(NotPlaceable, Transient)
class CROPOUTSAMPLEPROJECT_API ACropoutInteractableProxy : public AActor
{
	GENERATED_BODY()

public:
	ACropoutInteractableProxy();

	/** Shows the stand-in for Entity. HalfSize: footprint, HalfHeight: of the box. */
	void Show(FMassEntityHandle InEntity, const FVector& Center, const FVector2D& HalfSize, float HalfHeight, float Yaw, const TArray<FName>& Labels);
	void Hide();

	FMassEntityHandle GetEntity() const { return Entity; }

private:
	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	TObjectPtr<UBoxComponent> Box;

	FMassEntityHandle Entity;
};
