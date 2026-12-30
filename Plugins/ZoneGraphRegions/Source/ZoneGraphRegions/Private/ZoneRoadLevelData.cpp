#include "ZoneRoadLevelData.h"
#include "Components/SceneComponent.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(ZoneRoadLevelData)

AZoneRoadLevelData::AZoneRoadLevelData(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	PrimaryActorTick.bCanEverTick = false;
	SetCanBeDamaged(false);
	SetHidden(true);

	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent->SetMobility(EComponentMobility::Static);

#if WITH_EDITORONLY_DATA
	bIsSpatiallyLoaded = false;
#endif
}

bool AZoneRoadLevelData::IsSame(const FZoneRoadNetwork& OtherRoads, const TMap<FGuid, TSoftObjectPtr<AActor>>& OtherActors) const
{
	return RoadActors.OrderIndependentCompareEqual(OtherActors) && FZoneRoadNetwork::StaticStruct()->CompareScriptStruct(&Roads, &OtherRoads, PPF_None);
}

void AZoneRoadLevelData::SetRoads(const FZoneRoadNetwork& NewRoads, const TMap<FGuid, TSoftObjectPtr<AActor>>& NewActors)
{
	Modify();
	Roads = NewRoads;
	RoadActors = NewActors;
}
