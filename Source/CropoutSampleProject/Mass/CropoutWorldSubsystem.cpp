#include "Mass/CropoutWorldSubsystem.h"
#include "Engine/Canvas.h"
#include "Engine/StaticMesh.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "GameFramework/GameModeBase.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "Mass/CropoutBlueprintBridge.h"
#include "Mass/CropoutInteractableProxy.h"
#include "Mass/CropoutMassSettings.h"
#include "Mass/CropoutMassTypes.h"
#include "Mass/CropoutVillagerSubsystem.h"
#include "Mass/CropoutWorkAccess.h"
#include "MassCommonFragments.h"
#include "MassEntityManager.h"
#include "MassEntitySubsystem.h"
#include "MassEntityView.h"
#include "MassEntityQuery.h"
#include "MassExecutionContext.h"
#include "MassCommandBuffer.h"
#include "Materials/MaterialInterface.h"
#include "NavigationSystem.h"
#include "NavMesh/RecastNavMesh.h"

namespace
{
	/** Agent of the villagers: NavMesh "Main" (see FCropoutVillagerParameters). */
	const FNavAgentProperties VillagerAgent(50.f, 144.f);

	/** Searches stop growing at this half size: the whole island. */
	constexpr double MaxSearchHalfSize = 64000.0;
	constexpr double FirstSearchHalfSize = 2000.0;

	/** Height of the stand-in boxes. Only the footprint matters for the cursor. */
	constexpr float ProxyHalfHeight = 100.f;

	FVector2D Rotate2D(const FVector2D& V, const double Cos, const double Sin)
	{
		return FVector2D(V.X * Cos - V.Y * Sin, V.X * Sin + V.Y * Cos);
	}

	/** Separating axis test of two rectangles, each given by center, unit axis and half size. */
	bool RectanglesOverlap(const FVector2D& CenterA, const FVector2D& AxisA, const FVector2D& HalfA,
		const FVector2D& CenterB, const FVector2D& AxisB, const FVector2D& HalfB)
	{
		const FVector2D AxesA[2] = {AxisA, FVector2D(-AxisA.Y, AxisA.X)};
		const FVector2D AxesB[2] = {AxisB, FVector2D(-AxisB.Y, AxisB.X)};
		const FVector2D Delta = CenterB - CenterA;
		auto Separated = [&](const FVector2D& Axis)
		{
			const double RadiusA = HalfA.X * FMath::Abs(AxesA[0] | Axis) + HalfA.Y * FMath::Abs(AxesA[1] | Axis);
			const double RadiusB = HalfB.X * FMath::Abs(AxesB[0] | Axis) + HalfB.Y * FMath::Abs(AxesB[1] | Axis);
			return FMath::Abs(Delta | Axis) > RadiusA + RadiusB;
		};
		return !(Separated(AxesA[0]) || Separated(AxesA[1]) || Separated(AxesB[0]) || Separated(AxesB[1]));
	}

	/** Footprint of a straight bridge along Path. */
	void BridgeFootprint(const TArray<FVector>& Path, const double HalfWidth, const double EndMargin, FVector2D& OutCenter, FVector2D& OutAxis, FVector2D& OutHalf)
	{
		const FVector2D Start(Path[0]);
		const FVector2D End(Path.Last());
		OutCenter = (Start + End) * 0.5;
		OutAxis = (End - Start).GetSafeNormal();
		if (OutAxis.IsNearlyZero())
		{
			OutAxis = FVector2D(1.0, 0.0);
		}
		OutHalf = FVector2D(FVector2D::Distance(Start, End) * 0.5 + EndMargin, HalfWidth);
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// Life cycle
// ---------------------------------------------------------------------------------------------------------------------

bool UCropoutWorldSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UCropoutWorldSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UCropoutWorldSubsystem, STATGROUP_Tickables);
}

FMassEntityManager* UCropoutWorldSubsystem::GetEntityManager() const
{
	UMassEntitySubsystem* EntitySubsystem = UWorld::GetSubsystem<UMassEntitySubsystem>(GetWorld());
	return EntitySubsystem ? &EntitySubsystem->GetMutableEntityManager() : nullptr;
}

void UCropoutWorldSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	const UCropoutMassSettings* Settings = GetDefault<UCropoutMassSettings>();
	GridCellSize = Settings->GridCellSize;
	FMassEntityManager* EntityManager = GetEntityManager();

	// The types. Loading their actor classes loads the Blueprints with their meshes: the same assets the entities show.
	for (const TSoftObjectPtr<UCropoutInteractableType>& SoftType : Settings->InteractableTypes)
	{
		UCropoutInteractableType* Type = SoftType.LoadSynchronous();
		UClass* Class = Type ? Type->ActorClass.LoadSynchronous() : nullptr;
		if (!Class || !EntityManager)
		{
			UE_LOG(LogCropoutMass, Warning, TEXT("Interactable type %s has no actor class, skipped"), *SoftType.ToString());
			continue;
		}
		const int32 Index = Types.Add(Type);
		TypeClasses.Add(Class);
		TypeByClass.Add(Class, Index);

		// The shared value all entities of the type are created with: it puts them in chunks of their own.
		FCropoutInteractableTypeFragment TypeFragment;
		TypeFragment.Type = Type;
		TypeFragment.TypeIndex = Index;
		TypeFragments.Add(EntityManager->GetOrCreateConstSharedFragment(TypeFragment));

		// One grid per state of the type.
		for (int32 State = 0; State < static_cast<int32>(ECropoutInteractableState::Num); ++State)
		{
			TUniquePtr<FCropoutEntityGrid>& Grid = Grids.Add_GetRef(MakeUnique<FCropoutEntityGrid>());
			Grid->Initialize(GridCellSize);
		}

		// Footprint as in the construction script of BP_Interactable: the mesh bounds rounded to whole 100 cm steps, at least
		// 100, plus the gap. The largest stage counts.
		FVector Extent = FVector::ZeroVector;
		for (const UStaticMesh* Mesh : Type->Meshes)
		{
			if (Mesh)
			{
				Extent = Extent.ComponentMax(Mesh->GetBounds().BoxExtent);
			}
		}
		const auto Side = [Type](const double HalfExtent)
		{
			return FMath::Max(100.0, FMath::RoundToDouble(HalfExtent * 2.0 / 100.0) * 100.0) + Type->FootprintGap * 100.0;
		};
		TypeHalfSizes.Add(FVector2D(FMath::Max(25.0, Side(Extent.X) * 0.5), FMath::Max(25.0, Side(Extent.Y) * 0.5)));
	}

	// One archetype per kind: the kind tag is part of the composition. The type and state are added per entity (shared
	// fragment at creation, state tags while playing).
	if (EntityManager)
	{
		const UScriptStruct* KindTags[] = {FCropoutResourceTag::StaticStruct(), FCropoutCropTag::StaticStruct(),
			FCropoutBuildingTag::StaticStruct(), FCropoutBridgeSegmentTag::StaticStruct()};
		for (const UScriptStruct* KindTag : KindTags)
		{
			KindArchetypes.Add(EntityManager->CreateArchetype({FTransformFragment::StaticStruct(), FCropoutInteractableFragment::StaticStruct(),
				FCropoutWorkSlotsFragment::StaticStruct(), FCropoutWaitLineFragment::StaticStruct(),
				FCropoutTimerFragment::StaticStruct(), FCropoutGridCellFragment::StaticStruct(), FCropoutInteractableTag::StaticStruct(), KindTag}));
		}
	}

	NavBlockerMesh = Settings->NavBlockerMesh.LoadSynchronous();
	GroundBlendTarget = Settings->GroundBlendTarget.LoadSynchronous();
	GroundBlendMaterial = Settings->GroundBlendMaterial.LoadSynchronous();

	FActorSpawnParameters Params;
	Params.ObjectFlags = RF_Transient;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Pool = InWorld.SpawnActor<ACropoutInstancePoolActor>(Params);
	for (int32 Index = 0; Index < Settings->MaxCursorProxies; ++Index)
	{
		Proxies.Add(InWorld.SpawnActor<ACropoutInteractableProxy>(Params));
	}
}

void UCropoutWorldSubsystem::Deinitialize()
{
	// The world tears down its actors and the entity manager itself. Only drop what points into them. Without grids the
	// grid remover skips entities destroyed after this.
	Grids.Reset();
	Bridges.Reset();
	GhostInstances.Reset();
	PendingSpawns.Reset();
	Super::Deinitialize();
}

