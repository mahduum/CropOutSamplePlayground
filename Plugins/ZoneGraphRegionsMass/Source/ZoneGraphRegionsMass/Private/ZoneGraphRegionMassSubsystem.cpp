#include "ZoneGraphRegionMassSubsystem.h"
#include "Engine/World.h"
#include "MassCommonFragments.h"
#include "MassCrowdFragments.h"
#include "MassCrowdSubsystem.h"
#include "MassEntityManager.h"
#include "MassEntityQuery.h"
#include "MassEntityUtils.h"
#include "MassExecutionContext.h"
#include "MassLookAtFragments.h"
#include "MassNavigationFragments.h"
#include "MassSignalSubsystem.h"
#include "MassSignalTypes.h"
#include "MassStateTreeFragments.h"
#include "MassStateTreeSubsystem.h"
#include "MassZoneGraphNavigationFragments.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "Tasks/MassCrowdClaimWaitSlotTask.h"
#include "Tasks/MassZoneGraphPathFollowTask.h"
#include "ZoneGraphAnnotationSubsystem.h"
#include "ZoneGraphQuery.h"
#include "ZoneGraphRegionSubsystem.h"
#include "ZoneGraphRegionsMassSettings.h"
#include "ZoneGraphRegionsSettings.h"
#include "ZoneGraphSubsystem.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(ZoneGraphRegionMassSubsystem)

namespace UE::ZoneGraphRegions
{
/** Finds a lane for an agent that lost its own. */
class FLaneFinder
{
public:
	explicit FLaneFinder(const UZoneGraphSubsystem& InZoneGraph)
		: ZoneGraph(InZoneGraph)
	{
		const UZoneGraphRegionsSettings& Settings = *GetDefault<UZoneGraphRegionsSettings>();
		for (const FZoneGraphTag Tag : {Settings.PortalTag, Settings.ClosedLaneTag})
		{
			if (Tag.IsValid())
			{
				ExcludedTags.Add(Tag);
			}
		}
	}

	/** @return true if the agent can stay on its lane: it is still beside it, not before the start or after the end. */
	bool FindOnLane(const FZoneGraphLaneHandle Lane, const FVector& Position, const float Radius, FZoneGraphLaneLocation& OutLocation) const
	{
		const FZoneGraphStorage* Storage = ZoneGraph.GetZoneGraphStorage(Lane.DataHandle);
		float DistanceSquared = 0.0f;
		if (!Storage || !UE::ZoneGraph::Query::FindNearestLocationOnLane(*Storage, Lane, Position, Radius, OutLocation, DistanceSquared))
		{
			return false;
		}
		float Length = 0.0f;
		UE::ZoneGraph::Query::GetLaneLength(*Storage, Lane, Length);
		constexpr float EndTolerance = 1.0f;
		const bool bAtEnd = OutLocation.DistanceAlongLane < EndTolerance || OutLocation.DistanceAlongLane > Length - EndTolerance;
		return !bAtEnd || DistanceSquared <= FMath::Square(Storage->Lanes[Lane.Index].Width * 0.5f);
	}

	/** Lanes with a tag of the old lane come first, then those that lead where the agent was going, then the nearest. */
	bool FindNearest(const FVector& Position, const FVector& Forward, const FZoneGraphTagMask OldTags, FZoneGraphTagFilter Filter, const float Radius, FZoneGraphLaneLocation& OutLocation)
	{
		Filter.NotTags.Add(ExcludedTags);
		Lanes.Reset();
		ZoneGraph.FindOverlappingLanes(FBox::BuildAABB(Position, FVector(Radius)), Filter, Lanes);

		bool bFound = false;
		TTuple<bool, bool, float> BestScore;
		for (const FZoneGraphLaneHandle Lane : Lanes)
		{
			const FZoneGraphStorage& Storage = *ZoneGraph.GetZoneGraphStorage(Lane.DataHandle);
			FZoneGraphLaneLocation Location;
			float DistanceSquared = 0.0f;
			if (!UE::ZoneGraph::Query::FindNearestLocationOnLane(Storage, Lane, Position, Radius, Location, DistanceSquared))
			{
				continue;
			}
			const bool bOtherKind = OldTags != FZoneGraphTagMask::None && !Storage.Lanes[Lane.Index].Tags.ContainsAny(OldTags);
			const bool bOtherDirection = FVector::DotProduct(Location.Tangent, Forward) < 0.0;
			const TTuple<bool, bool, float> Score(bOtherKind, bOtherDirection, DistanceSquared);
			if (!bFound || Score < BestScore)
			{
				bFound = true;
				BestScore = Score;
				OutLocation = Location;
			}
		}
		return bFound;
	}

