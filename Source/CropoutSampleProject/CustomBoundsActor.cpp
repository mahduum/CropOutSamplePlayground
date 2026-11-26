// Fill out your copyright notice in the Description page of Project Settings.


#include "CustomBoundsActor.h"


// Sets default values
ACustomBoundsActor::ACustomBoundsActor()
{
	// Set this actor to call Tick() every frame.  You can turn this off to improve performance if you don't need it.
	PrimaryActorTick.bCanEverTick = true;
	ActiveBoundsActor = nullptr; // Falls back to own bounds until a builder assigns its active spawn.
}

// Called when the game starts or when spawned
void ACustomBoundsActor::BeginPlay()
{
	Super::BeginPlay();
	
}

// Called every frame
void ACustomBoundsActor::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
}

void ACustomBoundsActor::GetActorBounds(bool bOnlyCollidingComponents, FVector& Origin, FVector& BoxExtent,
	bool bIncludeFromChildActors) const
{
	// The active spawn can be destroyed while the builder is still alive (e.g. removed on overlap),
	// so never forward to an invalid actor, and never to ourselves (infinite recursion).
	if (IsValid(ActiveBoundsActor) && ActiveBoundsActor != this)
	{
		ActiveBoundsActor->GetActorBounds(bOnlyCollidingComponents, Origin, BoxExtent, bIncludeFromChildActors);
		return;
	}
	Super::GetActorBounds(bOnlyCollidingComponents, Origin, BoxExtent, bIncludeFromChildActors);
}

