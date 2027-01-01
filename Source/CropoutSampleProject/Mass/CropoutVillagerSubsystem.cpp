#include "Mass/CropoutVillagerSubsystem.h"
#include "Mass/CropoutWorldSubsystem.h"
#include "Engine/DataTable.h"
#include "Engine/World.h"
#include "Mass/CropoutMassSettings.h"
#include "Mass/CropoutNavigation.h"
#include "Mass/CropoutMassTypes.h"
#include "Mass/CropoutVillagerAvatar.h"
#include "Mass/CropoutVillagerProcessors.h"
#include "Mass/CropoutWorkAccess.h"
#include "Mass/EntityFragments.h"
#include "MassCommonFragments.h"
#include "MassEntityConfigAsset.h"
#include "MassEntityManager.h"
#include "MassEntitySubsystem.h"
#include "MassEntityView.h"
#include "MassSignalSubsystem.h"
#include "MassSpawnerSubsystem.h"
#include "MassStateTreeFragments.h"
#include "MassStateTreeSubsystem.h"
#include "MassStateTreeTypes.h"
#include "NavigationSystem.h"
#include "Segments/CropoutSegmentVillagers.h"
#include "StateTreeInstanceData.h"

bool UCropoutVillagerSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	// Not in editor worlds: the villagers only exist while playing.
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UCropoutVillagerSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);

	const UCropoutMassSettings* Settings = GetDefault<UCropoutMassSettings>();
	VillagerConfig = Settings->VillagerConfig.LoadSynchronous();
	JobTable = Settings->JobTable.LoadSynchronous();
	Grid.Initialize(Settings->VillagerGridCellSize); // before the first villager: Mass processes only after this
	Places.Initialize(Settings->PlaceSpacing * 2.f);
}

bool UCropoutVillagerSubsystem::IsPlaceFree(const FVector& Place, const FMassEntityHandle Villager) const
{
	// A little less than the spacing: neighbours on a circle, or moved by the projection on the NavMesh, are slightly closer.
	const double MinDistance = GetDefault<UCropoutMassSettings>()->PlaceSpacing * 0.85;
	TArray<FCropoutGridItem, TInlineAllocator<16>> Near;
	Places.Query(FBox::BuildAABB(Place, FVector(MinDistance)), Near);
	const FVector2f Place2D(FVector2D(Place.X, Place.Y));
	return !Near.ContainsByPredicate([&Place2D, Villager, MinDistance](const FCropoutGridItem& Item)
	{
		return Item.Entity != Villager && FVector2f::DistSquared(Item.Location, Place2D) < FMath::Square(MinDistance);
	});
}

void UCropoutVillagerSubsystem::TakePlace(const FVector& Place, const FMassEntityHandle Villager, FCropoutPathRequestFragment& Request)
{
	ReleasePlace(Villager, Request);
	Request.PlaceCell = Places.Add(FCropoutGridItem{Villager, FVector2f(FVector2D(Place.X, Place.Y))}, FBox::BuildAABB(Place, FVector::OneVector));
	Request.bHasPlace = true;
}

void UCropoutVillagerSubsystem::ReleasePlace(const FMassEntityHandle Villager, FCropoutPathRequestFragment& Request)
{
	if (Request.bHasPlace)
	{
		Places.Remove(FCropoutGridItem{Villager}, Request.PlaceCell);
		Request.bHasPlace = false;
	}
}

TStatId UCropoutVillagerSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UCropoutVillagerSubsystem, STATGROUP_Tickables);
}

FMassEntityManager* UCropoutVillagerSubsystem::GetEntityManager() const
{
	UMassEntitySubsystem* EntitySubsystem = UWorld::GetSubsystem<UMassEntitySubsystem>(GetWorld());
	return EntitySubsystem ? &EntitySubsystem->GetMutableEntityManager() : nullptr;
}

void UCropoutVillagerSubsystem::Tick(const float DeltaTime)
{
	Super::Tick(DeltaTime);

	// RequiresDeferredCommands: see SpawnVillager.
	const FMassEntityManager* EntityManager = GetEntityManager();
	if (PendingSpawns.IsEmpty() || !EntityManager || EntityManager->RequiresDeferredCommands())
	{
		return;
	}
	// Take the list first: spawning could add new requests while we loop over it.
	const TArray<FCropoutVillagerRecord> Records = MoveTemp(PendingSpawns);
	PendingSpawns.Reset();
	for (const FCropoutVillagerRecord& Record : Records)
	{
		SpawnNow(Record);
	}
}