	/** @return true if an agent may still go from one lane to the other. */
	bool CanContinue(const FZoneGraphLaneHandle Lane, const FZoneGraphLaneHandle Next, const EZoneLaneLinkType LinkType)
	{
		const FZoneGraphStorage* Storage = ZoneGraph.GetZoneGraphStorage(Lane.DataHandle);
		if (!Storage || Next.DataHandle != Lane.DataHandle)
		{
			return false;
		}
		const FZoneGraphTag ClosedTag = GetDefault<UZoneGraphRegionsSettings>()->ClosedLaneTag;
		if (ClosedTag.IsValid() && Storage->Lanes[Next.Index].Tags.Contains(ClosedTag))
		{
			return false;
		}
		UE::ZoneGraph::Query::GetLinkedLanes(*Storage, Lane, LinkType, EZoneLaneLinkFlags::All, EZoneLaneLinkFlags::None, Links);
		return Links.ContainsByPredicate([Next](const FZoneGraphLinkedLane& Link) { return Link.DestLane == Next; });
	}

private:
	const UZoneGraphSubsystem& ZoneGraph;
	FZoneGraphTagMask ExcludedTags = FZoneGraphTagMask::None;
	TArray<FZoneGraphLaneHandle> Lanes;
	TArray<FZoneGraphLinkedLane> Links;
};

/** Updates the lanes that tasks keep in their properties: everything of type FMassZoneGraphTargetLocation or FZoneGraphLaneHandle. */
class FTaskLaneUpdater
{
public:
	template <typename UpdateTargetType, typename UpdateLaneType>
	void Update(FStateTreeInstanceData& InstanceData, UpdateTargetType&& UpdateTarget, UpdateLaneType&& UpdateLane)
	{
		for (int32 Index = 0; Index < InstanceData.Num(); ++Index)
		{
			if (InstanceData.IsObject(Index))
			{
				continue;
			}
			const FStructView Struct = InstanceData.GetMutableStruct(Index);
			if (!Struct.IsValid())
			{
				continue;
			}
			const FLaneProperties& Properties = FindProperties(Struct.GetScriptStruct());
			for (const FStructProperty* Property : Properties.Targets)
			{
				UpdateTarget(*Property->ContainerPtrToValuePtr<FMassZoneGraphTargetLocation>(Struct.GetMemory()));
			}
			for (const FStructProperty* Property : Properties.Lanes)
			{
				UpdateLane(*Property->ContainerPtrToValuePtr<FZoneGraphLaneHandle>(Struct.GetMemory()));
			}
			if (Struct.GetScriptStruct() == FMassCrowdClaimWaitSlotTaskInstanceData::StaticStruct())
			{
				// The crowd forgot who waits where with the old region, so there is nothing to give back
				Struct.Get<FMassCrowdClaimWaitSlotTaskInstanceData>().AcquiredLane.Reset();
			}
		}
	}

private:
	struct FLaneProperties
	{
		TArray<const FStructProperty*, TInlineAllocator<1>> Targets;
		TArray<const FStructProperty*, TInlineAllocator<1>> Lanes;
	};

	const FLaneProperties& FindProperties(const UScriptStruct* Struct)
	{
		if (const FLaneProperties* Known = PropertiesOfStruct.Find(Struct))
		{
			return *Known;
		}
		FLaneProperties& Properties = PropertiesOfStruct.Add(Struct);
		for (const FStructProperty* Property : TFieldRange<FStructProperty>(Struct))
		{
			if (Property->Struct == FMassZoneGraphTargetLocation::StaticStruct())
			{
				Properties.Targets.Add(Property);
			}
			else if (Property->Struct == FZoneGraphLaneHandle::StaticStruct())
			{
				Properties.Lanes.Add(Property);
			}
		}
		return Properties;
	}

