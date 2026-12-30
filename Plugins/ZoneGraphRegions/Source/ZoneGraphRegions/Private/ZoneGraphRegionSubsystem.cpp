#include "ZoneGraphRegionSubsystem.h"
#include "Engine/World.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "UObject/UObjectGlobals.h"
#include "ZoneGraphQuery.h"
#include "ZoneGraphRegionData.h"
#include "ZoneGraphRegionsSettings.h"
#include "ZoneGraphSettings.h"
#include "ZoneGraphSubsystem.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(ZoneGraphRegionSubsystem)

namespace UE::ZoneGraphRegions
{
/** The ZoneGraph subsystem stops the game when a slot was used 65,534 times. A slot is given up before. */
constexpr uint16 MaxSlotGeneration = 65000;
}

EZoneLaneFate FZoneGraphRegionPublish::FindLane(const FZoneGraphLaneHandle OldLane, FZoneGraphLaneHandle& OutLane) const
{
	OutLane = OldLane;
	const int32* SwapIndex = OldLane.IsValid() ? SwapOfOldHandle.Find(OldLane.DataHandle) : nullptr;
	if (!SwapIndex)
	{
		return EZoneLaneFate::Untouched;
	}

	const FZoneGraphRegionSwap& Swap = Swaps[*SwapIndex];
	const FZoneGraphRegionTable& OldTable = Swap.OldTable;
	OutLane.Reset();
	if (OldTable.LaneKeys.IsValidIndex(OldLane.Index))
	{
		const FZoneGraphLaneHandle NewLane = Subsystem->FindLane(OldTable.LaneKeys[OldLane.Index]);
		const FZoneGraphRegionTable* NewTable = NewLane.IsValid() ? Subsystem->FindTable(NewLane.DataHandle) : nullptr;
		if (!NewTable)
		{
			return EZoneLaneFate::Removed;
		}
		OutLane = NewLane;
		return NewTable->LaneHashes[NewLane.Index] == OldTable.LaneHashes[OldLane.Index] ? EZoneLaneFate::Kept : EZoneLaneFate::Changed;
	}

	// A portal is replaced by the portal to the same end of the same lane
	const int32 PortalIndex = OldLane.Index - OldTable.LaneKeys.Num();
	if (OldTable.Portals.IsValidIndex(PortalIndex))
	{
		if (const FZoneGraphRegionTable* NewTable = Subsystem->FindTable(Swap.NewHandle))
		{
			const int32 NewIndex = NewTable->Portals.Find(OldTable.Portals[PortalIndex]);
			if (NewIndex != INDEX_NONE)
			{
				OutLane = FZoneGraphLaneHandle(NewTable->LaneKeys.Num() + NewIndex, Swap.NewHandle);
				return EZoneLaneFate::Kept;
			}
		}
	}
	return EZoneLaneFate::Removed;
}

FZoneGraphTagMask FZoneGraphRegionPublish::GetOldTags(const FZoneGraphLaneHandle OldLane) const
{
	const int32* SwapIndex = SwapOfOldHandle.Find(OldLane.DataHandle);
	const TArray<FZoneGraphTagMask>* Tags = SwapIndex ? &Swaps[*SwapIndex].OldTable.LaneTags : nullptr;
	return Tags && Tags->IsValidIndex(OldLane.Index) ? (*Tags)[OldLane.Index] : FZoneGraphTagMask::None;
}

bool UZoneGraphRegionSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UZoneGraphRegionSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Collection.InitializeDependency<UZoneGraphSubsystem>();
	Super::Initialize(Collection);

	// The only moment in a frame at which no processor and no tick reads the graph. It also comes while the game is paused.
	TickStartHandle = FWorldDelegates::OnWorldTickStart.AddUObject(this, &UZoneGraphRegionSubsystem::OnWorldTickStart);