// Creating an entity changes the memory that processors loop over, so it is forbidden while they run. This happens here
// for real: a villager finishes a house (StateTree task, called by a processor) > the house Blueprint asks the game mode for
// two new villagers > SpawnVillager. RequiresDeferredCommands() is the engine's answer to "must changes to entities
// wait right now?". If so, the request waits for the next Tick of this subsystem.
// Inside a processor one would normally use Context.Defer(), which queues commands until processing is done. A list of our
// own is simpler here, because spawning from a config is more than a single command.
void UCropoutVillagerSubsystem::SpawnVillager(const FVector Location, const FName Job)
{
	FCropoutVillagerRecord Record;
	Record.Location = Location;
	Record.Job = Job;

	const FMassEntityManager* EntityManager = GetEntityManager();
	if (!EntityManager || EntityManager->RequiresDeferredCommands())
	{
		PendingSpawns.Add(Record);
		return;
	}
	SpawnNow(Record);
}

void UCropoutVillagerSubsystem::SpawnNow(const FCropoutVillagerRecord& Record)
{
	UWorld* World = GetWorld();
	UMassSpawnerSubsystem* Spawner = UWorld::GetSubsystem<UMassSpawnerSubsystem>(World);
	if (!VillagerConfig || !Spawner)
	{
		UE_LOG(LogCropoutMass, Error, TEXT("Cannot spawn a villager: set the villager config in Project Settings > Game > Cropout Mass."));
		return;
	}

	// Config asset > template: the first call runs BuildTemplate of all traits, later calls return the stored result.
	const FMassEntityTemplate& Template = VillagerConfig->GetOrCreateEntityTemplate(*World);
	if (!Template.IsValid())
	{
		UE_LOG(LogCropoutMass, Error, TEXT("%s does not produce a valid entity template."), *VillagerConfig->GetName());
		return;
	}

	// Start on the NavMesh. Nothing pulls an entity down to the floor: there is no physics and no character movement. The
	// height only follows the points of a path, so a villager spawned in the air would stay there until its first walk.
	FVector Location = Record.Location;
	FNavLocation NavLocation;
	const UNavigationSystemV1* NavSystem = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World);
	if (NavSystem && NavSystem->ProjectPointToNavigation(Location, NavLocation, GetDefault<UCropoutMassSettings>()->NavProjectionExtent))
	{
		Location = NavLocation.Location;
	}

	// Observers are processors that react when a fragment is added to or removed from an entity. One of them copies the
	// start position into the move target. As long as we hold the creation context they wait, so they see the values that
	// are set below and not an entity at the world origin. They run when CreationContext goes out of scope at the end of
	// this function.
	// The StateTree is not started here: an ordinary processor (UMassStateTreeActivationProcessor) finds entities whose
	// tree does not run yet and starts it when Mass is processed next.
	TArray<FMassEntityHandle> Spawned;
	const TSharedPtr<FMassEntityManager::FEntityCreationContext> CreationContext = Spawner->SpawnEntities(Template, 1, Spawned);
	if (Spawned.IsEmpty())
	{
		return;
	}

	// FMassEntityView is the way to reach the data of ONE entity from outside of a processor. It looks up where the entity is
	// stored, so it is slower than a query: good for single events like this one, wrong for a loop over everyone every frame.
	// Use it at once and do not keep it, because the entity can move in memory.
	const FMassEntityView View(*GetEntityManager(), Spawned[0]);
	const FCropoutVillagerParameters& Parameters = View.GetConstSharedFragmentData<FCropoutVillagerParameters>();
	View.GetFragmentData<FTransformFragment>().SetTransform(FTransform(FRotator(0.0, FMath::FRandRange(0.0, 360.0), 0.0), Location));
	View.GetFragmentData<FCropoutVillagerVisualFragment>().AppearanceSeed = FMath::Rand();
	// The NavMesh trait adds these with the engine's default size. The size decides which NavMesh is searched for paths: this
	// project has a second agent ("EdgePadding", radius 400), so it has to match the agent "Main".
	// "DataPtr" returns null if the entity has no such fragment, "Data" expects it to be there.
	if (FAgentRadiusFragment* Radius = View.GetFragmentDataPtr<FAgentRadiusFragment>())
	{
		Radius->Radius = Parameters.AgentRadius;
	}
	if (FAgentHeightFragment* Height = View.GetFragmentDataPtr<FAgentHeightFragment>())
	{
		Height->Height = Parameters.AgentHeight;
	}
	if (IsValidJob(Record.Job))
	{
		View.GetFragmentData<FCropoutVillagerFragment>().Job = Record.Job;
	}
	Villagers.Add(Spawned[0]);
}