	TMap<const UScriptStruct*, FLaneProperties> PropertiesOfStruct;
};

/**
 * Ends a path where the agent is now, so that its behaviour asks for a new one. The task succeeds if the agent was only walking along,
 * and fails if it was on its way to a certain place.
 */
static void EndPath(FMassZoneGraphShortPathFragment& Path, const FMassZoneGraphLaneLocationFragment& Location, const FVector& Position, const FVector& Forward, const bool bHadGoal)
{
	Path.NextLaneHandle.Reset();
	Path.NextExitLinkType = EZoneLaneLinkType::None;
#if WITH_MASSGAMEPLAY_DEBUG
	Path.DebugLaneHandle = Location.LaneHandle; // path following compares them
#endif
	if (Path.IsDone())
	{
		return;
	}

	FMassZoneGraphPathPoint Point;
	Point.Position = Position;
	Point.Tangent = FMassSnorm8Vector2D(FVector2D(Forward));
	Point.DistanceAlongLane = FMassInt16Real10(Location.DistanceAlongLane);
	Point.Distance = FMassInt16Real(0.0f);
	Point.bOffLane = false;
	Point.bIsLaneExtrema = false;
	Path.Points[0] = Point;
	Path.Points[1] = Point;
	Path.NumPoints = 2;
	Path.ProgressDistance = 1.0f; // behind the last point
	Path.bPartialResult = bHadGoal; // then the task tries to go on, but its lane is not the one of the agent
}
}

bool UZoneGraphRegionMassSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UZoneGraphRegionMassSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	if (UZoneGraphRegionSubsystem* Regions = Collection.InitializeDependency<UZoneGraphRegionSubsystem>())
	{
		PrePublishHandle = Regions->OnPrePublish.AddUObject(this, &UZoneGraphRegionMassSubsystem::OnPrePublish);
		PublishedHandle = Regions->OnPublished.AddUObject(this, &UZoneGraphRegionMassSubsystem::OnPublished);
	}
}

void UZoneGraphRegionMassSubsystem::Deinitialize()
{
	if (UZoneGraphRegionSubsystem* Regions = UWorld::GetSubsystem<UZoneGraphRegionSubsystem>(GetWorld()))
	{
		Regions->OnPrePublish.Remove(PrePublishHandle);
		Regions->OnPublished.Remove(PublishedHandle);
	}
	Super::Deinitialize();
}

void UZoneGraphRegionMassSubsystem::OnPrePublish()
{
	const FMassEntityManager* EntityManager = UE::Mass::Utils::GetEntityManager(GetWorld());
	checkf(!EntityManager || !EntityManager->IsProcessing(), TEXT("Regions cannot be published while Mass processors run. Call Flush at another time."));

	// Events that wait for the next tick hold lane handles that are about to be out of date
	if (UTickableWorldSubsystem* Annotations = UWorld::GetSubsystem<UZoneGraphAnnotationSubsystem>(GetWorld()))
	{
		Annotations->Tick(0.0f);
	}
}

