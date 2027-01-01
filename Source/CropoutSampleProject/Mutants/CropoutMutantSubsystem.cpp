#include "Mutants/CropoutMutantSubsystem.h"
#include "Algo/Reverse.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Mass/CropoutMassSettings.h"
#include "Mass/CropoutMassTypes.h"
#include "Mass/CropoutVillagerSubsystem.h"
#include "Mass/EntityFragments.h"
#include "MassEntityConfigAsset.h"
#include "MassEntityManager.h"
#include "MassEntitySubsystem.h"
#include "MassEntityView.h"
#include "MassSignalSubsystem.h"
#include "MassSpawnerSubsystem.h"
#include "MassStateTreeTypes.h"
#include "Mutants/CropoutDayNightSubsystem.h"
#include "Mutants/CropoutMutantData.h"
#include "Mutants/CropoutMutantEntity.h"
#include "Mutants/CropoutUndergroundSubsystem.h"
#include "NavigationData.h"
#include "NavigationSystem.h"

namespace
{
	/** After an attack that could not start, because nobody is near the tunnels. */
	constexpr float RetryDelay = 5.f;

	FAutoConsoleCommandWithWorld AttackCommand(TEXT("Cropout.Attack"), TEXT("The mutants attack now, at any time of day."),
		FConsoleCommandWithWorldDelegate::CreateLambda([](const UWorld* World)
		{
			UCropoutMutantSubsystem* Mutants = UWorld::GetSubsystem<UCropoutMutantSubsystem>(World);
			if (Mutants && !Mutants->StartAttack())
			{
				UE_LOG(LogCropoutMass, Display, TEXT("No attack: one is running, or there are not enough villagers near the tunnels."));
			}
		}));

	FAutoConsoleCommandWithWorldAndArgs NoiseCommand(TEXT("Cropout.Noise"), TEXT("Makes a noise: X Y Label, e.g. 1000 -500 Stone"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			UCropoutMutantSubsystem* Mutants = UWorld::GetSubsystem<UCropoutMutantSubsystem>(World);
			if (Mutants && Args.Num() == 3)
			{
				Mutants->ReportWork(FVector(FCString::Atod(*Args[0]), FCString::Atod(*Args[1]), 0.0), FName(*Args[2]));
			}
		}));
}

bool UCropoutMutantSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UCropoutMutantSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UCropoutMutantSubsystem, STATGROUP_Tickables);
}

void UCropoutMutantSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	Data = UCropoutMutantData::FindFor(InWorld);
	Underground = InWorld.GetSubsystem<UCropoutUndergroundSubsystem>();
	LastPhase = ECropoutDayPhase::Day;
	if (Data)
	{
		MutantConfig = Data->MutantConfig.LoadSynchronous();
	}
}

FMassEntityManager* UCropoutMutantSubsystem::GetEntityManager() const
{
	UMassEntitySubsystem* EntitySubsystem = UWorld::GetSubsystem<UMassEntitySubsystem>(GetWorld());
	return EntitySubsystem ? &EntitySubsystem->GetMutableEntityManager() : nullptr;
}

void UCropoutMutantSubsystem::LoadNest(const FCropoutNestRecord& Record)
{
	if (!Data)
	{
		return;
	}
	Population = Record.Mutants >= 0 ? Record.Mutants : Data->Raids.StartMutants;
	Captives = Record.Captives;
	AttacksThisNight = Record.AttacksThisNight;
	Hearing.Load(Record);
	bNestLoaded = true;
}

void UCropoutMutantSubsystem::SaveNest(FCropoutNestRecord& Record) const
{
	Record.Mutants = Population;
	Record.Captives = Captives;
	Record.AttacksThisNight = AttacksThisNight;
	Hearing.Save(Record);
	// Who is being carried is in the nest after loading.
	const FMassEntityManager* EntityManager = GetEntityManager();
	for (const FMassEntityHandle Raider : Raiders)
	{
		if (EntityManager && EntityManager->IsEntityActive(Raider))
		{
			const FCropoutMutantFragment& Mutant = FMassEntityView(*EntityManager, Raider).GetFragmentData<FCropoutMutantFragment>();
			if (Mutant.bCarrying)
			{
				Record.Captives.Add({Mutant.Captive, Data->Captives.TimeInNest});
			}
		}
	}
}

