#pragma once

#include "MassEntityQuery.h"
#include "MassProcessor.h"
#include "ZoneGraphRegionPortalProcessor.generated.h"

/** Puts agents that just entered the copy of a lane at a region border on the lane itself, in the same frame. */
UCLASS(MinimalAPI)
class UZoneGraphRegionPortalProcessor : public UMassProcessor
{
	GENERATED_BODY()

public:
	UZoneGraphRegionPortalProcessor();

protected:
	virtual void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
	virtual void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
	FMassEntityQuery EntityQuery;
};
