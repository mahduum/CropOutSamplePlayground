#pragma once

#include "ZoneGraphData.h"
#include "ZoneGraphRegionData.generated.h"

/** Graph data of one region. Spawned, filled and destroyed by UZoneGraphRegionSubsystem, never saved. */
UCLASS(MinimalAPI, NotPlaceable, Transient)
class AZoneGraphRegionData : public AZoneGraphData
{
	GENERATED_BODY()

public:
	AZoneGraphRegionData(const FObjectInitializer& ObjectInitializer = FObjectInitializer::Get());

	void SetDrawingEnabled(const bool bEnabled) { bEnableDrawing = bEnabled; }
};
