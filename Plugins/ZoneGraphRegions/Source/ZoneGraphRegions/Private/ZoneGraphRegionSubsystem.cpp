#include "ZoneGraphRegionSubsystem.h"
#include "Engine/Level.h"
#include "Engine/LevelStreaming.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "UObject/UObjectGlobals.h"
#include "ZoneGraphQuery.h"
#include "ZoneGraphRegionData.h"
#include "ZoneGraphRegionsSettings.h"
#include "ZoneGraphSettings.h"
#include "ZoneGraphSubsystem.h"
#include "ZoneRoadLevelData.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(ZoneGraphRegionSubsystem)

namespace UE::ZoneGraphRegions
{
/** The ZoneGraph subsystem stops the game when a slot was used 65,534 times. A slot is given up before. */
constexpr uint16 MaxSlotGeneration = 65000;

/** @return identity of a level at its place, the same in every session, in PIE and in a packaged game. */
static FGuid GetLevelId(const ULevel& Level)
{
	// A streamed copy has a package name of its own, but remembers the one it was loaded from
	const UPackage* Package = Level.GetPackage();
	const FString Loaded = Package->GetLoadedPath().GetPackageName();
	const FString Name = UWorld::RemovePIEPrefix(Loaded.IsEmpty() ? Package->GetName() : Loaded);
	const ULevelStreaming* Streaming = Level.IsPersistentLevel() ? nullptr : ULevelStreaming::FindStreamingLevel(&Level);
	return FZoneRoadNetwork::GetPlacedSource(FGuid::NewDeterministicGuid(Name), Streaming ? Streaming->LevelTransform : FTransform::Identity);
}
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

	LevelAddedHandle = FWorldDelegates::LevelAddedToWorld.AddUObject(this, &UZoneGraphRegionSubsystem::OnLevelAdded);

#if WITH_EDITOR
	PreSettingsChangedHandle = FCoreUObjectDelegates::OnPreObjectPropertyChanged.AddUObject(this, &UZoneGraphRegionSubsystem::OnPreSettingsChanged);
	SettingsChangedHandle = FCoreUObjectDelegates::OnObjectPropertyChanged.AddUObject(this, &UZoneGraphRegionSubsystem::OnSettingsChanged);
#endif
}

void UZoneGraphRegionSubsystem::Deinitialize()
{
	FWorldDelegates::OnWorldTickStart.Remove(TickStartHandle);
	FWorldDelegates::LevelAddedToWorld.Remove(LevelAddedHandle);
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

void UZoneGraphRegionSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);

	AddRoadsOfVisibleLevels();
	if (!WaitingGraphs.IsEmpty() || Network.HasChanges())
	{
		Flush(); // before the actors begin play, so that nothing starts on lanes that are about to be replaced
	}
}

void UZoneGraphRegionSubsystem::OnLevelAdded(ULevel* Level, UWorld* World)
{
	if (World != GetWorld() || !Level || !World->HasBegunPlay())
	{
		return;
	}
	AddLevelRoads(*Level);
}

void UZoneGraphRegionSubsystem::AddRoadsOfVisibleLevels()
{
	for (const ULevel* Level : GetWorld()->GetLevels())
	{
		if (Level && (Level->IsPersistentLevel() || Level->bIsVisible))
		{
			AddLevelRoads(*Level);
		}
	}
}

void UZoneGraphRegionSubsystem::AddLevelRoads(const ULevel& Level)
{
	if (!GetDefault<UZoneGraphRegionsSettings>()->bUseLevelRoads)
	{
		return;
	}
	const FGuid LevelId = UE::ZoneGraphRegions::GetLevelId(Level);
	const AZoneRoadLevelData* Data = nullptr;
	for (const AActor* Actor : Level.Actors)
	{
		Data = Data ? Data : Cast<AZoneRoadLevelData>(Actor);
	}
	if (!Data)
	{
		Network.AddLevelRoads(FZoneRoadNetwork(), FTransform::Identity, LevelId); // known as a level without roads
		return;
	}

	const FTransform& Transform = Data->GetActorTransform();
	for (const TPair<FZoneRoadId, FZoneRoad>& Road : Data->GetRoads().GetRoads())
	{
		FLevelRoad& Known = LevelRoads.FindOrAdd(FZoneRoadNetwork::GetPlacedSource(Road.Value.Source, Transform));
		if (Known.Data.IsValid() && Known.Data != Data)
		{
			UE_LOGF(LogZoneGraphRegions, Warning, "Roads of '%ls' are left out, because they have the same ids as those of '%ls'. If one level is a copy of the other, build ZoneGraph in the copy and save it.",
				*Level.GetPathName(), *Known.Data->GetPathName());
			break;
		}
		Known.Data = Data;
		const TSoftObjectPtr<AActor>* Actor = Data->GetRoadActors().Find(Road.Value.Source);
		Known.Actor = Actor ? Actor->Get() : nullptr;
	}
	Network.AddLevelRoads(Data->GetRoads(), Transform, LevelId);

	for (AActor* Actor : Level.Actors)
	{
		AZoneGraphData* Graph = Cast<AZoneGraphData>(Actor);
		if (Graph && !Graph->IsA<AZoneGraphRegionData>())
		{
			WaitingGraphs.AddUnique(Graph);
		}
	}
}

