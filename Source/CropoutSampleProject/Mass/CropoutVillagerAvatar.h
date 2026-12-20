#pragma once

// The avatar is the replacement for the visible half of the old BP_Villager: mesh, hair, tools, animation and the overlap
// that the mouse cursor uses. The information flows in one direction, entity > avatar. The only way back is CommandTo.
//
// C++ / Blueprint split: this class finds out WHAT changed and raises an event, the Blueprint child BP_VillagerAvatar
// decides how that LOOKS (hair, hat, tool).
//
// Animation runs in UAF (Unreal Animation Framework), not in an animation Blueprint. The clip is chosen by the entity side,
// with the same function that animates far-away instances, so both always agree. This class only passes the clip on:
// clip > variable "Animation" in SV_Villager > Blend Stack in AG_Villager > pose, written by S_Villager.

#include "GameFramework/Actor.h"
#include "Mass/CropoutMassTypes.h"
#include "Mass/EntityHandle.h"
#include "MassActorPoolableInterface.h"
#include "CropoutVillagerAvatar.generated.h"

class UAnimSequence;
class UUAFComponent;
class UUAFSharedVariables;

/**
 * The visible part of a villager entity. Spawned and pooled by Mass representation; it has no logic of its own:
 * the avatar sync processor moves it and tells it what to show. Presentation is done in the Blueprint child.
 * Never store game state here: when the villager is far away its avatar is released, and the actor may come back as
 * another villager.
 */
UCLASS(Abstract, Blueprintable)
class CROPOUTSAMPLEPROJECT_API ACropoutVillagerAvatar : public AActor, public IMassActorPoolableInterface
{
	GENERATED_BODY()

public:
	ACropoutVillagerAvatar();

	/** Applies the entity state, raising events only for what changed. Clip is what the villager plays now. */
	void SyncFromEntity(FMassEntityHandle InEntity, const FTransform& EntityTransform, float InSpeed,
		const FCropoutVillagerFragment& Villager, const FCropoutVillagerVisualFragment& Visual, UAnimSequence* Clip);

	FMassEntityHandle GetEntity() const { return Entity; }

	/** The player sent this villager to an actor. Call from BPI_Villager.Action. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Villager")
	void CommandTo(AActor* Target);

	//~ IMassActorPoolableInterface. Without it Mass destroys the actor each time a villager becomes an instance, which is slow
	//~ and unsafe: the animation system would end in the middle of its tick (see PrepareForPooling).
	virtual bool CanBePooled_Implementation() override { return true; }
	virtual void PrepareForPooling_Implementation() override;
	virtual void PrepareForGame_Implementation() override;

protected:
	virtual void PostInitializeComponents() override;

	/** This avatar now shows another villager (avatars are pooled). Use the seed for stable random looks. */
	UFUNCTION(BlueprintImplementableEvent, Category = "Cropout|Villager")
	void OnVillagerAssigned(int32 AppearanceSeed);

	UFUNCTION(BlueprintImplementableEvent, Category = "Cropout|Villager")
	void OnJobChanged(FName NewJob);

	UFUNCTION(BlueprintImplementableEvent, Category = "Cropout|Villager")
	void OnCarriedChanged(uint8 ResourceType, int32 NewQuantity);

	/** Show or hide the tool. Action None means: the work or delivery ended. The animation needs nothing here. */
	UFUNCTION(BlueprintImplementableEvent, Category = "Cropout|Villager")
	void OnActionChanged(ECropoutVillagerAction NewAction, float Duration);

	/** Runs the animation system and writes the pose to the skeletal mesh. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Cropout|Villager")
	TObjectPtr<UUAFComponent> VillagerAnimation;

	/** Needs the Input variables "Animation" (Object) and "BlendTime" (Float). The animation graph reads them. */
	UPROPERTY(EditDefaultsOnly, Category = "Cropout|Villager")
	TObjectPtr<UUAFSharedVariables> AnimationVariables;

	/** Seconds to blend from one clip to the next. */
	UPROPERTY(EditDefaultsOnly, Category = "Cropout|Villager", meta = (ClampMin = "0", Units = "s"))
	float AnimationBlendTime = 0.25f;

	/** Added to the entity position (which is on the ground) to get the actor position, e.g. the capsule half height. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Cropout|Villager")
	FVector GroundToActorOffset = FVector::ZeroVector;

	/** Ground speed in cm/s, 0 when standing. */
	UPROPERTY(BlueprintReadOnly, Category = "Cropout|Villager")
	float Speed = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "Cropout|Villager")
	FName Job;

	UPROPERTY(BlueprintReadOnly, Category = "Cropout|Villager")
	int32 CarriedQuantity = 0;

	/** For meshes that finish loading after the action began. */
	UPROPERTY(BlueprintReadOnly, Category = "Cropout|Villager")
	ECropoutVillagerAction CurrentAction = ECropoutVillagerAction::None;

private:
	void PlayClip(UAnimSequence* Clip);

	void StartAnimation();
	void EndAnimation(UWorld* TickedWorld, ELevelTick TickType, float DeltaSeconds);

	//~ What this actor currently shows. Compared with the entity in SyncFromEntity to find changes.
	FMassEntityHandle Entity;
	uint8 CarriedResource = 0;
	int32 ActionSerial = 0;

	UPROPERTY(Transient)
	TObjectPtr<UAnimSequence> PlayedClip;

	/** The avatar just appeared: take the pose at once, there is nothing to blend from. */
	bool bSnapPose = true;

	bool bPooled = false;

	/** Set while the animation system waits for the end of the frame to be ended. */
	FDelegateHandle EndAnimationHandle;
};