void UCropoutWorldSubsystem::Tick(const float DeltaTime)
{
	Super::Tick(DeltaTime);
	FMassEntityManager* EntityManager = GetEntityManager();
	const bool bCanChangeEntities = EntityManager && !EntityManager->IsProcessing();

	// Interactables requested while Mass was processing (a finished bridge piece asks for the next one).
	if (!PendingSpawns.IsEmpty() && bCanChangeEntities)
	{
		TArray<FPendingSpawn> Spawns = MoveTemp(PendingSpawns);
		for (const FPendingSpawn& Spawn : Spawns)
		{
			const FMassEntityHandle Entity = CreateInteractable(Spawn.TypeIndex, Spawn.Transform, Spawn.Progress, Spawn.Amount, Spawn.MeshIndex, Spawn.bUnderConstruction);
			if (Spawn.Bridge != INDEX_NONE && Entity.IsSet())
			{
				AttachToBridge(Entity, Spawn.Bridge, Spawn.BridgeSegment);
			}
		}
	}

	// Saving reads every interactable with a query, which is only allowed while Mass does not process.
	if (bSaveRequested && bCanChangeEntities)
	{
		bSaveRequested = false;
		UWorld* World = GetWorld();
		if (UGameInstance* GameInstance = World ? World->GetGameInstance() : nullptr)
		{
			CropoutBlueprintBridge::SaveInteractables(*GameInstance);
		}
	}

	FlushGroundBlend();
	UpdateNavRegions(DeltaTime);
	UpdateCursorProxies();
}

// ---------------------------------------------------------------------------------------------------------------------
// Types and labels
// ---------------------------------------------------------------------------------------------------------------------

namespace
{
	/** The labels of the old actors that are states now. */
	const FName ReadyLabel(TEXT("Ready"));
	const FName HarvestLabel(TEXT("Harvest"));
	const FName BuildLabel(TEXT("Build"));

	/** The state a label names, or Num if it is a label of a type ("Wood", "Farming"). */
	ECropoutInteractableState LabelToState(const FName Label)
	{
		return Label == ReadyLabel ? ECropoutInteractableState::Ready
			: Label == HarvestLabel ? ECropoutInteractableState::Harvest
			: Label == BuildLabel ? ECropoutInteractableState::UnderConstruction
			: ECropoutInteractableState::Num;
	}

	FName StateToLabel(const ECropoutInteractableState State)
	{
		return State == ECropoutInteractableState::Ready ? ReadyLabel
			: State == ECropoutInteractableState::Harvest ? HarvestLabel
			: State == ECropoutInteractableState::UnderConstruction ? BuildLabel
			: NAME_None;
	}

	const UScriptStruct* StateTag(const ECropoutInteractableState State)
	{
		switch (State)
		{
		case ECropoutInteractableState::Ready: return FCropoutReadyTag::StaticStruct();
		case ECropoutInteractableState::Harvest: return FCropoutHarvestTag::StaticStruct();
		case ECropoutInteractableState::UnderConstruction: return FCropoutUnderConstructionTag::StaticStruct();
		default: return nullptr;
		}
	}

	const UScriptStruct* KindTag(const ECropoutInteractableKind Kind)
	{
		switch (Kind)
		{
		case ECropoutInteractableKind::Resource: return FCropoutResourceTag::StaticStruct();
		case ECropoutInteractableKind::Crop: return FCropoutCropTag::StaticStruct();
		case ECropoutInteractableKind::Building: return FCropoutBuildingTag::StaticStruct();
		default: return FCropoutBridgeSegmentTag::StaticStruct();
		}
	}
}

int32 UCropoutWorldSubsystem::FindType(const UClass* ActorClass) const
{
	const int32* Index = ActorClass ? TypeByClass.Find(ActorClass) : nullptr;
	return Index ? *Index : INDEX_NONE;
}

bool UCropoutWorldSubsystem::IsInteractableClass(const TSubclassOf<AActor> ActorClass) const
{
	return FindType(ActorClass) != INDEX_NONE;
}

const FCropoutInteractableTypeFragment* UCropoutWorldSubsystem::GetTypeFragment(const FMassEntityHandle Entity) const
{
	const FMassEntityManager* EntityManager = GetEntityManager();
	if (!EntityManager || !EntityManager->IsEntityActive(Entity))
	{
		return nullptr;
	}
	// An interactable has the shared type fragment; any other entity (a villager) does not.
	const FCropoutInteractableTypeFragment* TypeFragment = FMassEntityView(*EntityManager, Entity).GetConstSharedFragmentDataPtr<FCropoutInteractableTypeFragment>();
	return TypeFragment && TypeFragment->Type ? TypeFragment : nullptr;
}

void UCropoutWorldSubsystem::ForEachInteractableChunk(const TFunctionRef<void(FMassExecutionContext&, const FCropoutInteractableTypeFragment&)> Function) const
{
	FMassEntityManager* EntityManager = GetEntityManager();
	if (!EntityManager || EntityManager->IsProcessing())
	{
		return;
	}
	FMassEntityQuery Query(EntityManager->AsShared());
	Query.AddRequirement<FTransformFragment>(EMassFragmentAccess::ReadOnly);
	Query.AddRequirement<FCropoutInteractableFragment>(EMassFragmentAccess::ReadOnly);
	Query.AddConstSharedRequirement<FCropoutInteractableTypeFragment>();
	Query.AddTagRequirement<FCropoutInteractableTag>(EMassFragmentPresence::All);
	FMassExecutionContext Context(*EntityManager);
	Query.ForEachEntityChunk(Context, [&Function](FMassExecutionContext& ChunkContext)
	{
		Function(ChunkContext, ChunkContext.GetConstSharedFragment<FCropoutInteractableTypeFragment>());
	});
}

int32 UCropoutWorldSubsystem::GetInteractableCount() const
{
	int32 Count = 0;
	ForEachInteractableChunk([&Count](FMassExecutionContext& Context, const FCropoutInteractableTypeFragment&)
	{
		Count += Context.GetNumEntities();
	});
	return Count;
}

bool UCropoutWorldSubsystem::HasLabel(const FMassEntityHandle Entity, const FName Label) const
{
	const FCropoutInteractableTypeFragment* TypeFragment = GetTypeFragment(Entity);
	if (!TypeFragment || Label.IsNone())
	{
		return false;
	}
	const ECropoutInteractableState State = LabelToState(Label);
	if (State == ECropoutInteractableState::Num)
	{
		return TypeFragment->Type->Labels.Contains(Label);
	}
	const FCropoutInteractableFragment& Data = FMassEntityView(*GetEntityManager(), Entity).GetFragmentData<FCropoutInteractableFragment>();
	return !Data.bRemoved && Data.GetState() == State;
}

FName UCropoutWorldSubsystem::GetFirstLabel(const FMassEntityHandle Entity) const
{
	const FCropoutInteractableTypeFragment* TypeFragment = GetTypeFragment(Entity);
	if (!TypeFragment)
	{
		return NAME_None;
	}
	if (!TypeFragment->Type->Labels.IsEmpty())
	{
		return TypeFragment->Type->Labels[0];
	}
	// Like the tags of a cursor stand-in: a building without labels of its own is "Build" while it is under construction.
	return StateToLabel(FMassEntityView(*GetEntityManager(), Entity).GetFragmentData<FCropoutInteractableFragment>().GetState());
}

bool UCropoutWorldSubsystem::IsOfKind(const FMassEntityHandle Entity, const ECropoutInteractableKindFlags Kinds) const
{
	const FMassEntityManager* EntityManager = GetEntityManager();
	if (!EntityManager || !EntityManager->IsEntityActive(Entity))
	{
		return false;
	}
	const FMassEntityView View(*EntityManager, Entity);
	return (EnumHasAnyFlags(Kinds, ECropoutInteractableKindFlags::Resource) && View.HasTag<FCropoutResourceTag>())
		|| (EnumHasAnyFlags(Kinds, ECropoutInteractableKindFlags::Crop) && View.HasTag<FCropoutCropTag>())
		|| (EnumHasAnyFlags(Kinds, ECropoutInteractableKindFlags::Building) && View.HasTag<FCropoutBuildingTag>())
		|| (EnumHasAnyFlags(Kinds, ECropoutInteractableKindFlags::BridgeSegment) && View.HasTag<FCropoutBridgeSegmentTag>());
}