#if WITH_EDITOR
	PreSettingsChangedHandle = FCoreUObjectDelegates::OnPreObjectPropertyChanged.AddUObject(this, &UZoneGraphRegionSubsystem::OnPreSettingsChanged);
	SettingsChangedHandle = FCoreUObjectDelegates::OnObjectPropertyChanged.AddUObject(this, &UZoneGraphRegionSubsystem::OnSettingsChanged);
#endif
}

void UZoneGraphRegionSubsystem::Deinitialize()
{
	FWorldDelegates::OnWorldTickStart.Remove(TickStartHandle);
#if WITH_EDITOR
	FCoreUObjectDelegates::OnPreObjectPropertyChanged.Remove(PreSettingsChangedHandle);
	FCoreUObjectDelegates::OnObjectPropertyChanged.Remove(SettingsChangedHandle);
#endif

	// The task works on members of this object
	if (Task.IsValid())
	{
		Task.Wait();
		Task = {};
	}
	Super::Deinitialize();
}

#if WITH_EDITOR
static bool IsGraphSettings(const UObject* Object)
{
	return Object && (Object->IsA<UZoneGraphSettings>() || Object->IsA<UZoneGraphRegionsSettings>());
}

void UZoneGraphRegionSubsystem::OnPreSettingsChanged(UObject* Object, const FEditPropertyChain& PropertyChain)
{
	// The engine reads its settings while it tessellates
	if (IsGraphSettings(Object) && Task.IsValid())
	{
		Task.Wait();
	}
}

void UZoneGraphRegionSubsystem::OnSettingsChanged(UObject* Object, FPropertyChangedEvent& Event)
{
	if (IsGraphSettings(Object))
	{
		RebuildAll();
	}
}
#endif

void UZoneGraphRegionSubsystem::SetLaneClosed(const FZoneLaneKey& Lane, const bool bClosed)
{
	const FZoneGraphTag ClosedTag = GetDefault<UZoneGraphRegionsSettings>()->ClosedLaneTag;
	if (!ClosedTag.IsValid())
	{
		UE_LOGF(LogZoneGraphRegions, Warning, "Lanes cannot be closed: set the closed lane tag in the project settings of Zone Graph Regions.");
		return;
	}
	FZoneLaneTagChange Change = Network.GetLaneTags(Lane);
	if (bClosed)
	{
		Change.Added.Add(ClosedTag);
	}
	else
	{
		Change.Added.Remove(ClosedTag);
	}
	Network.SetLaneTags(Lane, Change);
}

void UZoneGraphRegionSubsystem::SetNetwork(const FZoneRoadNetwork& NewNetwork)
{
	// Roads that only exist in one of the two networks have changed as well
	Network.MarkAllChanged();
	const TArray<FZoneRoadId> OldRoads = Network.TakeChanges();
	Network = NewNetwork;
	Network.MarkAllChanged();
	Network.MarkChanged(OldRoads);
}

void UZoneGraphRegionSubsystem::OnWorldTickStart(UWorld* World, ELevelTick TickType, float DeltaSeconds)
{
	if (World != GetWorld())
	{
		return;
	}
	if (Task.IsValid())
	{
		if (!Task.IsCompleted())
		{
			return;
		}
		FZoneGraphRegionBuildResult Result = MoveTemp(Task.GetResult());
		Task = {};
		Publish(MoveTemp(Result));
	}
	if (bRebuildAll || Network.HasChanges())
	{
		StartBuild();
	}
}

void UZoneGraphRegionSubsystem::StartBuild()
{
	check(!Task.IsValid());
	if (!bWarnedAboutTags && !GetDefault<UZoneGraphRegionsSettings>()->PortalTag.IsValid())
	{
		bWarnedAboutTags = true;
		UE_LOGF(LogZoneGraphRegions, Warning, "The portal tag is not set in the project settings of Zone Graph Regions: searches will also find the copies of lanes at region borders.");
	}
	FZoneGraphRegionBuildInput Input = FZoneGraphRegionBuildInput::Take(Network);
	Input.bRebuildAll = bRebuildAll;
	bRebuildAll = false;
	Task = UE::Tasks::Launch(TEXT("ZoneGraphRegions.Build"), [this, Input = MoveTemp(Input)] { return Builder.Build(Input); });
}

