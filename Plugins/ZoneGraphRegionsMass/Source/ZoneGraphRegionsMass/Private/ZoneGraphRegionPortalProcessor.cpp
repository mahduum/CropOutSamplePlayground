#include "ZoneGraphRegionPortalProcessor.h"
#include "Engine/World.h"
#include "MassCommonTypes.h"
#include "MassCrowdFragments.h"
#include "MassCrowdSubsystem.h"
#include "MassExecutionContext.h"
#include "MassZoneGraphNavigationFragments.h"
#include "MassZoneGraphNavigationProcessors.h"
#include "ZoneGraphRegionSubsystem.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(ZoneGraphRegionPortalProcessor)

UZoneGraphRegionPortalProcessor::UZoneGraphRegionPortalProcessor()
	: EntityQuery(*this)
{
	ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::AllNetModes);
	ExecutionOrder.ExecuteInGroup = UE::Mass::ProcessorGroupNames::Tasks;
	ExecutionOrder.ExecuteAfter.Add(UMassZoneGraphPathFollowProcessor::StaticClass()->GetFName());
	ExecutionOrder.ExecuteBefore.Add(UE::Mass::ProcessorGroupNames::Avoidance);
}

void UZoneGraphRegionPortalProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager)
{
	EntityQuery.AddRequirement<FMassZoneGraphLaneLocationFragment>(EMassFragmentAccess::ReadWrite);
	EntityQuery.AddRequirement<FMassCrowdLaneTrackingFragment>(EMassFragmentAccess::ReadWrite, EMassFragmentPresence::Optional);
	EntityQuery.AddSubsystemRequirement<UZoneGraphRegionSubsystem>(EMassFragmentAccess::ReadOnly);
	EntityQuery.AddSubsystemRequirement<UMassCrowdSubsystem>(EMassFragmentAccess::ReadWrite);
}

void UZoneGraphRegionPortalProcessor::Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context)
{
	// Not every world has regions, for example that of the editor
	if (!UWorld::GetSubsystem<UZoneGraphRegionSubsystem>(EntityManager.GetWorld()))
	{
		return;
	}

	EntityQuery.ForEachEntityChunk(Context, [](FMassExecutionContext& Context)
	{
		const UZoneGraphRegionSubsystem& Regions = Context.GetSubsystemChecked<UZoneGraphRegionSubsystem>();
		UMassCrowdSubsystem& Crowd = Context.GetMutableSubsystemChecked<UMassCrowdSubsystem>();
		const TArrayView<FMassZoneGraphLaneLocationFragment> Locations = Context.GetMutableFragmentView<FMassZoneGraphLaneLocationFragment>();
		const TArrayView<FMassCrowdLaneTrackingFragment> Trackings = Context.GetMutableFragmentView<FMassCrowdLaneTrackingFragment>();

		for (FMassExecutionContext::FEntityIterator EntityIt = Context.CreateEntityIterator(); EntityIt; ++EntityIt)
		{
			FMassZoneGraphLaneLocationFragment& Location = Locations[EntityIt];
			if (!Regions.ResolvePortal(Location.LaneHandle, Location.DistanceAlongLane, Location.LaneLength) || Trackings.IsEmpty())
			{
				continue;
			}

			// The crowd looks up both lanes in the region of the first one, so leaving and entering are two steps
			const FMassEntityHandle Entity = Context.GetEntity(EntityIt);
			FZoneGraphLaneHandle& Tracked = Trackings[EntityIt].TrackedLaneHandle;
			Crowd.OnEntityLaneChanged(Entity, Tracked, FZoneGraphLaneHandle());
			Crowd.OnEntityLaneChanged(Entity, FZoneGraphLaneHandle(), Location.LaneHandle);
			Tracked = Location.LaneHandle;
		}
	});
}