void UCropoutWorldSubsystem::GetGridKeys(const ECropoutInteractableKindFlags Kinds, const FName Label, TArray<int32>& OutKeys) const
{
	// Selects whole partitions, like an archetype query: by the kind and labels of each type and the state in the label.
	// Looks at the table of types (a few dozen), never at entities.
	OutKeys.Reset();
	const ECropoutInteractableState LabelState = Label.IsNone() ? ECropoutInteractableState::Num : LabelToState(Label);
	for (int32 TypeIndex = 0; TypeIndex < Types.Num(); ++TypeIndex)
	{
		const UCropoutInteractableType& Type = *Types[TypeIndex];
		if (!EnumHasAnyFlags(Kinds, ToKindFlag(Type.Kind)))
		{
			continue;
		}
		if (LabelState != ECropoutInteractableState::Num)
		{
			OutKeys.Add(GetGridKey(TypeIndex, LabelState));
		}
		else if (Label.IsNone() || Type.Labels.Contains(Label))
		{
			for (int32 State = 0; State < static_cast<int32>(ECropoutInteractableState::Num); ++State)
			{
				OutKeys.Add(GetGridKey(TypeIndex, static_cast<ECropoutInteractableState>(State)));
			}
		}
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// Spawning and removing
// ---------------------------------------------------------------------------------------------------------------------

bool UCropoutWorldSubsystem::SpawnInteractable(const TSubclassOf<AActor> ActorClass, const FTransform Transform, const bool bUnderConstruction)
{
	const int32 TypeIndex = FindType(ActorClass);
	if (TypeIndex == INDEX_NONE)
	{
		return false;
	}
	const UCropoutInteractableType& Type = *Types[TypeIndex];
	const int32 MeshIndex = Type.bRandomMesh && Type.Meshes.Num() > 0 ? FMath::RandHelper(Type.Meshes.Num()) : 0;
	RequestSpawn(FPendingSpawn{TypeIndex, Transform, 0.f, Type.ResourceAmount, MeshIndex, bUnderConstruction && Type.IsConstructible()});
	return true;
}

void UCropoutWorldSubsystem::RequestSpawn(const FPendingSpawn& Spawn)
{
	FMassEntityManager* EntityManager = GetEntityManager();
	if (!EntityManager || EntityManager->IsProcessing())
	{
		// Mass does not allow creating entities while processors run. The next Tick does it.
		PendingSpawns.Add(Spawn);
		return;
	}
	const FMassEntityHandle Entity = CreateInteractable(Spawn.TypeIndex, Spawn.Transform, Spawn.Progress, Spawn.Amount, Spawn.MeshIndex, Spawn.bUnderConstruction);
	if (Spawn.Bridge != INDEX_NONE && Entity.IsSet())
	{
		AttachToBridge(Entity, Spawn.Bridge, Spawn.BridgeSegment);
	}
}

FMassEntityHandle UCropoutWorldSubsystem::CreateInteractable(const int32 TypeIndex, const FTransform& Transform, const float Progress, const float Amount,
	const int32 MeshIndex, const bool bUnderConstruction)
{
	FMassEntityManager* EntityManager = GetEntityManager();
	if (!EntityManager || EntityManager->IsProcessing() || !Types.IsValidIndex(TypeIndex) || !TypeFragments.IsValidIndex(TypeIndex) || !Pool)
	{
		return FMassEntityHandle();
	}
	const UCropoutInteractableType& Type = *Types[TypeIndex];
	const int32 KindIndex = static_cast<int32>(Type.Kind);
	if (!KindArchetypes.IsValidIndex(KindIndex))
	{
		return FMassEntityHandle();
	}

	// The state and the mesh shown depend on the kind.
	ECropoutInteractableState State = ECropoutInteractableState::Idle;
	int32 Shown = MeshIndex;
	switch (Type.Kind)
	{
	case ECropoutInteractableKind::Crop:
		Shown = FMath::Clamp(FMath::FloorToInt32(Progress), 0, Type.GetLastStage());
		State = Shown >= Type.GetLastStage() ? ECropoutInteractableState::Harvest : ECropoutInteractableState::Ready;
		break;
	case ECropoutInteractableKind::Building:
	case ECropoutInteractableKind::BridgeSegment:
		Shown = bUnderConstruction ? FMath::Clamp(FMath::FloorToInt32(Progress), 0, Type.GetLastStage()) : Type.GetLastStage();
		State = bUnderConstruction ? ECropoutInteractableState::UnderConstruction : ECropoutInteractableState::Idle;
		break;
	default:
		break;
	}

	FMassArchetypeSharedFragmentValues SharedValues;
	SharedValues.Add(TypeFragments[TypeIndex]);
	// Places set by a designer in the Blueprint. Types that have some become archetypes of their own.
	if (UCropoutWorkAccessSubsystem* WorkAccess = UWorld::GetSubsystem<UCropoutWorkAccessSubsystem>(GetWorld()))
	{
		if (const FConstSharedStruct AccessPoints = WorkAccess->FindAccessPoints(TypeClasses[TypeIndex].Get()); AccessPoints.IsValid())
		{
			SharedValues.Add(AccessPoints);
		}
	}
	SharedValues.Sort();
	const FMassEntityHandle Entity = EntityManager->CreateEntity(KindArchetypes[KindIndex], SharedValues);
	if (const UScriptStruct* Tag = StateTag(State))
	{
		EntityManager->AddTagToEntity(Entity, Tag);
	}

	const FMassEntityView View(*EntityManager, Entity);
	View.GetFragmentData<FTransformFragment>().SetTransform(Transform);
	FCropoutInteractableFragment& Data = View.GetFragmentData<FCropoutInteractableFragment>();
	Data.Progress = Progress;
	Data.Amount = Amount;
	Data.State = static_cast<uint8>(State);
	UCropoutWorkAccessSubsystem::InitializeSlots(*EntityManager, Entity, Transform);
	ShowMesh(Type, Data, Transform, Shown);
	// The grid processor puts it in the grid of its type and state (it has no FCropoutInGridTag yet).

	if (Type.bHasNavBlocker && NavBlockerMesh)
	{
		// The cube of /Engine/BasicShapes is 100 cm: scale = extent / 50.
		const FTransform Blocker(Transform.GetRotation(), Transform.TransformPosition(Type.NavBlockerCenter), Transform.GetScale3D() * Type.NavBlockerExtent / 50.0);
		const FCropoutInstanceRef Ref = Pool->Add(NavBlockerMesh, Blocker, ECropoutPoolKind::NavBlocker, false);
		Data.BlockerComponent = Ref.Component;
		Data.BlockerInstanceId = Ref.Id.Id;
	}
	if (Type.bGroundBlend)
	{
		PendingGroundBlend.Add({TypeIndex, Transform});
	}
	return Entity;
}

void UCropoutWorldSubsystem::DestroyInteractable(const FMassEntityHandle Entity)
{
	FMassEntityManager* EntityManager = GetEntityManager();
	if (!GetTypeFragment(Entity))
	{
		return;
	}
	const FMassEntityView View(*EntityManager, Entity);
	FCropoutInteractableFragment& Data = View.GetFragmentData<FCropoutInteractableFragment>();
	if (Data.bRemoved)
	{
		return;
	}
	FCropoutInstanceRef Mesh{Data.MeshComponent, FPrimitiveInstanceId{Data.MeshInstanceId}};
	FCropoutInstanceRef Blocker{Data.BlockerComponent, FPrimitiveInstanceId{Data.BlockerInstanceId}};
	if (Pool)
	{
		Pool->Remove(Mesh);
		Pool->Remove(Blocker);
	}
	// Processors that still see it before it is gone skip it by this. The grid remover takes it out of its grid when it is
	// destroyed.
	Data = FCropoutInteractableFragment();
	Data.bRemoved = true;

	if (EntityManager->IsProcessing())
	{
		EntityManager->Defer().DestroyEntity(Entity);
	}
	else
	{
		EntityManager->DestroyEntity(Entity);
	}
}

void UCropoutWorldSubsystem::RemoveAll()
{
	TArray<FMassEntityHandle> All;
	ForEachInteractableChunk([&All](FMassExecutionContext& Context, const FCropoutInteractableTypeFragment&)
	{
		All.Append(Context.GetEntities());
	});
	for (const FMassEntityHandle Entity : All)
	{
		DestroyInteractable(Entity);
	}
	PendingSpawns.Reset();
	Bridges.Reset();
	ClearBridgeGhosts();
}

// ---------------------------------------------------------------------------------------------------------------------
// State, looks, footprints
// ---------------------------------------------------------------------------------------------------------------------

FVector2D UCropoutWorldSubsystem::GetHalfSize(const int32 TypeIndex, const FTransform& Transform) const
{
	const FVector2D Half = TypeHalfSizes.IsValidIndex(TypeIndex) ? TypeHalfSizes[TypeIndex] : FVector2D(50.0);
	const FVector Scale = Transform.GetScale3D().GetAbs();
	return FVector2D(Half.X * Scale.X, Half.Y * Scale.Y);
}

FBox UCropoutWorldSubsystem::GetFootprintBox(const int32 TypeIndex, const FTransform& Transform) const
{
	// Axis aligned box around the (rotated) footprint: the grid only needs a cover, exact tests come later.
	const double Radius = GetHalfSize(TypeIndex, Transform).Size();
	const FVector Center = Transform.GetLocation();
	return FBox(Center - FVector(Radius, Radius, 1.0), Center + FVector(Radius, Radius, 1.0));
}

namespace
{
	/**
	 * Makes the state tags match FCropoutInteractableFragment::State and drops FCropoutInGridTag, so the grid processor files
	 * the entity in the grid of its state. Reads the state when it runs: several changes in one frame end in the last one,
	 * whatever order the deferred commands are flushed in.
	 */
	void ApplyStateTags(FMassEntityManager& EntityManager, const FMassEntityHandle Entity)
	{
		if (!EntityManager.IsEntityActive(Entity))
		{
			return;
		}
		const FMassEntityView View(EntityManager, Entity);
		const FCropoutInteractableFragment* Data = View.GetFragmentDataPtr<FCropoutInteractableFragment>();
		if (!Data || Data->bRemoved)
		{
			return;
		}
		const UScriptStruct* Wanted = StateTag(Data->GetState());
		for (const UScriptStruct* Tag : {FCropoutReadyTag::StaticStruct(), FCropoutHarvestTag::StaticStruct(), FCropoutUnderConstructionTag::StaticStruct()})
		{
			if (Tag == Wanted)
			{
				EntityManager.AddTagToEntity(Entity, Tag);
			}
			else
			{
				EntityManager.RemoveTagFromEntity(Entity, Tag);
			}
		}
		EntityManager.RemoveTagFromEntity(Entity, FCropoutInGridTag::StaticStruct());
	}
}

void UCropoutWorldSubsystem::SetState(const FMassEntityHandle Entity, FCropoutInteractableFragment& Data, const ECropoutInteractableState State)
{
	FMassEntityManager* EntityManager = GetEntityManager();
	if (!EntityManager || Data.bRemoved || Data.GetState() == State)
	{
		return;
	}
	// The fragment is right at once (HasLabel, BeginWork); the tags, which move the entity to the archetype and grid of its
	// state, follow when Mass allows changing compositions.
	Data.State = static_cast<uint8>(State);
	if (EntityManager->IsProcessing())
	{
		EntityManager->Defer().PushCommand<FMassDeferredChangeCompositionCommand>([Entity](FMassEntityManager& Manager)
		{
			ApplyStateTags(Manager, Entity);
		});
	}
	else
	{
		ApplyStateTags(*EntityManager, Entity);
	}
}

void UCropoutWorldSubsystem::ShowMesh(const UCropoutInteractableType& Type, FCropoutInteractableFragment& Data, const FTransform& Transform, const int32 MeshIndex)
{
	if (!Pool)
	{
		return;
	}
	FCropoutInstanceRef Old{Data.MeshComponent, FPrimitiveInstanceId{Data.MeshInstanceId}};
	if (Old.IsValid() && Data.MeshIndex == MeshIndex)
	{
		return;
	}
	Pool->Remove(Old);
	Data.MeshIndex = MeshIndex;
	UStaticMesh* Mesh = Type.Meshes.IsValidIndex(MeshIndex) ? Type.Meshes[MeshIndex].Get() : nullptr;
	const FCropoutInstanceRef New = Pool->Add(Mesh, Transform, ECropoutPoolKind::Solid, Type.bCastShadow);
	Data.MeshComponent = New.Component;
	Data.MeshInstanceId = New.IsValid() ? New.Id.Id : INDEX_NONE;
}

void UCropoutWorldSubsystem::FlushGroundBlend()
{
	if (PendingGroundBlend.IsEmpty())
	{
		return;
	}
	if (!GroundBlendTarget || !GroundBlendMaterial)
	{
		PendingGroundBlend.Reset();
		return;
	}
	// One canvas for all spots of this frame: an island spawns thousands at once, and every Begin/End is a render pass.
	UCanvas* Canvas = nullptr;
	FVector2D Size;
	FDrawToRenderTargetContext Context;
	UKismetRenderingLibrary::BeginDrawCanvasToRenderTarget(this, GroundBlendTarget, Canvas, Size, Context);
	if (Canvas)
	{
		const double WorldSize = GetDefault<UCropoutMassSettings>()->GroundBlendWorldSize;
		for (const FPendingGroundBlend& Spot : PendingGroundBlend)
		{
			const UCropoutInteractableType* Type = GetType(Spot.TypeIndex);
			if (!Type)
			{
				continue;
			}
			// The "Transform To Texture" macro of BP_Interactable: the world square [-Size/2, Size/2] maps onto the target, the
			// spot is as large as the smaller side of the bounds, times Outline Draw.
			const FVector2D Half = GetHalfSize(Spot.TypeIndex, Spot.Transform);
			const double SpotSize = FMath::Min(Half.X, Half.Y) / (WorldSize * 0.5) * Size.X * Type->GroundBlendScale;
			const FVector2D Location(Spot.Transform.GetLocation());
			const FVector2D ScreenPosition = (Location + WorldSize * 0.5) / WorldSize * Size.X - SpotSize * 0.5;
			Canvas->K2_DrawMaterial(GroundBlendMaterial, ScreenPosition, FVector2D(SpotSize), FVector2D::ZeroVector);
		}
	}
	UKismetRenderingLibrary::EndDrawCanvasToRenderTarget(this, Context);
	PendingGroundBlend.Reset();
}

// ---------------------------------------------------------------------------------------------------------------------
// Queries
// ---------------------------------------------------------------------------------------------------------------------

bool UCropoutWorldSubsystem::GetInfo(const FMassEntityHandle Entity, FCropoutInteractableInfo& OutInfo) const
{
	const FCropoutInteractableTypeFragment* TypeFragment = GetTypeFragment(Entity);
	if (!TypeFragment)
	{
		return false;
	}
	const FMassEntityView View(*GetEntityManager(), Entity);
	const FCropoutInteractableFragment& Data = View.GetFragmentData<FCropoutInteractableFragment>();
	if (Data.bRemoved)
	{
		return false;
	}
	const FTransform& Transform = View.GetFragmentData<FTransformFragment>().GetTransform();
	OutInfo.Entity = Entity;
	OutInfo.Type = TypeFragment->Type;
	OutInfo.Location = Transform.GetLocation();
	OutInfo.Yaw = Transform.Rotator().Yaw;
	OutInfo.HalfSize = GetHalfSize(TypeFragment->TypeIndex, Transform);
	OutInfo.bBridgeSegment = Data.Bridge != INDEX_NONE;
	if (OutInfo.bBridgeSegment && Bridges.IsValidIndex(Data.Bridge))
	{
		OutInfo.BridgeDirection = FVector(Bridges[Data.Bridge].Axis, 0.0);
		// Pieces stand one after another: half the distance to the next is the half length of a piece.
		const TArray<FTransform>& Segments = Bridges[Data.Bridge].Segments;
		if (Segments.Num() > 1)
		{
			const double Half = FVector::Dist2D(Segments[0].GetLocation(), Segments[1].GetLocation()) * 0.5;
			OutInfo.HalfSize = FVector2D(Half, OutInfo.HalfSize.Y);
		}
	}
	return true;
}

void UCropoutWorldSubsystem::FindNearest(const FVector& Location, const ECropoutInteractableKindFlags Kinds, const FName Label, const int32 MaxResults,
	TArray<FMassEntityHandle>& OutEntities) const
{
	OutEntities.Reset();
	TArray<int32> Keys;
	GetGridKeys(Kinds, Label, Keys);
	Keys.RemoveAll([this](const int32 Key) { return !Grids.IsValidIndex(Key); });
	if (Keys.IsEmpty() || MaxResults <= 0)
	{
		return;
	}

	// Every grid holds only matching interactables, with their location: no entity is visited.
	const FVector2f Origin{FVector2D(Location)};
	TArray<FCropoutGridItem> Found;
	TArray<TPair<float, FMassEntityHandle>> Candidates;
	TSet<FMassEntityHandle> Seen;
	for (double HalfSize = FirstSearchHalfSize; ; HalfSize *= 2.0)
	{
		const FBox Box(Location - FVector(HalfSize, HalfSize, 1.0), Location + FVector(HalfSize, HalfSize, 1.0));
		for (const int32 Key : Keys)
		{
			Found.Reset();
			Grids[Key]->Query(Box, Found);
			for (const FCropoutGridItem& Item : Found)
			{
				bool bAlreadySeen = false;
				Seen.Add(Item.Entity, &bAlreadySeen);
				if (!bAlreadySeen)
				{
					Candidates.Emplace(FVector2f::DistSquared(Item.Location, Origin), Item.Entity);
				}
			}
		}
		// Only candidates inside the circle are sure to be the nearest ones: one outside could still lose against an
		// interactable just outside the square.
		int32 Certain = 0;
		for (const TPair<float, FMassEntityHandle>& Candidate : Candidates)
		{
			Certain += Candidate.Key <= HalfSize * HalfSize ? 1 : 0;
		}
		if (Certain >= MaxResults || HalfSize >= MaxSearchHalfSize)
		{
			break;
		}
	}

	Candidates.Sort([](const TPair<float, FMassEntityHandle>& A, const TPair<float, FMassEntityHandle>& B) { return A.Key < B.Key; });
	for (int32 Index = 0; Index < Candidates.Num() && OutEntities.Num() < MaxResults; ++Index)
	{
		OutEntities.Add(Candidates[Index].Value);
	}
}

void UCropoutWorldSubsystem::FindInBox(const FBox& Box, const ECropoutInteractableKindFlags Kinds, TArray<FMassEntityHandle>& OutEntities) const
{
	OutEntities.Reset();
	TArray<int32> Keys;
	GetGridKeys(Kinds, NAME_None, Keys);
	TArray<FCropoutGridItem> Found;
	for (const int32 Key : Keys)
	{
		if (Grids.IsValidIndex(Key))
		{
			Grids[Key]->Query(Box, Found);
		}
	}
	for (const FCropoutGridItem& Item : Found)
	{
		OutEntities.Add(Item.Entity);
	}
}

bool UCropoutWorldSubsystem::GetMeshBounds(const FMassEntityHandle Entity, FTransform& OutTransform, FBox& OutBounds) const
{
	const FCropoutInteractableTypeFragment* TypeFragment = GetTypeFragment(Entity);
	if (!TypeFragment)
	{
		return false;
	}
	const FMassEntityView View(*GetEntityManager(), Entity);
	const FCropoutInteractableFragment& Data = View.GetFragmentData<FCropoutInteractableFragment>();
	if (Data.bRemoved)
	{
		return false;
	}
	OutTransform = View.GetFragmentData<FTransformFragment>().GetTransform();
	const TArray<TObjectPtr<UStaticMesh>>& Meshes = TypeFragment->Type->Meshes;
	if (const UStaticMesh* Mesh = Meshes.IsValidIndex(Data.MeshIndex) ? Meshes[Data.MeshIndex] : nullptr)
	{
		OutBounds = Mesh->GetBoundingBox();
	}
	else
	{
		// A stage without a mesh (a site where nothing stands yet): its footprint.
		const FVector2D HalfSize = GetHalfSize(TypeFragment->TypeIndex, FTransform::Identity);
		OutBounds = FBox(FVector(-HalfSize, 0.0), FVector(HalfSize, 50.0));
	}
	return true;
}

bool UCropoutWorldSubsystem::IsAreaFree(const FVector Center, const FVector2D HalfSize, const float Yaw) const
{
	return IsAreaFreeOf(Center, HalfSize, Yaw, static_cast<int32>(ECropoutInteractableKindFlags::All));
}

bool UCropoutWorldSubsystem::IsAreaFreeOf(const FVector Center, const FVector2D HalfSize, const float Yaw, const int32 KindBits) const
{
	const ECropoutInteractableKindFlags Kinds = static_cast<ECropoutInteractableKindFlags>(KindBits);
	const double Radius = HalfSize.Size();
	const FVector2D Axis(FMath::Cos(FMath::DegreesToRadians(Yaw)), FMath::Sin(FMath::DegreesToRadians(Yaw)));

	// The grids store a cover of each footprint, so a query with the cover of this rectangle finds every candidate. Only the
	// grids of the kinds asked for are searched.
	TArray<int32> Keys;
	GetGridKeys(Kinds, NAME_None, Keys);
	TArray<FCropoutGridItem> Found;
	const FBox Box(Center - FVector(Radius, Radius, 1.0), Center + FVector(Radius, Radius, 1.0));
	for (const int32 Key : Keys)
	{
		if (!Grids.IsValidIndex(Key))
		{
			continue;
		}
		Found.Reset();
		Grids[Key]->Query(Box, Found);
		for (const FCropoutGridItem& Item : Found)
		{
			FCropoutInteractableInfo Info;
			if (!GetInfo(Item.Entity, Info))
			{
				continue;
			}
			const FVector2D OtherAxis(FMath::Cos(FMath::DegreesToRadians(Info.Yaw)), FMath::Sin(FMath::DegreesToRadians(Info.Yaw)));
			if (RectanglesOverlap(FVector2D(Center), Axis, HalfSize, FVector2D(Info.Location), OtherAxis, Info.HalfSize))
			{
				return false;
			}
		}
	}
	// Also the parts of bridges not built yet: a bridge has a right to the whole of its path.
	if (EnumHasAnyFlags(Kinds, ECropoutInteractableKindFlags::BridgeSegment))
	{
		for (const FCropoutBridge& Bridge : Bridges)
		{
			if (Bridge.bAlive && RectanglesOverlap(FVector2D(Center), Axis, HalfSize, Bridge.Center, Bridge.Axis, Bridge.HalfSize))
			{
				return false;
			}
		}
	}
	return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Work
// ---------------------------------------------------------------------------------------------------------------------

bool UCropoutWorldSubsystem::BeginWork(const FMassEntityHandle Entity, float& OutDuration)
{
	const FCropoutInteractableTypeFragment* TypeFragment = GetTypeFragment(Entity);
	FMassEntityManager* EntityManager = GetEntityManager();
	if (!TypeFragment)
	{
		return false;
	}
	const UCropoutInteractableType& Type = *TypeFragment->Type;
	const FMassEntityView View(*EntityManager, Entity);
	FCropoutInteractableFragment& Data = View.GetFragmentData<FCropoutInteractableFragment>();
	if (Data.bRemoved)
	{
		return false;
	}
	OutDuration = Type.CollectionTime;
	if (!View.HasTag<FCropoutCropTag>())
	{
		return View.HasTag<FCropoutResourceTag>();
	}

	// BP_BaseCrop "Farming Progress": the crop leaves Ready/Harvest, moves to the next stage (after the last one: back to the
	// first) and is ready again when its timer runs out: after the work, plus the growing time unless it starts over.
	if (Data.GetState() != ECropoutInteractableState::Ready && Data.GetState() != ECropoutInteractableState::Harvest)
	{
		return false; // another villager was faster
	}
	SetState(Entity, Data, ECropoutInteractableState::Idle);
	const int32 Stage = FMath::FloorToInt32(Data.Progress);
	Data.Progress = Stage >= Type.GetLastStage() ? 0.f : static_cast<float>(Stage + 1);
	View.GetFragmentData<FCropoutTimerFragment>().Remaining = Type.CollectionTime + (Data.Progress == 0.f ? 0.f : Type.CooldownTime);
	if (EntityManager->IsProcessing())
	{
		EntityManager->Defer().AddTag<FCropoutTimerActiveTag>(Entity);
	}
	else
	{
		EntityManager->AddTagToEntity(Entity, FCropoutTimerActiveTag::StaticStruct());
	}
	return true;
}

void UCropoutWorldSubsystem::OnTimerExpired(const FMassEntityHandle Entity)
{
	const FCropoutInteractableTypeFragment* TypeFragment = GetTypeFragment(Entity);
	if (!TypeFragment)
	{
		return;
	}
	const UCropoutInteractableType& Type = *TypeFragment->Type;
	const FMassEntityView View(*GetEntityManager(), Entity);
	FCropoutInteractableFragment& Data = View.GetFragmentData<FCropoutInteractableFragment>();
	if (Data.bRemoved || !View.HasTag<FCropoutCropTag>())
	{
		return;
	}
	// BP_BaseCrop "Set Ready": grown crops can be harvested, others need care again. The new stage becomes visible now.
	const FTransform& Transform = View.GetFragmentData<FTransformFragment>().GetTransform();
	const int32 Stage = FMath::Clamp(FMath::FloorToInt32(Data.Progress), 0, Type.GetLastStage());
	SetState(Entity, Data, Stage >= Type.GetLastStage() ? ECropoutInteractableState::Harvest : ECropoutInteractableState::Ready);
	ShowMesh(Type, Data, Transform, Stage);
}

bool UCropoutWorldSubsystem::TakeResource(const FMassEntityHandle Entity, uint8& OutResource, int32& OutQuantity)
{
	const FCropoutInteractableTypeFragment* TypeFragment = GetTypeFragment(Entity);
	if (!TypeFragment)
	{
		return false;
	}
	const UCropoutInteractableType& Type = *TypeFragment->Type;
	FCropoutInteractableFragment& Data = FMassEntityView(*GetEntityManager(), Entity).GetFragmentData<FCropoutInteractableFragment>();
	if (Data.bRemoved)
	{
		return false;
	}
	// BP_Resource "Remove Resource". An amount of -1 is never used up (crops).
	OutResource = Type.ResourceType;
	OutQuantity = Type.CollectionValue;
	if (Data.Amount != -1.f)
	{
		Data.Amount = FMath::Max(Data.Amount - Type.CollectionValue, 0.f);
		if (Data.Amount <= 0.f)
		{
			DestroyInteractable(Entity);
		}
	}
	return true;
}

float UCropoutWorldSubsystem::AddConstructionWork(const FMassEntityHandle Entity, const float Work)
{
	const FCropoutInteractableTypeFragment* TypeFragment = GetTypeFragment(Entity);
	if (!TypeFragment)
	{
		return 0.f;
	}
	const UCropoutInteractableType& Type = *TypeFragment->Type;
	FCropoutInteractableFragment& Data = FMassEntityView(*GetEntityManager(), Entity).GetFragmentData<FCropoutInteractableFragment>();
	if (Data.bRemoved || Data.GetState() != ECropoutInteractableState::UnderConstruction)
	{
		return 0.f;
	}
	// Only collected here. UCropoutConstructionProcessor applies it in the same frame, after the StateTrees: stage changes,
	// meshes and completion are in one place, whoever did the work.
	Data.PendingWork += Work;
	const float Progress = Data.Progress + Data.PendingWork / FMath::Max(Type.BuildDifficulty, 0.01f);
	return FMath::Max(0.f, Type.GetLastStage() - Progress);
}

void UCropoutWorldSubsystem::ApplyConstruction(const FMassEntityHandle Entity, const UCropoutInteractableType& Type, FCropoutInteractableFragment& Data,
	const FTransform& Transform)
{
	if (Data.bRemoved || Data.PendingWork <= 0.f)
	{
		return;
	}
	// BP_BuildingBase "ProgressConstruct": a new whole number is a new stage with its mesh; the last one is the building.
	Data.Progress += Data.PendingWork / FMath::Max(Type.BuildDifficulty, 0.01f);
	Data.PendingWork = 0.f;
	const int32 Stage = FMath::Clamp(FMath::FloorToInt32(Data.Progress), 0, Type.GetLastStage());
	ShowMesh(Type, Data, Transform, Stage);
	if (Data.Progress >= Type.GetLastStage())
	{
		CompleteConstruction(Entity, Type, Data, Transform);
	}
}

void UCropoutWorldSubsystem::CompleteConstruction(const FMassEntityHandle Entity, const UCropoutInteractableType& Type, FCropoutInteractableFragment& Data,
	const FTransform& Transform)
{
	Data.Progress = static_cast<float>(Type.GetLastStage());
	SetState(Entity, Data, ECropoutInteractableState::Idle);

	UWorld* World = GetWorld();
	AGameModeBase* GameMode = World ? World->GetAuthGameMode() : nullptr;
	if (GameMode && Type.VillagersOnComplete > 0)
	{
		CropoutBlueprintBridge::SpawnVillagers(*GameMode, Type.VillagersOnComplete);
	}
	if (GameMode && Type.bWinOnComplete)
	{
		CropoutBlueprintBridge::EndGame(*GameMode, true);
	}
	if (Data.Bridge != INDEX_NONE && Bridges.IsValidIndex(Data.Bridge))
	{
		FCropoutBridge& Bridge = Bridges[Data.Bridge];
		Bridge.Completed = FMath::Max(Bridge.Completed, Data.BridgeSegment + 1);
		SpawnNextBridgeSegment(Data.Bridge, 0.f);
	}
	// Called from the construction processor: the save runs in Tick, when the interactables can be queried.
	bSaveRequested = true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Bridges
// ---------------------------------------------------------------------------------------------------------------------

bool UCropoutWorldSubsystem::PlaceBridge(const TArray<FVector>& Path, const TSubclassOf<AActor> EndClass, const TSubclassOf<AActor> MiddleClass)
{
	const int32 EndType = FindType(EndClass);
	const int32 MiddleType = FindType(MiddleClass);
	if (Path.Num() < 2 || EndType == INDEX_NONE || MiddleType == INDEX_NONE)
	{
		UE_LOG(LogCropoutMass, Warning, TEXT("PlaceBridge: path of %d points, or the end/middle class is not an interactable type"), Path.Num());
		return false;
	}

	FCropoutBridge& Bridge = Bridges.AddDefaulted_GetRef();
	// As BPC_BridgeSpawn lays it out: every piece turned to the direction of the bridge, plus the yaw of its type at each end.
	const double DirectionYaw = (Path.Last() - Path[0]).GetSafeNormal2D().Rotation().Yaw;
	const UCropoutInteractableType& End = *Types[EndType];
	const UCropoutInteractableType& Middle = *Types[MiddleType];
	for (int32 Index = 0; Index < Path.Num(); ++Index)
	{
		const bool bFar = Index == Path.Num() - 1;
		const bool bEnd = Index == 0 || bFar;
		const float Yaw = bFar ? End.BridgeFarYaw : (bEnd ? End.BridgeNearYaw : Middle.BridgeNearYaw);
		Bridge.Segments.Emplace(FRotator(0.0, DirectionYaw + Yaw, 0.0), Path[Index]);
		Bridge.SegmentTypes.Add(bEnd ? EndType : MiddleType);
	}
	UpdateBridgeFootprint(Bridge);
	Bridge.bAlive = true;
	SpawnNextBridgeSegment(Bridges.Num() - 1, 0.f);
	return true;
}

void UCropoutWorldSubsystem::UpdateBridgeFootprint(FCropoutBridge& Bridge) const
{
	TArray<FVector> Points;
	for (const FTransform& Segment : Bridge.Segments)
	{
		Points.Add(Segment.GetLocation());
	}
	const FVector2D Half = Bridge.SegmentTypes.IsEmpty() ? FVector2D(150.0) : GetHalfSize(Bridge.SegmentTypes[0], Bridge.Segments[0]);
	BridgeFootprint(Points, Half.Y, Half.X, Bridge.Center, Bridge.Axis, Bridge.HalfSize);
}

void UCropoutWorldSubsystem::SpawnNextBridgeSegment(const int32 BridgeIndex, const float Progress)
{
	const FCropoutBridge& Bridge = Bridges[BridgeIndex];
	const int32 Segment = Bridge.Completed;
	if (!Bridge.Segments.IsValidIndex(Segment))
	{
		return; // finished
	}
	// Only the next piece exists as a construction site. Villagers cannot pick a piece further away, and they reach this one
	// only from the finished part: the bridge grows from the shore where it was placed.
	FPendingSpawn Spawn{Bridge.SegmentTypes[Segment], Bridge.Segments[Segment], Progress, 0.f, 0, true};
	Spawn.Bridge = BridgeIndex;
	Spawn.BridgeSegment = Segment;
	RequestSpawn(Spawn);
}

void UCropoutWorldSubsystem::AttachToBridge(const FMassEntityHandle Entity, const int32 BridgeIndex, const int32 Segment)
{
	FMassEntityManager* EntityManager = GetEntityManager();
	if (EntityManager && EntityManager->IsEntityActive(Entity))
	{
		FCropoutInteractableFragment& Data = FMassEntityView(*EntityManager, Entity).GetFragmentData<FCropoutInteractableFragment>();
		Data.Bridge = BridgeIndex;
		Data.BridgeSegment = Segment;
	}
}

bool UCropoutWorldSubsystem::CheckBridgePlacement(const TArray<FVector>& Path, const float HalfWidth)
{
	TArray<int32> InTheWay;
	if (Path.Num() >= 2)
	{
		FVector2D Center, Axis, Half;
		BridgeFootprint(Path, HalfWidth, 0.0, Center, Axis, Half);
		for (int32 Index = 0; Index < Bridges.Num(); ++Index)
		{
			if (Bridges[Index].bAlive && RectanglesOverlap(Center, Axis, Half, Bridges[Index].Center, Bridges[Index].Axis, Bridges[Index].HalfSize))
			{
				InTheWay.Add(Index);
			}
		}
	}

	// Show the bridges in the way as they will look when finished. Rebuilt only when the set changes, not every frame.
	if (InTheWay != GhostBridges)
	{
		ClearBridgeGhosts();
		GhostBridges = InTheWay;
		for (const int32 Index : GhostBridges)
		{
			const FCropoutBridge& Bridge = Bridges[Index];
			for (int32 Segment = 0; Segment < Bridge.Segments.Num(); ++Segment)
			{
				const UCropoutInteractableType* Type = GetType(Bridge.SegmentTypes[Segment]);
				UStaticMesh* Mesh = Type && !Type->Meshes.IsEmpty() ? Type->Meshes.Last().Get() : nullptr;
				if (Pool && Mesh)
				{
					GhostInstances.Add(Pool->Add(Mesh, Bridge.Segments[Segment], ECropoutPoolKind::Ghost, false));
				}
			}
		}
	}
	return InTheWay.IsEmpty();
}

void UCropoutWorldSubsystem::ClearBridgeGhosts()
{
	if (Pool)
	{
		for (FCropoutInstanceRef& Ref : GhostInstances)
		{
			Pool->Remove(Ref);
		}
	}
	GhostInstances.Reset();
	GhostBridges.Reset();
}

// ---------------------------------------------------------------------------------------------------------------------
// Saving
// ---------------------------------------------------------------------------------------------------------------------

TArray<FCropoutInteractableRecord> UCropoutWorldSubsystem::GetInteractableRecords() const
{
	// Gathered with a query, chunk by chunk: the type comes once per chunk from its shared fragment.
	TArray<FCropoutInteractableRecord> Records;
	ForEachInteractableChunk([this, &Records](FMassExecutionContext& Context, const FCropoutInteractableTypeFragment& TypeFragment)
	{
		if (!TypeClasses.IsValidIndex(TypeFragment.TypeIndex))
		{
			return;
		}
		UClass* Class = TypeClasses[TypeFragment.TypeIndex].Get();
		const TConstArrayView<FTransformFragment> Transforms = Context.GetFragmentView<FTransformFragment>();
		const TConstArrayView<FCropoutInteractableFragment> Interactables = Context.GetFragmentView<FCropoutInteractableFragment>();
		for (FMassExecutionContext::FEntityIterator It = Context.CreateEntityIterator(); It; ++It)
		{
			const FCropoutInteractableFragment& Data = Interactables[It];
			if (Data.bRemoved || Data.Bridge != INDEX_NONE)
			{
				continue; // bridge pieces are saved with their bridge
			}
			FCropoutInteractableRecord& Record = Records.AddDefaulted_GetRef();
			Record.ActorClass = Class;
			Record.Transform = Transforms[It].GetTransform();
			Record.Progress = Data.Progress;
			Record.Amount = Data.Amount;
			Record.Mesh = Data.MeshIndex;
			Record.bUnderConstruction = Data.GetState() == ECropoutInteractableState::UnderConstruction;
		}
	});
	// Placed in this frame but not created yet (entities are created in Tick, outside Mass processing): saved as well, or a
	// building placed right before a save would be lost.
	for (const FPendingSpawn& Spawn : PendingSpawns)
	{
		if (Spawn.Bridge == INDEX_NONE && TypeClasses.IsValidIndex(Spawn.TypeIndex))
		{
			FCropoutInteractableRecord& Record = Records.AddDefaulted_GetRef();
			Record.ActorClass = TypeClasses[Spawn.TypeIndex].Get();
			Record.Transform = Spawn.Transform;
			Record.Progress = Spawn.Progress;
			Record.Amount = Spawn.Amount;
			Record.Mesh = Spawn.MeshIndex;
			Record.bUnderConstruction = Spawn.bUnderConstruction;
		}
	}
	return Records;
}

TArray<FCropoutBridgeRecord> UCropoutWorldSubsystem::GetBridgeRecords() const
{
	// Progress of the piece each bridge is building: only bridge pieces under construction, selected by their tags.
	TMap<int32, float> CurrentProgress;
	if (FMassEntityManager* EntityManager = GetEntityManager(); EntityManager && !EntityManager->IsProcessing())
	{
		FMassEntityQuery Query(EntityManager->AsShared());
		Query.AddRequirement<FCropoutInteractableFragment>(EMassFragmentAccess::ReadOnly);
		Query.AddTagRequirement<FCropoutBridgeSegmentTag>(EMassFragmentPresence::All);
		Query.AddTagRequirement<FCropoutUnderConstructionTag>(EMassFragmentPresence::All);
		FMassExecutionContext Context(*EntityManager);
		Query.ForEachEntityChunk(Context, [this, &CurrentProgress](FMassExecutionContext& ChunkContext)
		{
			const TConstArrayView<FCropoutInteractableFragment> Interactables = ChunkContext.GetFragmentView<FCropoutInteractableFragment>();
			for (const FCropoutInteractableFragment& Data : Interactables)
			{
				if (!Data.bRemoved && Bridges.IsValidIndex(Data.Bridge) && Data.BridgeSegment == Bridges[Data.Bridge].Completed)
				{
					CurrentProgress.Add(Data.Bridge, Data.Progress);
				}
			}
		});
	}

	TArray<FCropoutBridgeRecord> Records;
	for (int32 Index = 0; Index < Bridges.Num(); ++Index)
	{
		const FCropoutBridge& Bridge = Bridges[Index];
		if (!Bridge.bAlive)
		{
			continue;
		}
		FCropoutBridgeRecord& Record = Records.AddDefaulted_GetRef();
		Record.Segments = Bridge.Segments;
		for (const int32 Type : Bridge.SegmentTypes)
		{
			Record.SegmentClasses.Add(TypeClasses.IsValidIndex(Type) ? TypeClasses[Type].Get() : nullptr);
		}
		Record.CompletedSegments = Bridge.Completed;
		Record.CurrentProgress = CurrentProgress.FindRef(Index);
	}
	return Records;
}

void UCropoutWorldSubsystem::LoadInteractables(const TArray<FCropoutInteractableRecord>& Records, const TArray<FCropoutBridgeRecord>& BridgeRecords)
{
	RemoveAll();
	for (const FCropoutInteractableRecord& Record : Records)
	{
		const int32 TypeIndex = FindType(Record.ActorClass.LoadSynchronous());
		if (TypeIndex != INDEX_NONE)
		{
			RequestSpawn(FPendingSpawn{TypeIndex, Record.Transform, Record.Progress, Record.Amount, Record.Mesh, Record.bUnderConstruction});
		}
	}
	for (const FCropoutBridgeRecord& Record : BridgeRecords)
	{
		if (Record.Segments.Num() < 2 || Record.SegmentClasses.Num() != Record.Segments.Num())
		{
			continue;
		}
		const int32 BridgeIndex = Bridges.AddDefaulted();
		FCropoutBridge& Bridge = Bridges[BridgeIndex];
		Bridge.Segments = Record.Segments;
		bool bValid = true;
		for (const TSoftClassPtr<AActor>& Class : Record.SegmentClasses)
		{
			const int32 Type = FindType(Class.LoadSynchronous());
			bValid &= Type != INDEX_NONE;
			Bridge.SegmentTypes.Add(Type);
		}
		if (!bValid)
		{
			Bridges.Pop();
			continue;
		}
		Bridge.Completed = FMath::Clamp(Record.CompletedSegments, 0, Bridge.Segments.Num());
		UpdateBridgeFootprint(Bridge);
		Bridge.bAlive = true;
		for (int32 Segment = 0; Segment < Bridge.Completed; ++Segment)
		{
			FPendingSpawn Spawn{Bridge.SegmentTypes[Segment], Bridge.Segments[Segment], 0.f, 0.f, 0, false};
			Spawn.Bridge = BridgeIndex;
			Spawn.BridgeSegment = Segment;
			RequestSpawn(Spawn);
		}
		SpawnNextBridgeSegment(BridgeIndex, Record.CurrentProgress);
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// Cursor stand-ins
// ---------------------------------------------------------------------------------------------------------------------

FMassEntityHandle UCropoutWorldSubsystem::GetProxyEntity(const AActor* Actor) const
{
	const ACropoutInteractableProxy* Proxy = Cast<ACropoutInteractableProxy>(Actor);
	return Proxy && GetTypeFragment(Proxy->GetEntity()) ? Proxy->GetEntity() : FMassEntityHandle();
}

bool UCropoutWorldSubsystem::GetProxyFootprint(const AActor* Proxy, FVector& Center, FVector2D& HalfSize, float& Yaw) const
{
	FCropoutInteractableInfo Info;
	if (!GetInfo(GetProxyEntity(Proxy), Info))
	{
		return false;
	}
	Center = Info.Location;
	HalfSize = Info.HalfSize;
	Yaw = Info.Yaw;
	return true;
}

void UCropoutWorldSubsystem::UpdateCursorProxies()
{
	const UCropoutVillagerSubsystem* Villagers = UWorld::GetSubsystem<UCropoutVillagerSubsystem>(GetWorld());
	const TOptional<FVector>& Cursor = Villagers ? Villagers->GetCursorLocation() : TOptional<FVector>();
	TArray<FMassEntityHandle> Nearest;
	if (Cursor.IsSet())
	{
		FindNearest(Cursor.GetValue(), ECropoutInteractableKindFlags::All, NAME_None, Proxies.Num(), Nearest);
		const double Radius = GetDefault<UCropoutMassSettings>()->CursorProxyRadius;
		Nearest.RemoveAll([this, &Cursor, Radius](const FMassEntityHandle Entity)
		{
			FCropoutInteractableInfo Info;
			return !GetInfo(Entity, Info) || FVector::Dist2D(Info.Location, Cursor.GetValue()) > Radius + Info.HalfSize.GetMax();
		});
	}

	// Keep stand-ins that still show one of the nearest: the player's hovered actor must not change under the cursor.
	TArray<ACropoutInteractableProxy*> Free;
	for (ACropoutInteractableProxy* Proxy : Proxies)
	{
		if (!Proxy)
		{
			continue;
		}
		if (!Nearest.Remove(Proxy->GetEntity()))
		{
			Free.Add(Proxy);
		}
	}
	for (ACropoutInteractableProxy* Proxy : Free)
	{
		FCropoutInteractableInfo Info;
		if (!Nearest.IsEmpty() && GetInfo(Nearest.Pop(EAllowShrinking::No), Info))
		{
			// The type's labels first: the first one names the job of a villager sent there. Then the state, as the actor tag
			// the player Blueprint knows ("Build", "Ready", "Harvest").
			TArray<FName> Labels = Info.Type->Labels;
			const FCropoutInteractableFragment& Data = FMassEntityView(*GetEntityManager(), Info.Entity).GetFragmentData<FCropoutInteractableFragment>();
			const FName StateLabel = StateToLabel(Data.GetState());
			if (!StateLabel.IsNone())
			{
				Labels.AddUnique(StateLabel);
			}
			Proxy->Show(Info.Entity, Info.Location, Info.HalfSize, ProxyHalfHeight, Info.Yaw, Labels);
		}
		else if (Proxy->GetEntity().IsSet())
		{
			Proxy->Hide();
		}
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// NavMesh regions
// ---------------------------------------------------------------------------------------------------------------------

const ARecastNavMesh* UCropoutWorldSubsystem::GetNavMesh() const
{
	const UNavigationSystemV1* NavSystem = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
	return NavSystem ? Cast<ARecastNavMesh>(NavSystem->GetNavDataForProps(VillagerAgent)) : nullptr;
}

void UCropoutWorldSubsystem::UpdateNavRegions(const float DeltaTime)
{
	const ARecastNavMesh* NavMesh = GetNavMesh();
	if (!NavMesh)
	{
		return;
	}
	// The NavMesh counts every tile it rebuilds. A changed count means "changed", the delay waits for a series of changes to end.
	const uint64 UpdateCount = NavMesh->GetTotalUpdatedTilesCount();
	if (UpdateCount != SeenNavUpdateCount)
	{
		SeenNavUpdateCount = UpdateCount;
		NavQuietTime = 0.f;
		return;
	}
	NavQuietTime += DeltaTime;
	const bool bStale = !NavRegions.IsBuilt() || NavRegions.BuiltFromUpdateCount != UpdateCount;
	if (bStale && NavQuietTime >= GetDefault<UCropoutMassSettings>()->NavRegionRebuildDelay)
	{
		NavRegions.Rebuild(*NavMesh);
		UE_LOG(LogCropoutMass, Verbose, TEXT("NavMesh regions: %d"), NavRegions.GetNumRegions());
	}
}

int32 UCropoutWorldSubsystem::GetNavRegion(const FVector& Location) const
{
	const ARecastNavMesh* NavMesh = GetNavMesh();
	if (!NavMesh || !NavRegions.IsBuilt() || NavRegions.BuiltFromUpdateCount != NavMesh->GetTotalUpdatedTilesCount())
	{
		return INDEX_NONE; // unknown while the NavMesh changes
	}
	return NavRegions.FindRegion(*NavMesh, Location, GetDefault<UCropoutMassSettings>()->NavProjectionExtent);
}

bool UCropoutWorldSubsystem::AreConnected(const FVector& From, const FVector& To) const
{
	const int32 A = GetNavRegion(From);
	const int32 B = GetNavRegion(To);
	return A == INDEX_NONE || B == INDEX_NONE || A == B;
}

bool UCropoutWorldSubsystem::FindWalkableStart(const FVector& Location, FVector& OutStart) const
{
	OutStart = Location;
	const ARecastNavMesh* NavMesh = GetNavMesh();
	if (!NavMesh || !NavRegions.IsBuilt() || NavRegions.BuiltFromUpdateCount != NavMesh->GetTotalUpdatedTilesCount())
	{
		return true; // unknown while the NavMesh changes: assume that all is well, the request is repeated if it fails
	}
	const UCropoutMassSettings* Settings = GetDefault<UCropoutMassSettings>();
	// As far as the path search looks around its start point. With the larger projection extent a villager in a hole would
	// count as standing on the ground beside it.
	const double Reach = VillagerAgent.AgentRadius;
	const FVector Extent(Reach, Reach, Settings->NavProjectionExtent.Z);
	auto IsWalkable = [this, NavMesh, Settings, &Extent](const FVector& Point)
	{
		const int32 Region = NavRegions.FindRegion(*NavMesh, Point, Extent);
		return Region != INDEX_NONE && NavRegions.GetRegionArea(Region) >= Settings->MinWalkableRegionArea;
	};
	if (IsWalkable(Location))
	{
		return true;
	}

	// Trapped: rings around the villager, the nearest first.
	constexpr int32 NumDirections = 16;
	for (double Radius = Reach; Radius <= Settings->TrappedEscapeRadius; Radius += Reach)
	{
		for (int32 Index = 0; Index < NumDirections; ++Index)
		{
			const FVector Point = Location + FVector::ForwardVector.RotateAngleAxis(Index * 360.0 / NumDirections, FVector::UpVector) * Radius;
			FNavLocation OnGround;
			if (IsWalkable(Point) && NavMesh->ProjectPoint(Point, OnGround, Extent))
			{
				OutStart = OnGround.Location;
				return true;
			}
		}
	}
	return false;
}
