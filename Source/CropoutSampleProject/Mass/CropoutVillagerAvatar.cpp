#include "Mass/CropoutVillagerAvatar.h"
#include "Animation/AnimSequence.h"
#include "Component/AnimNextComponent.h"
#include "Engine/World.h"
#include "MassActorSpawnerSubsystem.h"
#include "Mass/CropoutVillagerSubsystem.h"
#include "Variables/AnimNextSharedVariables.h"
#include "Variables/UAFInputVariableReference.h"

ACropoutVillagerAvatar::ACropoutVillagerAvatar()
{
	// One processor updates all avatars (UCropoutVillagerAvatarSyncProcessor), so none of them needs its own tick.
	PrimaryActorTick.bCanEverTick = false;

	VillagerAnimation = CreateDefaultSubobject<UUAFComponent>(TEXT("VillagerAnimation"));
	// C++ components are registered before those of the Blueprint, and UAF looks for the mesh when it is registered.
	VillagerAnimation->bAutoRegister = false;
}

void ACropoutVillagerAvatar::PostInitializeComponents()
{
	Super::PostInitializeComponents();
	StartAnimation();
}

void ACropoutVillagerAvatar::SyncFromEntity(const FMassEntityHandle InEntity, const FTransform& EntityTransform, const float InSpeed,
	const FCropoutVillagerFragment& Villager, const FCropoutVillagerVisualFragment& Visual, UAnimSequence* Clip)
{
	// Continuous values are copied every frame.
	SetActorLocationAndRotation(EntityTransform.GetLocation() + GroundToActorOffset, EntityTransform.GetRotation());
	Speed = InSpeed;

	// Everything below changes rarely, and the Blueprint events are expensive compared to a comparison, so they are only raised
	// on a change. A pooled actor still has the values of its last villager: for a new entity all events are raised, even if
	// the values happen to be equal. The avatar is then correct without any extra "reset" step.
	const bool bNewEntity = Entity != InEntity;
	if (bNewEntity)
	{
		Entity = InEntity;
		bSnapPose = true;
		OnVillagerAssigned(Visual.AppearanceSeed);
	}
	// Before the job: loading the new tool checks whether it is needed right now.
	CurrentAction = Visual.Action;
	if (bNewEntity || Job != Villager.Job)
	{
		Job = Villager.Job;
		OnJobChanged(Job);
	}
	// Before the carried load: ending an action hides the tool, which the load is shown in.
	if (bNewEntity || ActionSerial != Visual.ActionSerial)
	{
		ActionSerial = Visual.ActionSerial;
		OnActionChanged(Visual.Action, Visual.ActionDuration);
	}
	if (bNewEntity || CarriedQuantity != Villager.CarriedQuantity || CarriedResource != Villager.CarriedResource)
	{
		CarriedQuantity = Villager.CarriedQuantity;
		CarriedResource = Villager.CarriedResource;
		OnCarriedChanged(CarriedResource, CarriedQuantity);
	}
	PlayClip(Clip);
}

void ACropoutVillagerAvatar::PlayClip(UAnimSequence* Clip)
{
	if (!Clip || !AnimationVariables || (Clip == PlayedClip && !bSnapPose))
	{
		return;
	}
	// The type has to match the declared variable exactly, so the clip goes in as a plain object.
	const bool bBlendSet = VillagerAnimation->SetVariable(
		FUAFInputVariableReference::FromName(TEXT("BlendTime"), AnimationVariables), bSnapPose ? 0.f : AnimationBlendTime);
	const bool bClipSet = VillagerAnimation->SetVariable(
		FUAFInputVariableReference::FromName(TEXT("Animation"), AnimationVariables), TObjectPtr<UObject>(Clip));
	UE_CLOG(!bBlendSet || !bClipSet, LogCropoutMass, Warning, TEXT("%s cannot play %s: check the input variables of %s"),
		*GetName(), *Clip->GetName(), *AnimationVariables->GetName());
	PlayedClip = Clip;
	bSnapPose = false;
}

void ACropoutVillagerAvatar::StartAnimation()
{
	UMassActorSpawnerSubsystem* Spawner = UWorld::GetSubsystem<UMassActorSpawnerSubsystem>(GetWorld());
	if (Spawner && !Spawner->IsActorPoolingEnabled())
	{
		// Mass would destroy this actor in the middle of a frame, which crashes a running animation system (EndAnimation).
		UE_LOG(LogCropoutMass, Error, TEXT("%s is not animated: villagers need Mass actor pooling (mass.spawning.actorpooling 1)"), *GetName());
		return;
	}
	VillagerAnimation->RegisterComponent();
}

void ACropoutVillagerAvatar::PrepareForPooling_Implementation()
{
	bPooled = true;
	// Mass calls this while the frame's ticks are running. The animation system has one queued as well, and crashes if it is
	// gone by then (UE 5.9). So it ends after the last tick group.
	if (!EndAnimationHandle.IsValid())
	{
		EndAnimationHandle = FWorldDelegates::OnWorldPostActorTick.AddUObject(this, &ACropoutVillagerAvatar::EndAnimation);
	}
}

void ACropoutVillagerAvatar::EndAnimation(UWorld* TickedWorld, ELevelTick, float)
{
	if (TickedWorld != GetWorld())
	{
		return;
	}
	FWorldDelegates::OnWorldPostActorTick.Remove(EndAnimationHandle);
	EndAnimationHandle.Reset();
	if (VillagerAnimation->IsRegistered())
	{
		VillagerAnimation->UnregisterComponent(); // a hidden avatar must not cost anything
	}
	if (!bPooled)
	{
		StartAnimation(); // taken out of the pool again within the same frame
	}
}

void ACropoutVillagerAvatar::PrepareForGame_Implementation()
{
	bPooled = false;
	bSnapPose = true;
	// A new animation system, so that the clip begins at its first frame. The effects of the clip count on that.
	if (!EndAnimationHandle.IsValid() && !VillagerAnimation->IsRegistered())
	{
		StartAnimation();
	}
}

void ACropoutVillagerAvatar::CommandTo(AActor* Target)
{
	if (UCropoutVillagerSubsystem* Subsystem = UWorld::GetSubsystem<UCropoutVillagerSubsystem>(GetWorld()))
	{
		Subsystem->CommandVillager(this, Target);
	}
}