bool UZoneGraphRegionSubsystem::AddLane(const FZoneRoadId Road, const EZoneRoadSide Side, const double From, const double To, const FZoneRoadConnectOptions& Options)
{
	const FZoneRoad* Found = Network.FindRoad(Road);
	if (!Found || Found->Type != EZoneRoadType::Road)
	{
		return false;
	}
	TArray<FVector> Places;
	for (const FZoneRoadPoint& Point : Found->Points)
	{
		Places.Add(Point.Position);
	}
	FZoneRoadStretch Stretch;
	Stretch.Road = Road;
	Stretch.Side = Side;
	Stretch.From = From;
	Stretch.To = To;
	FZoneRoadPlan Plan = FZoneRoadPlanner(Network, Places, Options).MakeLanePlan(MakeArrayView(&Stretch, 1), Found->Profile);
	FZoneRoadPlanner::BuildPreview(Plan); // finds lanes that would lead nowhere
	return ApplyPlan(Plan);
}

bool UZoneGraphRegionSubsystem::RemoveLane(const FZoneRoadId Road, const int32 LaneId, const double From, const double To, const FZoneRoadConnectOptions& Options)
{
	const FZoneRoad* Found = Network.FindRoad(Road);
	if (!Found || Found->Type != EZoneRoadType::Road)
	{
		return false;
	}
	TArray<FVector> Places;
	for (const FZoneRoadPoint& Point : Found->Points)
	{
		Places.Add(Point.Position);
	}
	return ApplyPlan(FZoneRoadPlanner(Network, Places, Options).MakeLaneRemoval(Road, LaneId, From, To));
}

bool UZoneGraphRegionSubsystem::RemoveRoadPart(const FZoneRoadId Road, const double From, const double To, const FZoneRoadConnectOptions& Options)
{
	const FZoneRoad* Found = Network.FindRoad(Road);
	if (!Found || Found->Type != EZoneRoadType::Road)
	{
		return false;
	}
	TArray<FVector> Places;
	for (const FZoneRoadPoint& Point : Found->Points)
	{
		Places.Add(Point.Position);
	}
	return ApplyPlan(FZoneRoadPlanner(Network, Places, Options).MakeRemoval(Road, From, To));
}

bool UZoneGraphRegionSubsystem::IsLevelRoad(const FZoneRoadId Road) const
{
	const FZoneRoad* Found = Network.FindRoad(Road);
	return Found && Found->Source.IsValid();
}

AActor* UZoneGraphRegionSubsystem::GetRoadActor(const FZoneRoadId Road) const
{
	const FZoneRoad* Found = Network.FindRoad(Road);
	const FLevelRoad* LevelRoad = Found ? LevelRoads.Find(Found->Source) : nullptr;
	return LevelRoad ? LevelRoad->Actor.Get() : nullptr;
}

TArray<FZoneRoadId> UZoneGraphRegionSubsystem::FindRoadsOfActor(const AActor* Actor) const
{
	TArray<FZoneRoadId> Result;
	if (Actor)
	{
		for (const TPair<FGuid, FLevelRoad>& Road : LevelRoads)
		{
			if (Road.Value.Actor == Actor)
			{
				Result.Append(Network.FindRoadsOfSource(Road.Key));
			}
		}
	}
	return Result;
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

	if (GetWorld()->HasBegunPlay())
	{
		AddRoadsOfVisibleLevels();
	}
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
	if (NeedsBuild())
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
	ReplacedGraphs = MoveTemp(WaitingGraphs);
	WaitingGraphs.Reset();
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
	ReplacedGraphs.RemoveAll([](const TWeakObjectPtr<AZoneGraphData>& Graph) { return !Graph.IsValid() || !Graph->IsRegistered(); });
	if ((Result.Regions.IsEmpty() && ReplacedGraphs.IsEmpty()) || !ZoneGraph)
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

	// The graphs from the editor go at the same moment. Their lanes have no keys, so they count as removed and agents look for the nearest new lane.
	for (const TWeakObjectPtr<AZoneGraphData>& Graph : ReplacedGraphs)
	{
		FZoneGraphStorage& Storage = Graph->GetStorageMutable();
		FZoneGraphRegionSwap& Swap = Event.Swaps.AddDefaulted_GetRef();
		Swap.OldHandle = Storage.DataHandle;
		for (const FZoneLaneData& Lane : Storage.Lanes)
		{
			Swap.OldTable.LaneTags.Add(Lane.Tags);
		}
		Event.SwapOfOldHandle.Add(Swap.OldHandle, Event.Swaps.Num() - 1);
		ZoneGraph->UnregisterZoneGraphData(*Graph);
		Storage.DataHandle.Reset();
		Graph->UpdateDrawing();
	}
	ReplacedGraphs.Reset();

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
