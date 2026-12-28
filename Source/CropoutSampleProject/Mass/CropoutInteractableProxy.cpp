#include "Mass/CropoutInteractableProxy.h"
#include "Components/BoxComponent.h"
#include "Engine/CollisionProfile.h"

ACropoutInteractableProxy::ACropoutInteractableProxy()
{
	PrimaryActorTick.bCanEverTick = false;
	Box = CreateDefaultSubobject<UBoxComponent>(TEXT("Box"));
	RootComponent = Box;
	// Like the Box of BP_Interactable: only overlaps, so the player's collision sphere finds it. Blocks nothing, not the NavMesh.
	Box->SetCollisionProfileName(UCollisionProfile::DefaultProjectile_ProfileName);
	Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	Box->SetCollisionObjectType(ECC_WorldDynamic);
	Box->SetCollisionResponseToAllChannels(ECR_Overlap);
	Box->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
	Box->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	Box->SetGenerateOverlapEvents(true);
	Box->SetCanEverAffectNavigation(false);
	Box->SetHiddenInGame(true);
	SetActorEnableCollision(false);
	SetCanBeDamaged(false);
}

void ACropoutInteractableProxy::Show(const FMassEntityHandle InEntity, const FVector& Center, const FVector2D& HalfSize, const float HalfHeight,
	const float Yaw, const TArray<FName>& Labels)
{
	Entity = InEntity;
	Tags = Labels;
	Box->SetBoxExtent(FVector(HalfSize.X, HalfSize.Y, HalfHeight), /*bUpdateOverlaps*/false);
	SetActorLocationAndRotation(Center + FVector(0.0, 0.0, HalfHeight), FRotator(0.0, Yaw, 0.0), false, nullptr, ETeleportType::TeleportPhysics);
	SetActorEnableCollision(true);
}

void ACropoutInteractableProxy::Hide()
{
	Entity = FMassEntityHandle();
	Tags.Reset();
	SetActorEnableCollision(false);
}
