#include "Mass/CropoutAccessPointComponent.h"

UCropoutAccessPointComponent::UCropoutAccessPointComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	ArrowColor = FColor(255, 170, 0);
	ArrowSize = 0.75f;
	bHiddenInGame = true;
	SetCollisionEnabled(ECollisionEnabled::NoCollision);
}