void UCropoutMutantSubsystem::Tick(const float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!Data || !bNestLoaded || !Underground || !Underground->IsStarted())
	{
		return;
	}
	Listen(DeltaTime);
	UpdateNight(DeltaTime);
	UpdateCaptives(DeltaTime);
	// Entities are created and removed below: not while Mass processes them.
	const FMassEntityManager* EntityManager = GetEntityManager();
	if (EntityManager && !EntityManager->RequiresDeferredCommands())
	{
		CarryOutGrabs();
		SpawnMissing();
	}
}

void UCropoutMutantSubsystem::SpawnMissing()
{
	UMassSpawnerSubsystem* Spawner = UWorld::GetSubsystem<UMassSpawnerSubsystem>(GetWorld());
	const int32 Missing = Population - Mutants.Num();
	if (Missing <= 0 || !MutantConfig || !Spawner)
	{
		return;
	}
	const FMassEntityTemplate& Template = MutantConfig->GetOrCreateEntityTemplate(*GetWorld());
	if (!Template.IsValid())
	{
		UE_LOG(LogCropoutMass, Error, TEXT("%s does not produce a valid entity template."), *MutantConfig->GetName());
		MutantConfig = nullptr; // once is enough
		return;
	}
	TArray<FMassEntityHandle> Spawned;
	const TSharedPtr<FMassEntityManager::FEntityCreationContext> CreationContext = Spawner->SpawnEntities(Template, Missing, Spawned);
	const FVector Nest = Underground->GetNetwork().GetRecord().Nodes[0].Location;
	for (const FMassEntityHandle Entity : Spawned)
	{
		const FMassEntityView View(*GetEntityManager(), Entity);
		View.GetFragmentData<FTransformFragment>().SetTransform(FTransform(Nest));
		View.GetFragmentData<FCropoutMutantPathFragment>().Location = Nest;
		View.GetFragmentData<FCropoutMutantFragment>().AppearanceSeed = FMath::Rand();
	}
	Mutants.Append(Spawned);
}

// ---------------------------------------------------------------------------------------------------------------------
// Hearing and digging
// ---------------------------------------------------------------------------------------------------------------------

const FCropoutHearingSettings& UCropoutMutantSubsystem::GetHearingSettings() const
{
	return Data ? Data->Hearing : GetDefault<UCropoutMutantData>()->Hearing;
}

void UCropoutMutantSubsystem::ReportWork(const FVector& Location, const FName Label)
{
	if (Data)
	{
		const float Range = FCropoutHearing::GetWorkRange(Data->Hearing, Label);
		if (Range > 0.f)
		{
			Noises.Add({Location, Range, ECropoutNoiseSource::Work});
		}
	}
}

void UCropoutMutantSubsystem::ReportGroup(const FVector& Location)
{
	if (Data)
	{
		Noises.Add({Location, FCropoutHearing::GetGroupRange(Data->Hearing), ECropoutNoiseSource::Group});
	}
}

bool UCropoutMutantSubsystem::WantsFootsteps() const
{
	return Data && Hearing.IsAwake() && TimeToFootsteps <= 0.f;
}

void UCropoutMutantSubsystem::NoteFootstepsDone()
{
	TimeToFootsteps = Data ? Data->Hearing.GroupInterval : 0.f;
}

void UCropoutMutantSubsystem::Listen(const float DeltaTime)
{
	const bool bWasAwake = Hearing.IsAwake();
	for (const FNoise& Noise : Noises)
	{
		Hearing.Hear(Noise.Location, Noise.Range, Underground->GetNetwork().GetDistance2D(Noise.Location), Noise.Source, Data->Hearing);
	}
	Noises.Reset();
	if (Hearing.IsAwake() && !bWasAwake)
	{
		UE_LOG(LogCropoutMass, Verbose, TEXT("The nest has heard the village."));
	}
	Hearing.Fade(DeltaTime, Data->Hearing);
	TimeToFootsteps -= DeltaTime;
	TimeToDecision -= DeltaTime;
	if (TimeToDecision <= 0.f)
	{
		TimeToDecision = Data->Hearing.DecisionInterval;
		DecideWhereToDig();
	}
}