void UZoneGraphRegionSubsystem::Flush()
{
	check(IsInGameThread());
	while (IsBuilding())
	{
		if (!Task.IsValid())
		{
			StartBuild();
		}
		FZoneGraphRegionBuildResult Result = MoveTemp(Task.GetResult()); // waits
		Task = {};
		Publish(MoveTemp(Result));
	}
}

void UZoneGraphRegionSubsystem::RemoveRegionData(UZoneGraphSubsystem& ZoneGraph, FPublishedRegion& Region, const bool bDestroy)
{
	if (Region.Handle.IsValid()) // the index of an invalid handle is that of the first slot
	{
		RegionOfSlot.Remove(Region.Handle.Index);
	}
	AZoneGraphRegionData* Data = Region.Data.Get();
	if (Data && Data->IsRegistered())
	{
		ZoneGraph.UnregisterZoneGraphData(*Data);
		if (Region.Handle.Generation >= UE::ZoneGraphRegions::MaxSlotGeneration)
		{
			// An empty actor takes the worn out slot, because it is the next one the subsystem gives away
			FActorSpawnParameters SpawnParameters;
			SpawnParameters.ObjectFlags |= RF_Transient;
			GetWorld()->SpawnActor<AZoneGraphRegionData>(SpawnParameters);
		}
	}
	if (Data && bDestroy)
	{
		Data->Destroy();
		Region.Data = nullptr;
	}
	Region.Handle.Reset();
}

void UZoneGraphRegionSubsystem::Publish(FZoneGraphRegionBuildResult&& Result)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(ZoneGraphRegions_Publish);
	check(IsInGameThread());

	LastBuildStats = Result.Stats;
	UWorld* World = GetWorld();
	UZoneGraphSubsystem* ZoneGraph = UWorld::GetSubsystem<UZoneGraphSubsystem>(World);
	if (Result.Regions.IsEmpty() || !ZoneGraph)
	{
		return;
	}

	OnPrePublish.Broadcast();

	FZoneGraphRegionPublish Event;
	Event.Subsystem = this;
	Event.Stats = Result.Stats;

	// Take away all old regions first, so that no listener sees one lane twice
	for (FZoneGraphBuiltRegion& Built : Result.Regions)
	{
		if (Built.Region >= Regions.Num())
		{
			Regions.SetNum(Built.Region + 1);
		}
		FPublishedRegion& Region = Regions[Built.Region];
		FZoneGraphRegionSwap& Swap = Event.Swaps.AddDefaulted_GetRef();
		Swap.OldHandle = Region.Handle;
		if (Region.Handle.IsValid())
		{
			Event.SwapOfOldHandle.Add(Region.Handle, Event.Swaps.Num() - 1);
		}
		for (const FZoneLaneKey& Key : Region.Table.LaneKeys)
		{
			LaneOfKey.Remove(Key);
		}
		Swap.OldTable = MoveTemp(Region.Table);
		Region.Table = FZoneGraphRegionTable();
		RemoveRegionData(*ZoneGraph, Region, Built.Storage.Lanes.IsEmpty());
	}

	const bool bDraw = GetDefault<UZoneGraphRegionsSettings>()->bDrawRegions;
	for (int32 Index = 0; Index < Result.Regions.Num(); ++Index)
	{
		FZoneGraphBuiltRegion& Built = Result.Regions[Index];
		if (Built.Storage.Lanes.IsEmpty())
		{
			continue;
		}
		FPublishedRegion& Region = Regions[Built.Region];
		AZoneGraphRegionData* Data = Region.Data.Get();
		if (!Data)
		{
			FActorSpawnParameters SpawnParameters;
			SpawnParameters.ObjectFlags |= RF_Transient;
			Data = World->SpawnActor<AZoneGraphRegionData>(SpawnParameters);
			if (!ensureMsgf(Data, TEXT("The graph data of a region could not be spawned.")))
			{
				continue;
			}
			Region.Data = Data;

			// It registered itself while it was empty, and listeners size their tables at that moment
			if (Data->IsRegistered())
			{
				ZoneGraph->UnregisterZoneGraphData(*Data);
			}
		}

		{
			FScopeLock Lock(&Data->GetStorageLock()); // it may be drawn
			Data->GetStorageMutable() = MoveTemp(Built.Storage);
		}
		Region.Handle = ZoneGraph->RegisterZoneGraphData(*Data);
		Region.Table = MoveTemp(Built.Table);
		RegionOfSlot.Add(Region.Handle.Index, Built.Region);
		for (int32 Lane = 0; Lane < Region.Table.LaneKeys.Num(); ++Lane)
		{
			LaneOfKey.Add(Region.Table.LaneKeys[Lane], FZoneGraphLaneHandle(Lane, Region.Handle));
		}
		Event.Swaps[Index].NewHandle = Region.Handle;

		if (bDraw || Data->IsDrawingEnabled())
		{
			Data->SetDrawingEnabled(bDraw);
			Data->UpdateDrawing();
		}
	}

	OnPublished.Broadcast(Event);
	OnRegionsChanged.Broadcast();
}

