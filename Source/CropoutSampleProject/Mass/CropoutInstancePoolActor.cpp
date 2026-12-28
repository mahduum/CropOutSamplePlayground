#include "Mass/CropoutInstancePoolActor.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"

ACropoutInstancePoolActor::ACropoutInstancePoolActor()
{
	PrimaryActorTick.bCanEverTick = false;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent->SetMobility(EComponentMobility::Static);
	SetCanBeDamaged(false);
}

UInstancedStaticMeshComponent* ACropoutInstancePoolActor::FindOrAddComponent(UStaticMesh* Mesh, const ECropoutPoolKind Kind, const bool bCastShadow)
{
	const FPoolKey Key{Mesh, Kind, bCastShadow};
	if (const int32* Index = ComponentByKey.Find(Key))
	{
		return Components[*Index];
	}

	UInstancedStaticMeshComponent* Component = NewObject<UInstancedStaticMeshComponent>(this, NAME_None, RF_Transient);
	// Static: the instances never move, which is what lighting and the NavMesh prefer. Instances may still be added and
	// removed at runtime, as with foliage.
	Component->SetMobility(EComponentMobility::Static);
	Component->SetStaticMesh(Mesh);
	Component->SetCastShadow(Kind != ECropoutPoolKind::NavBlocker && bCastShadow);

	switch (Kind)
	{
	case ECropoutPoolKind::Solid:
		// Same as the mesh of BP_Interactable: blocks traces and affects the NavMesh.
		Component->SetCollisionProfileName(UCollisionProfile::BlockAllDynamic_ProfileName);
		Component->SetGenerateOverlapEvents(false);
		Component->SetCanEverAffectNavigation(true);
		break;
	case ECropoutPoolKind::NavBlocker:
		// The NavMesh is built from collision geometry, so it needs collision. No trace may hit it, though: the player's cursor
		// and the bridge planner would hit an invisible box.
		Component->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		Component->SetCollisionResponseToAllChannels(ECR_Ignore);
		Component->SetGenerateOverlapEvents(false);
		Component->SetCanEverAffectNavigation(true);
		Component->SetHiddenInGame(true);
		break;
	case ECropoutPoolKind::Ghost:
		Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Component->SetGenerateOverlapEvents(false);
		Component->SetCanEverAffectNavigation(false);
		// The interactable materials have a dither parameter (used by the bridge planner): the same look as its alternatives.
		for (int32 Slot = 0; Slot < Mesh->GetStaticMaterials().Num(); ++Slot)
		{
			if (UMaterialInstanceDynamic* Material = Component->CreateDynamicMaterialInstance(Slot))
			{
				Material->SetScalarParameterValue(TEXT("DitherAlpha"), GhostDitherAlpha);
			}
		}
		break;
	}

	Component->SetupAttachment(RootComponent);
	Component->RegisterComponent();
	AddInstanceComponent(Component);

	const int32 Index = Components.Add(Component);
	ComponentKinds.Add(Kind);
	ComponentByKey.Add(Key, Index);
	return Component;
}

FCropoutInstanceRef ACropoutInstancePoolActor::Add(UStaticMesh* Mesh, const FTransform& Transform, const ECropoutPoolKind Kind, const bool bCastShadow)
{
	FCropoutInstanceRef Ref;
	if (!Mesh)
	{
		return Ref; // a stage without a mesh is simply not shown
	}
	UInstancedStaticMeshComponent* Component = FindOrAddComponent(Mesh, Kind, bCastShadow);
	Ref.Component = ComponentByKey.FindChecked(FPoolKey{Mesh, Kind, bCastShadow});
	Ref.Id = Component->AddInstanceById(Transform, /*bWorldSpace*/true);
	return Ref;
}

void ACropoutInstancePoolActor::Remove(FCropoutInstanceRef& Ref)
{
	if (Ref.IsValid() && Components.IsValidIndex(Ref.Component))
	{
		if (UInstancedStaticMeshComponent* Component = Components[Ref.Component])
		{
			if (Component->IsValidId(Ref.Id))
			{
				Component->RemoveInstanceById(Ref.Id);
			}
		}
	}
	Ref = FCropoutInstanceRef();
}

void ACropoutInstancePoolActor::Clear(const ECropoutPoolKind Kind)
{
	for (int32 Index = 0; Index < Components.Num(); ++Index)
	{
		if (ComponentKinds[Index] == Kind && Components[Index] && Components[Index]->GetInstanceCount() > 0)
		{
			Components[Index]->ClearInstances();
		}
	}
}