void UCropoutMutantSubsystem::DecideWhereToDig()
{
	// From the loudest place on, the first one that is not reached yet.
	while (Underground->CanDigMore())
	{
		const FCropoutInterest* Loudest = Hearing.GetLoudest();
		if (!Loudest)
		{
			return;
		}
		const FVector Location = Loudest->Location;
		if (Underground->DigTowards(Location))
		{
			return; // one decision at a time
		}
		// There is a tunnel already, or none is possible.
		Hearing.Forget(Location, UE_KINDA_SMALL_NUMBER);
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// Attack
// ---------------------------------------------------------------------------------------------------------------------

void UCropoutMutantSubsystem::UpdateNight(const float DeltaTime)
{
	const UCropoutDayNightSubsystem* DayNight = UWorld::GetSubsystem<UCropoutDayNightSubsystem>(GetWorld());
	const ECropoutDayPhase Phase = DayNight ? DayNight->GetPhase() : ECropoutDayPhase::Day;
	const auto ScheduleNext = [this]()
	{
		TimeToAttack = FMath::FRandRange(Data->Raids.MinPreparation, FMath::Max(Data->Raids.MinPreparation, Data->Raids.MaxPreparation));
		Prepare();
	};
	if (Phase != LastPhase)
	{
		LastPhase = Phase;
		if (Phase == ECropoutDayPhase::Day)
		{
			AttacksThisNight = 0;
			bRetreat = RaidState == ECropoutRaidState::Running;
			if (RaidState == ECropoutRaidState::Preparing)
			{
				RaidState = ECropoutRaidState::None;
				Plan = FCropoutRaidPlan();
			}
		}
		else if (RaidState == ECropoutRaidState::None)
		{
			ScheduleNext();
		}
	}
	if (Phase != ECropoutDayPhase::Night || RaidState == ECropoutRaidState::Running || AttacksThisNight >= Data->Raids.AttacksPerNight)
	{
		return;
	}
	if (TimeToAttack <= 0.f && RaidState == ECropoutRaidState::None)
	{
		ScheduleNext(); // after an attack, or a game loaded at night
	}
	TimeToAttack -= DeltaTime;
	if (TimeToAttack <= 0.f && !Launch())
	{
		// Nobody is near the place any more, or nobody was near any tunnel: look again soon.
		TimeToAttack = RetryDelay;
		Prepare();
	}
}

TArray<FVector> UCropoutMutantSubsystem::GetVillagerLocations() const
{
	TArray<FVector> Locations;
	if (const UCropoutVillagerSubsystem* Villagers = UWorld::GetSubsystem<UCropoutVillagerSubsystem>(GetWorld()))
	{
		for (const FCropoutVillagerRecord& Record : Villagers->GetVillagerRecords())
		{
			if (!Record.bBelowGround) // raids look for victims on the surface
			{
				Locations.Add(Record.Location);
			}
		}
	}
	return Locations;
}

bool UCropoutMutantSubsystem::Prepare()
{
	const UNavigationSystemV1* NavSystem = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
	const FVector Extent = GetDefault<UCropoutMassSettings>()->NavProjectionExtent;
	Plan = CropoutRaidPlanner::ChooseExit(Underground->GetNetwork(), GetVillagerLocations(), Data->Raids.HuntRadius,
		[this, NavSystem, &Extent](const FVector& Above, FVector& OutHole)
		{
			// Where a villager could stand there is no building and no water.
			FNavLocation Ground;
			if (!NavSystem || !NavSystem->ProjectPointToNavigation(Underground->GetGroundAbove(Above), Ground, Extent))
			{
				return false;
			}
			OutHole = Ground.Location;
			return true;
		});
	RaidState = Plan.IsSet() ? ECropoutRaidState::Preparing : ECropoutRaidState::None;
	return Plan.IsSet();
}

int32 UCropoutMutantSubsystem::GetRaiderCount() const
{
	const TArray<FVector> Villagers = GetVillagerLocations();
	int32 InReach = 0;
	for (const FVector& Villager : Villagers)
	{
		InReach += FVector::Dist2D(Villager, Plan.Hole) <= Data->Raids.HuntRadius ? 1 : 0;
	}
	return CropoutRaidPlanner::GetRaiderCount(Data->Raids, Mutants.Num(), InReach, Villagers.Num());
}

bool UCropoutMutantSubsystem::StartAttack()
{
	return Data && bNestLoaded && Underground && Underground->IsStarted() && RaidState != ECropoutRaidState::Running && Prepare() && Launch();
}

bool UCropoutMutantSubsystem::Launch()
{
	const FMassEntityManager* EntityManager = GetEntityManager();
	UMassSignalSubsystem* Signals = UWorld::GetSubsystem<UMassSignalSubsystem>(GetWorld());
	if (!Plan.IsSet() || !EntityManager || !Signals)
	{
		return false;
	}
	const int32 Count = GetRaiderCount();
	if (Count <= 0)
	{
		return false;
	}

	// The tunnel points are in the middle of the tunnel, the feet of two mutants side by side lower.
	const double Width = 2.0 * FMassEntityView(*EntityManager, Mutants[0]).GetConstSharedFragmentData<FCropoutMutantParameters>().Radius;
	const FVector ToFloor(0.0, 0.0, -Underground->GetFloorDepth(Width));
	TArray<int32> Nodes;
	Underground->GetNetwork().FindRoute(Plan.ExitNode, Nodes);
	Route.Reset();
	for (const int32 Node : Nodes)
	{
		Route.Add(Underground->GetNetwork().GetRecord().Nodes[Node].Location + ToFloor);
	}
	Route.Add(Plan.Hole);

	Raiders.Reset();
	Unreachable.Reset();
	Grabs.Reset();
	bRetreat = false;
	for (const FMassEntityHandle Entity : Mutants)
	{
		if (Raiders.Num() < Count && EntityManager->IsEntityActive(Entity))
		{
			FCropoutMutantFragment& Mutant = FMassEntityView(*EntityManager, Entity).GetFragmentData<FCropoutMutantFragment>();
			Mutant.bRaiding = true;
			Mutant.RaidIndex = Raiders.Num();
			Mutant.Target = FMassEntityHandle();
			Raiders.Add(Entity);
		}
	}
	if (Raiders.IsEmpty())
	{
		return false;
	}
	RaidersOut = Raiders.Num();
	RaidState = ECropoutRaidState::Running;
	++AttacksThisNight;
	Underground->OpenHole(Plan.ExitNode, Plan.Hole);
	Signals->SignalEntities(UE::Mass::Signals::NewStateTreeTaskRequired, Raiders);
	UE_LOG(LogCropoutMass, Verbose, TEXT("Attack with %d mutants at %s."), Raiders.Num(), *Plan.Hole.ToCompactString());
	return true;
}

TArray<FVector> UCropoutMutantSubsystem::GetRouteHome() const
{
	TArray<FVector> Points = Route;
	Algo::Reverse(Points);
	return Points;
}

float UCropoutMutantSubsystem::GetMaxHuntTime() const
{
	return Data ? Data->Raids.MaxHuntTime : 0.f;
}

FMassEntityHandle UCropoutMutantSubsystem::ChooseVictim(const FMassEntityHandle Mutant, const FVector& From)
{
	const UCropoutVillagerSubsystem* Villagers = UWorld::GetSubsystem<UCropoutVillagerSubsystem>(GetWorld());
	const FMassEntityManager* EntityManager = GetEntityManager();
	if (!Villagers || !EntityManager || !Data)
	{
		return FMassEntityHandle();
	}
	TArray<FMassEntityHandle, TInlineAllocator<8>> Hunted;
	for (const FMassEntityHandle Raider : Raiders)
	{
		if (Raider != Mutant && EntityManager->IsEntityActive(Raider))
		{
			Hunted.Add(FMassEntityView(*EntityManager, Raider).GetFragmentData<FCropoutMutantFragment>().Target);
		}
	}
	TArray<FCropoutGridItem> Near;
	Villagers->GetGrid().Query(FBox::BuildAABB(Plan.Hole, FVector(Data->Raids.HuntRadius)), Near);
	FMassEntityHandle Best;
	double BestDistance = TNumericLimits<double>::Max();
	for (const FCropoutGridItem& Item : Near)
	{
		FVector Location;
		if (Hunted.Contains(Item.Entity) || Unreachable.Contains(Item.Entity) || !GetVictimLocation(Item.Entity, Location))
		{
			continue;
		}
		const double Distance = FVector::DistSquared2D(Location, From);
		if (Distance < BestDistance)
		{
			Best = Item.Entity;
			BestDistance = Distance;
		}
	}
	return Best;
}

bool UCropoutMutantSubsystem::GetVictimLocation(const FMassEntityHandle Villager, FVector& OutLocation) const
{
	const FMassEntityManager* EntityManager = GetEntityManager();
	if (!Data || !EntityManager || !Villager.IsSet() || !EntityManager->IsEntityActive(Villager))
	{
		return false;
	}
	OutLocation = FMassEntityView(*EntityManager, Villager).GetFragmentData<FTransformFragment>().GetTransform().GetLocation();
	return FVector::Dist2D(OutLocation, Plan.Hole) <= Data->Raids.HuntRadius;
}

bool UCropoutMutantSubsystem::FindGroundPath(const FVector& From, const FVector& To, TArray<FVector>& OutPoints) const
{
	UNavigationSystemV1* NavSystem = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
	const UCropoutVillagerSubsystem* Villagers = UWorld::GetSubsystem<UCropoutVillagerSubsystem>(GetWorld());
	if (!NavSystem || !Villagers)
	{
		return false;
	}
	// The NavMesh of the villagers: the project has a second one for larger agents.
	const FCropoutVillagerParameters Size;
	const ANavigationData* NavData = NavSystem->GetNavDataForProps(FNavAgentProperties(Size.AgentRadius, Size.AgentHeight), From);
	const FVector Extent = GetDefault<UCropoutMassSettings>()->NavProjectionExtent;
	FNavLocation Start;
	FNavLocation End;
	if (!NavData || !NavSystem->ProjectPointToNavigation(From, Start, Extent, NavData) || !NavSystem->ProjectPointToNavigation(To, End, Extent, NavData))
	{
		return false;
	}
	const FPathFindingResult Result = NavSystem->FindPathSync(FPathFindingQuery(this, *NavData, Start.Location, End.Location));
	if (!Result.IsSuccessful() || !Result.Path.IsValid() || Result.IsPartial())
	{
		return false;
	}
	OutPoints.Reset();
	for (const FNavPathPoint& Point : Result.Path->GetPathPoints())
	{
		OutPoints.Add(Point.Location);
	}
	return true;
}

void UCropoutMutantSubsystem::RequestGrab(const FMassEntityHandle Mutant, const FMassEntityHandle Villager)
{
	if (!Grabs.ContainsByPredicate([Mutant](const FGrab& Grab) { return Grab.Mutant == Mutant; }))
	{
		Grabs.Add({Mutant, Villager});
	}
}

void UCropoutMutantSubsystem::CarryOutGrabs()
{
	UCropoutVillagerSubsystem* Villagers = UWorld::GetSubsystem<UCropoutVillagerSubsystem>(GetWorld());
	UMassSignalSubsystem* Signals = UWorld::GetSubsystem<UMassSignalSubsystem>(GetWorld());
	if (!Villagers || !Signals)
	{
		return;
	}
	const TArray<FGrab> Requests = MoveTemp(Grabs);
	Grabs.Reset();
	for (const FGrab& Grab : Requests)
	{
		FCropoutVillagerRecord Record;
		int32 Seed = 0;
		if (Villagers->GetVillagerCount() <= Data->Raids.VillagersLeftAlone || !GetEntityManager()->IsEntityActive(Grab.Mutant)
			|| !Villagers->RemoveVillager(Grab.Villager, Record, Seed))
		{
			continue; // the mutant looks for another one
		}
		// Only now: removing an entity can move others in memory.
		FCropoutMutantFragment& Mutant = FMassEntityView(*GetEntityManager(), Grab.Mutant).GetFragmentData<FCropoutMutantFragment>();
		Mutant.bCarrying = true;
		Mutant.Captive = Record;
		Mutant.CaptiveSeed = Seed;
		Signals->SignalEntity(UE::Mass::Signals::NewStateTreeTaskRequired, Grab.Mutant);
		Villagers->OnVillagerRemoved.Broadcast(Villagers->GetVillagerCount());
	}
}

void UCropoutMutantSubsystem::NoteHome(FCropoutMutantFragment& Mutant)
{
	if (Mutant.bCarrying)
	{
		Captives.Add({Mutant.Captive, Data->Captives.TimeInNest});
		Mutant.bCarrying = false;
	}
	if (Mutant.bRaiding)
	{
		Mutant.bRaiding = false;
		if (--RaidersOut <= 0)
		{
			RaidState = ECropoutRaidState::None;
			bRetreat = false;
			TimeToAttack = 0.f;
			Raiders.Reset();
			Route.Reset();
			Plan = FCropoutRaidPlan();
			Underground->CloseHole();
		}
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// Captives
// ---------------------------------------------------------------------------------------------------------------------

void UCropoutMutantSubsystem::UpdateCaptives(const float DeltaTime)
{
	for (int32 Index = Captives.Num() - 1; Index >= 0; --Index)
	{
		Captives[Index].SecondsLeft -= DeltaTime;
		if (Captives[Index].SecondsLeft > 0.f)
		{
			continue;
		}
		Captives.RemoveAt(Index);
		switch (Data->Captives.Fate)
		{
		case ECropoutCaptiveFate::BecomesMutant:
			++Population; // the entity follows in SpawnMissing
			break;
		case ECropoutCaptiveFate::Eaten:
			break;
		}
	}
}