void UZoneGraphRegionMassSubsystem::OnPublished(const FZoneGraphRegionPublish& Publish)
{
	using namespace UE::ZoneGraphRegions;
	TRACE_CPUPROFILER_EVENT_SCOPE(ZoneGraphRegions_UpdateAgents);

	LastStats = FZoneGraphRegionAgentStats();
	FMassEntityManager* EntityManager = UE::Mass::Utils::GetEntityManager(GetWorld());
	const UZoneGraphSubsystem* ZoneGraph = UWorld::GetSubsystem<UZoneGraphSubsystem>(GetWorld());
	UMassCrowdSubsystem* Crowd = UWorld::GetSubsystem<UMassCrowdSubsystem>(GetWorld());
	if (!EntityManager || !ZoneGraph)
	{
		return;
	}

	FMassEntityQuery Query(EntityManager->AsShared());
	Query.AddRequirement<FMassZoneGraphLaneLocationFragment>(EMassFragmentAccess::ReadWrite);
	Query.AddRequirement<FTransformFragment>(EMassFragmentAccess::ReadOnly);
	Query.AddRequirement<FMassMoveTargetFragment>(EMassFragmentAccess::ReadOnly, EMassFragmentPresence::Optional);
	Query.AddRequirement<FMassZoneGraphShortPathFragment>(EMassFragmentAccess::ReadWrite, EMassFragmentPresence::Optional);
	Query.AddRequirement<FMassZoneGraphPathRequestFragment>(EMassFragmentAccess::ReadWrite, EMassFragmentPresence::Optional);
	Query.AddRequirement<FMassZoneGraphCachedLaneFragment>(EMassFragmentAccess::ReadWrite, EMassFragmentPresence::Optional);
	Query.AddRequirement<FMassLookAtTrajectoryFragment>(EMassFragmentAccess::ReadWrite, EMassFragmentPresence::Optional);
	Query.AddRequirement<FMassCrowdLaneTrackingFragment>(EMassFragmentAccess::ReadWrite, EMassFragmentPresence::Optional);
	Query.AddRequirement<FMassStateTreeInstanceFragment>(EMassFragmentAccess::ReadOnly, EMassFragmentPresence::Optional);
	Query.AddConstSharedRequirement<FMassZoneGraphNavigationParameters>(EMassFragmentPresence::Optional);

	UMassStateTreeSubsystem* StateTrees = UWorld::GetSubsystem<UMassStateTreeSubsystem>(GetWorld());
	const float ReturnRadius = GetDefault<UZoneGraphRegionsMassSettings>()->ReturnRadius;
	FLaneFinder Finder(*ZoneGraph);
	FTaskLaneUpdater TaskUpdater;
	TArray<FMassEntityHandle> MovedEntities;
	FMassExecutionContext ExecutionContext(*EntityManager);
	Query.ForEachEntityChunk(ExecutionContext, [&](FMassExecutionContext& Context)
	{
		const TArrayView<FMassZoneGraphLaneLocationFragment> Locations = Context.GetMutableFragmentView<FMassZoneGraphLaneLocationFragment>();
		const TConstArrayView<FTransformFragment> Transforms = Context.GetFragmentView<FTransformFragment>();
		const TConstArrayView<FMassMoveTargetFragment> MoveTargets = Context.GetFragmentView<FMassMoveTargetFragment>();
		const TArrayView<FMassZoneGraphShortPathFragment> Paths = Context.GetMutableFragmentView<FMassZoneGraphShortPathFragment>();
		const TArrayView<FMassZoneGraphPathRequestFragment> Requests = Context.GetMutableFragmentView<FMassZoneGraphPathRequestFragment>();
		const TArrayView<FMassZoneGraphCachedLaneFragment> CachedLanes = Context.GetMutableFragmentView<FMassZoneGraphCachedLaneFragment>();
		const TArrayView<FMassLookAtTrajectoryFragment> Trajectories = Context.GetMutableFragmentView<FMassLookAtTrajectoryFragment>();
		const TArrayView<FMassCrowdLaneTrackingFragment> Trackings = Context.GetMutableFragmentView<FMassCrowdLaneTrackingFragment>();
		const TConstArrayView<FMassStateTreeInstanceFragment> StateTreeInstances = Context.GetFragmentView<FMassStateTreeInstanceFragment>();
		const FMassZoneGraphNavigationParameters* SharedParameters = Context.GetConstSharedFragmentPtr<FMassZoneGraphNavigationParameters>();
		const FMassZoneGraphNavigationParameters Parameters = SharedParameters ? *SharedParameters : FMassZoneGraphNavigationParameters();

		for (FMassExecutionContext::FEntityIterator EntityIt = Context.CreateEntityIterator(); EntityIt; ++EntityIt)
		{
			FMassZoneGraphLaneLocationFragment& Location = Locations[EntityIt];
			const FZoneGraphLaneHandle OldLane = Location.LaneHandle;
			FZoneGraphLaneHandle NewLane;
			const EZoneLaneFate Fate = Publish.FindLane(OldLane, NewLane);
			FStateTreeInstanceData* TaskData = StateTrees && !StateTreeInstances.IsEmpty() ? StateTrees->GetInstanceData(StateTreeInstances[EntityIt].InstanceHandle) : nullptr;
			const auto UpdateLane = [&Publish](FZoneGraphLaneHandle& Lane) { Publish.FindLane(FZoneGraphLaneHandle(Lane), Lane); };

			if (Fate == EZoneLaneFate::Kept)
			{
				++LastStats.Kept;
				Location.LaneHandle = NewLane;
				const auto UpdateNext = [&](FZoneGraphLaneHandle& Next, EZoneLaneLinkType& LinkType)
				{
					if (Next.IsValid())
					{
						UpdateLane(Next);
						if (!Next.IsValid() || !Finder.CanContinue(NewLane, Next, LinkType))
						{
							Next.Reset();
							LinkType = EZoneLaneLinkType::None;
						}
					}
				};
				if (!Paths.IsEmpty())
				{
					UpdateNext(Paths[EntityIt].NextLaneHandle, Paths[EntityIt].NextExitLinkType);
#if WITH_MASSGAMEPLAY_DEBUG
					Paths[EntityIt].DebugLaneHandle = NewLane;
#endif
				}
				if (!Requests.IsEmpty())
				{
					UpdateNext(Requests[EntityIt].PathRequest.NextLaneHandle, Requests[EntityIt].PathRequest.NextExitLinkType);
				}
				if (!CachedLanes.IsEmpty() && CachedLanes[EntityIt].LaneHandle == OldLane)
				{
					CachedLanes[EntityIt].LaneHandle = NewLane;
				}
				if (!Trajectories.IsEmpty() && Trajectories[EntityIt].LaneHandle == OldLane)
				{
					Trajectories[EntityIt].LaneHandle = NewLane;
				}
				if (TaskData)
				{
					TaskUpdater.Update(*TaskData, [&](FMassZoneGraphTargetLocation& Target)
					{
						UpdateLane(Target.LaneHandle);
						if (Target.LaneHandle == NewLane)
						{
							UpdateNext(Target.NextLaneHandle, Target.NextExitLinkType);
						}
						else
						{
							Target.NextLaneHandle.Reset();
							Target.NextExitLinkType = EZoneLaneLinkType::None;
						}
					}, UpdateLane);
				}
			}
			else if (Fate != EZoneLaneFate::Untouched || !OldLane.IsValid())
			{
				const FTransform& Transform = Transforms[EntityIt].GetTransform();
				const FVector Position = Transform.GetLocation();
				const FVector Forward = MoveTargets.IsEmpty() ? Transform.GetUnitAxis(EAxis::X) : MoveTargets[EntityIt].Forward;
				const FZoneGraphTagMask OldTags = Publish.GetOldTags(OldLane);
				FZoneGraphLaneLocation Found;
				if ((Fate == EZoneLaneFate::Changed && Finder.FindOnLane(NewLane, Position, Parameters.QueryRadius, Found))
					|| Finder.FindNearest(Position, Forward, OldTags, Parameters.LaneFilter, Parameters.QueryRadius, Found)
					|| (ReturnRadius > Parameters.QueryRadius && Finder.FindNearest(Position, Forward, OldTags, Parameters.LaneFilter, ReturnRadius, Found)))
				{
					++LastStats.Moved;
					Location.LaneHandle = Found.LaneHandle;
					Location.DistanceAlongLane = Found.DistanceAlongLane;
					ZoneGraph->GetLaneLength(Found.LaneHandle, Location.LaneLength);
					MovedEntities.Add(Context.GetEntity(EntityIt));
				}
				else
				{
					// The tasks of the engine fail without a lane, but a handle that is out of date can stop the game
					++LastStats.Lost;
					Location = FMassZoneGraphLaneLocationFragment();
				}

				if (!Paths.IsEmpty())
				{
					const bool bHadGoal = !Requests.IsEmpty() && Requests[EntityIt].PathRequest.bIsEndOfPathPositionSet;
					EndPath(Paths[EntityIt], Location, MoveTargets.IsEmpty() ? Position : MoveTargets[EntityIt].Center, Forward, bHadGoal);
				}
				if (!Requests.IsEmpty())
				{
					Requests[EntityIt].PathRequest.NextLaneHandle.Reset();
					Requests[EntityIt].PathRequest.NextExitLinkType = EZoneLaneLinkType::None;
				}
				if (!CachedLanes.IsEmpty())
				{
					CachedLanes[EntityIt].Reset();
					++CachedLanes[EntityIt].CacheID; // avoidance forgets the edges of the old lane
				}
				if (!Trajectories.IsEmpty())
				{
					Trajectories[EntityIt].Reset();
					Trajectories[EntityIt].LaneHandle.Reset();
				}
				if (TaskData)
				{
					// Distances and next lanes of the old lane mean nothing on the new one
					TaskUpdater.Update(*TaskData, [](FMassZoneGraphTargetLocation& Target)
					{
						Target.LaneHandle.Reset();
						Target.NextLaneHandle.Reset();
						Target.NextExitLinkType = EZoneLaneLinkType::None;
					}, UpdateLane);
				}
			}

			// The crowd forgot its counts with the old regions. Its own update cannot go from one region to another.
			if (Crowd && !Trackings.IsEmpty())
			{
				FZoneGraphLaneHandle& Tracked = Trackings[EntityIt].TrackedLaneHandle;
				const bool bForgotten = Tracked.IsValid() && Publish.SwapOfOldHandle.Contains(Tracked.DataHandle);
				if (bForgotten || Location.LaneHandle != OldLane)
				{
					const FMassEntityHandle Entity = Context.GetEntity(EntityIt);
					if (Tracked.IsValid() && !bForgotten)
					{
						Crowd->OnEntityLaneChanged(Entity, Tracked, FZoneGraphLaneHandle());
					}
					Tracked = Location.LaneHandle;
					Crowd->OnEntityLaneChanged(Entity, FZoneGraphLaneHandle(), Tracked);
				}
			}
		}
	});

	// Wakes up the behaviour
	UMassSignalSubsystem* Signals = UWorld::GetSubsystem<UMassSignalSubsystem>(GetWorld());
	if (Signals && !MovedEntities.IsEmpty())
	{
		Signals->SignalEntities(UE::Mass::Signals::CurrentLaneChanged, MovedEntities);
	}
}