bool UCropoutVillagerSubsystem::RemoveVillager(const FMassEntityHandle Villager, FCropoutVillagerRecord& OutRecord, int32& OutAppearanceSeed)
{
	const FMassEntityManager* EntityManager = GetEntityManager();
	UMassSpawnerSubsystem* Spawner = UWorld::GetSubsystem<UMassSpawnerSubsystem>(GetWorld());
	if (!EntityManager || !Spawner || EntityManager->RequiresDeferredCommands() || !Villagers.Contains(Villager) || !EntityManager->IsEntityActive(Villager))
	{
		return false;
	}
	{
		const FMassEntityView View(*EntityManager, Villager);
		OutRecord.Location = View.GetFragmentData<FTransformFragment>().GetTransform().GetLocation();
		OutRecord.Job = View.GetFragmentData<FCropoutVillagerFragment>().Job;
		OutAppearanceSeed = View.GetFragmentData<FCropoutVillagerVisualFragment>().AppearanceSeed;
	}
	if (UCropoutWorkAccessSubsystem* WorkAccess = UWorld::GetSubsystem<UCropoutWorkAccessSubsystem>(GetWorld()))
	{
		WorkAccess->Leave(Villager);
	}
	// Observers do the rest: the engine stops the StateTree (ExitState of the running tasks) and returns the avatar to its pool,
	// UCropoutVillagerGridRemover empties the grid cell and the place.
	Spawner->DestroyEntities({Villager});
	Villagers.RemoveSwap(Villager);
	return true;
}

void UCropoutVillagerSubsystem::LeaveGrid(const FMassEntityHandle Villager)
{
	const FMassEntityManager* EntityManager = GetEntityManager();
	FCropoutVillagerGridCellFragment* Cell = EntityManager && EntityManager->IsEntityActive(Villager)
		? FMassEntityView(*EntityManager, Villager).GetFragmentDataPtr<FCropoutVillagerGridCellFragment>() : nullptr;
	if (Cell && Cell->bInGrid)
	{
		Grid.Remove(FCropoutGridItem{Villager}, Cell->Cell);
		Cell->bInGrid = false;
	}
}

bool UCropoutVillagerSubsystem::IsValidJob(const FName Job) const
{
	return !Job.IsNone() && JobTable && JobTable->GetRowMap().Contains(Job);
}

// Static and without a tree notification, because the StateTree task Cropout Set Job uses it from inside the tree.
void UCropoutVillagerSubsystem::ApplyJob(FCropoutVillagerFragment& Villager, const FName Job)
{
	if (Villager.Job != Job)
	{
		Villager.Job = Job;
		Villager.WorkTarget.Reset();
		Villager.DropOffTarget.Reset();
		Villager.SetCommand(FCropoutTargetRef()); // it belonged to the old job
		Villager.ClearCarried();
	}
}

// The way of an order: the player drags from a villager to a target > UCropoutSelectionSubsystem finds both and calls
// CommandEntity for every selected villager > the job and the target are written to the entity > its StateTree is told to
// choose again. The first label of the target names the job, as in the original game ("Wood" on a tree, "Build" on a site).
void UCropoutVillagerSubsystem::CommandVillager(ACropoutVillagerAvatar* Avatar, AActor* Target)
{
	if (!Avatar || !Target)
	{
		return;
	}
	// A cursor stand-in passes on the interactable entity it shows.
	const UCropoutWorldSubsystem* WorldSubsystem = UWorld::GetSubsystem<UCropoutWorldSubsystem>(GetWorld());
	const FMassEntityHandle Interactable = WorldSubsystem ? WorldSubsystem->GetProxyEntity(Target) : FMassEntityHandle();
	CommandEntity(Avatar->GetEntity(), Interactable.IsSet() ? FCropoutTargetRef::FromEntity(Interactable) : FCropoutTargetRef::FromActor(Target));
}

