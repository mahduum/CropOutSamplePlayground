#pragma once

#include "GameFramework/Pawn.h"
#include "ZoneRoadDemoPawn.generated.h"

/** Only a camera. AZoneRoadDemoPlayerController moves it. */
UCLASS()
class ZONEGRAPHREGIONSDEMO_API AZoneRoadDemoPawn : public APawn
{
	GENERATED_BODY()

public:
	AZoneRoadDemoPawn();

private:
	UPROPERTY(VisibleAnywhere, Category = Camera)
	TObjectPtr<class UCameraComponent> Camera;
};
