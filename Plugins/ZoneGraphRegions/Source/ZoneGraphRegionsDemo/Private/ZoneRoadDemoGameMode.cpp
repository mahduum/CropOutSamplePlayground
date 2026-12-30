#include "ZoneRoadDemoGameMode.h"
#include "ZoneRoadDemoHUD.h"
#include "ZoneRoadDemoPawn.h"
#include "ZoneRoadDemoPlayerController.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(ZoneRoadDemoGameMode)

AZoneRoadDemoGameMode::AZoneRoadDemoGameMode()
{
	DefaultPawnClass = AZoneRoadDemoPawn::StaticClass();
	PlayerControllerClass = AZoneRoadDemoPlayerController::StaticClass();
	HUDClass = AZoneRoadDemoHUD::StaticClass();
}
