#pragma once

// The avatar is the replacement for the visible half of the old BP_Villager: mesh, hair, tools, animation and the overlap
// that the mouse cursor uses. The information flows in one direction, entity > avatar. The only way back is CommandTo.
//
// C++ / Blueprint split: this class finds out WHAT changed and raises an event, the Blueprint child BP_VillagerAvatar
// decides how that LOOKS (which montage, which mesh).

#include "GameFramework/Actor.h"
#include "Mass/CropoutMassTypes.h"
#include "Mass/EntityHandle.h"
#include "CropoutVillagerAvatar.generated.h"

/**
 * The visible part of a villager entity. Spawned and pooled by Mass representation; it has no logic of its own:
 * the avatar sync processor moves it and tells it what to show. Presentation is done in the Blueprint child.
 * Never store game state here: when the villager is far away its avatar is released, and the actor may come back as
 * another villager.
 */
UCLASS(Abstract, Blueprintable)
class CROPOUTSAMPLEPROJECT_API ACropoutVillagerAvatar : public AActor
{
	GENERATED_BODY()

public:
	ACropoutVillagerAvatar();

	/** Applies the entity state, raising events only for what changed. */
	void SyncFromEntity(FMassEntityHandle InEntity, const FTransform& EntityTransform, float InSpeed,
		const FCropoutVillagerFragment& Villager, const FCropoutVillagerVisualFragment& Visual);

	FMassEntityHandle GetEntity() const { return Entity; }

	/** The player sent this villager to an actor. Call from BPI_Villager.Action. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Villager")
	void CommandTo(AActor* Target);

protected:
	/** This avatar now shows another villager (avatars are pooled). Use the seed for stable random looks. */
	UFUNCTION(BlueprintImplementableEvent, Category = "Cropout|Villager")
	void OnVillagerAssigned(int32 AppearanceSeed);

	UFUNCTION(BlueprintImplementableEvent, Category = "Cropout|Villager")
	void OnJobChanged(FName NewJob);

	UFUNCTION(BlueprintImplementableEvent, Category = "Cropout|Villager")
	void OnCarriedChanged(uint8 ResourceType, int32 NewQuantity);

	/** Play the job's work animation, or the put-down animation. Action None means: stop the running one. */
	UFUNCTION(BlueprintImplementableEvent, Category = "Cropout|Villager")
	void OnActionChanged(ECropoutVillagerAction NewAction, float Duration);

	/** Added to the entity position (which is on the ground) to get the actor position, e.g. the capsule half height. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Cropout|Villager")
	FVector GroundToActorOffset = FVector::ZeroVector;

	/** Ground speed in cm/s, 0 when standing. Read by the animation Blueprint. */
	UPROPERTY(BlueprintReadOnly, Category = "Cropout|Villager")
	float Speed = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "Cropout|Villager")
	FName Job;

	UPROPERTY(BlueprintReadOnly, Category = "Cropout|Villager")
	int32 CarriedQuantity = 0;

private:
	//~ What this actor currently shows. Compared with the entity in SyncFromEntity to find changes.
	FMassEntityHandle Entity;
	uint8 CarriedResource = 0;
	int32 ActionSerial = 0;
};
