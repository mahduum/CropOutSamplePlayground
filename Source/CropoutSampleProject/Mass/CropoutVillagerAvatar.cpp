#include "Mass/CropoutVillagerAvatar.h"
#include "Engine/World.h"
#include "Mass/CropoutVillagerSubsystem.h"

ACropoutVillagerAvatar::ACropoutVillagerAvatar()
{
	// One processor updates all avatars (UCropoutVillagerAvatarSyncProcessor), so none of them needs its own tick.
	PrimaryActorTick.bCanEverTick = false;
}

void ACropoutVillagerAvatar::SyncFromEntity(const FMassEntityHandle InEntity, const FTransform& EntityTransform, const float InSpeed,
	const FCropoutVillagerFragment& Villager, const FCropoutVillagerVisualFragment& Visual)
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
		OnVillagerAssigned(Visual.AppearanceSeed);
	}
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
}

void ACropoutVillagerAvatar::CommandTo(AActor* Target)
{
	if (UCropoutVillagerSubsystem* Subsystem = UWorld::GetSubsystem<UCropoutVillagerSubsystem>(GetWorld()))
	{
		Subsystem->CommandVillager(this, Target);
	}
}