FZoneGraphLaneHandle UZoneGraphRegionSubsystem::FindLane(const FZoneLaneKey& Key) const
{
	return LaneOfKey.FindRef(Key);
}

const FZoneGraphRegionTable* UZoneGraphRegionSubsystem::FindTable(const FZoneGraphDataHandle Handle) const
{
	const int32* Region = Handle.IsValid() ? RegionOfSlot.Find(Handle.Index) : nullptr;
	return Region && Regions[*Region].Handle == Handle ? &Regions[*Region].Table : nullptr;
}

const FZoneLanePortal* UZoneGraphRegionSubsystem::FindPortal(const FZoneGraphLaneHandle Lane) const
{
	const FZoneGraphRegionTable* Table = FindTable(Lane.DataHandle);
	const int32 PortalIndex = Table ? Lane.Index - Table->LaneKeys.Num() : INDEX_NONE;
	return Table && Table->Portals.IsValidIndex(PortalIndex) ? &Table->Portals[PortalIndex] : nullptr;
}

FZoneLaneKey UZoneGraphRegionSubsystem::GetLaneKey(const FZoneGraphLaneHandle Lane) const
{
	const FZoneGraphRegionTable* Table = FindTable(Lane.DataHandle);
	if (Table && Table->LaneKeys.IsValidIndex(Lane.Index))
	{
		return Table->LaneKeys[Lane.Index];
	}
	const FZoneLanePortal* Portal = FindPortal(Lane);
	return Portal ? Portal->Target : FZoneLaneKey();
}

bool UZoneGraphRegionSubsystem::ResolvePortal(FZoneGraphLaneHandle& InOutLane, float& InOutDistance, float& OutLaneLength) const
{
	const FZoneLanePortal* Portal = FindPortal(InOutLane);
	if (!Portal)
	{
		return false;
	}
	const FZoneGraphLaneHandle Target = FindLane(Portal->Target);
	const int32* Region = Target.IsValid() ? RegionOfSlot.Find(Target.DataHandle.Index) : nullptr;
	const AZoneGraphRegionData* Data = Region ? Regions[*Region].Data.Get() : nullptr;
	if (!ensureMsgf(Data, TEXT("A portal and its lane are always published together.")))
	{
		return false;
	}
	UE::ZoneGraph::Query::GetLaneLength(Data->GetStorage(), Target, OutLaneLength);
	InOutLane = Target;
	InOutDistance = FMath::Clamp(Portal->StartDistance + InOutDistance, 0.0f, OutLaneLength);
	return true;
}
