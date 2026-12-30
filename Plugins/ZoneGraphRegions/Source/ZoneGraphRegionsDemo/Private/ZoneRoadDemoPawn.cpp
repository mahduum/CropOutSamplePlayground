#include "ZoneRoadDemoPawn.h"
#include "Camera/CameraComponent.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(ZoneRoadDemoPawn)

AZoneRoadDemoPawn::AZoneRoadDemoPawn()
{
	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Camera"));
	RootComponent = Camera;
}
