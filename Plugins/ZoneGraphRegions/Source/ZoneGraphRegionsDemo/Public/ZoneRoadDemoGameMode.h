#pragma once

#include "GameFramework/GameModeBase.h"
#include "ZoneRoadDemoGameMode.generated.h"

/** Set the player controller class to a Blueprint of AZoneRoadDemoPlayerController. */
UCLASS()
class ZONEGRAPHREGIONSDEMO_API AZoneRoadDemoGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AZoneRoadDemoGameMode();
};