FName UCropoutVillagerSubsystem::GetJobFor(const FCropoutTargetRef& Target) const
{
	FName Job;
	if (Target.IsEntity())
	{
		const UCropoutWorldSubsystem* WorldSubsystem = UWorld::GetSubsystem<UCropoutWorldSubsystem>(GetWorld());
		Job = WorldSubsystem ? WorldSubsystem->GetFirstLabel(Target.Entity) : NAME_None;
	}
	else if (const AActor* Actor = Target.GetActor())
	{
		Job = Actor->Tags.IsEmpty() ? NAME_None : Actor->Tags[0];
	}
	return IsValidJob(Job) ? Job : NAME_None;
}

void UCropoutVillagerSubsystem::CommandEntity(const FMassEntityHandle Entity, const FCropoutTargetRef& Target)
{
	const FMassEntityManager* EntityManager = GetEntityManager();
	const FName Job = GetJobFor(Target);
	if (Job.IsNone() || !EntityManager || !EntityManager->IsEntityActive(Entity))
	{
		return;
	}
	FCropoutVillagerFragment* Villager = FMassEntityView(*EntityManager, Entity).GetFragmentDataPtr<FCropoutVillagerFragment>();
	if (!Villager)
	{
		return;
	}
	ApplyJob(*Villager, Job);
	// Cropout Find Nearest Target comes back to it until it is used up, and only then chooses by itself.
	Villager->SetCommand(Target);
	NotifyJobChanged(Entity);
}

// Two things are needed to interrupt a Mass StateTree:
//   - an EVENT, which tells the tree why: the Root state has a transition for this tag, with high priority
//   - a SIGNAL, which tells Mass that this entity's tree has to be ticked. Mass trees do not tick every frame (see
//     CropoutVillagerTasks.h). Without the signal the event would wait until the villager wakes up for another reason.
// The tree's runtime data lives in UMassStateTreeSubsystem. The entity only stores a handle to it.
void UCropoutVillagerSubsystem::NotifyJobChanged(const FMassEntityHandle Entity) const
{
	UMassStateTreeSubsystem* StateTrees = UWorld::GetSubsystem<UMassStateTreeSubsystem>(GetWorld());
	UMassSignalSubsystem* Signals = UWorld::GetSubsystem<UMassSignalSubsystem>(GetWorld());
	const FMassStateTreeInstanceFragment* Instance = FMassEntityView(*GetEntityManager(), Entity).GetFragmentDataPtr<FMassStateTreeInstanceFragment>();
	if (!StateTrees || !Signals || !Instance)
	{
		return;
	}
	if (FStateTreeInstanceData* InstanceData = StateTrees->GetInstanceData(Instance->InstanceHandle))
	{
		InstanceData->GetMutableEventQueue().SendEvent(StateTrees, CropoutTags::Villager_JobChanged);
		Signals->SignalEntity(UE::Mass::Signals::NewStateTreeTaskRequired, Entity);
	}
}

TArray<FCropoutVillagerRecord> UCropoutVillagerSubsystem::GetVillagerRecords() const
{
	TArray<FCropoutVillagerRecord> Records;
	if (const FMassEntityManager* EntityManager = GetEntityManager())
	{
		for (const FMassEntityHandle Entity : Villagers)
		{
			// Few villagers and only when saving, so single views are fine here instead of a query.
			if (EntityManager->IsEntityActive(Entity))
			{
				const FMassEntityView View(*EntityManager, Entity);
				FCropoutVillagerRecord& Record = Records.AddDefaulted_GetRef();
				Record.Location = View.GetFragmentData<FTransformFragment>().GetTransform().GetLocation();
				Record.Job = View.GetFragmentData<FCropoutVillagerFragment>().Job;
				if (const FCropoutBelowGroundFragment& Below = View.GetFragmentData<FCropoutBelowGroundFragment>(); Below.bBelow)
				{
					Record.Location = Below.Surface;
					Record.bBelowGround = true;
				}
			}
		}
	}
	// Villagers waiting for the next tick must not be lost by a save in between.
	Records.Append(PendingSpawns);
	return Records;
}

int32 UCropoutVillagerSubsystem::GetVillagerCount() const
{
	return Villagers.Num() + PendingSpawns.Num();
}
