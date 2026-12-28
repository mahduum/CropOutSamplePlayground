#include "Mass/CropoutWorkAccess.h"
#include "DrawDebugHelpers.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/SCS_Node.h"
#include "Engine/SimpleConstructionScript.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "Mass/CropoutAccessPointComponent.h"
#include "Mass/CropoutMassSettings.h"
#include "Mass/CropoutNavigation.h"
#include "Mass/CropoutVillagerProcessors.h"
#include "Mass/CropoutVillagerSubsystem.h"
#include "Mass/CropoutWorldSubsystem.h"
#include "Mass/EntityFragments.h"
#include "MassArchetypeTypes.h"
#include "MassCommandBuffer.h"
#include "MassCommonFragments.h"
#include "MassCommonTypes.h"
#include "MassEntityManager.h"
#include "MassEntitySubsystem.h"
#include "MassEntityView.h"
#include "MassExecutionContext.h"
#include "MassNavigationFragments.h"
#include "MassSignalSubsystem.h"
#include "MassStateTreeTypes.h"
#include "NavigationData.h"
#include "NavigationSystem.h"

namespace
{
	TAutoConsoleVariable<bool> CVarDrawWorkAccess(TEXT("Cropout.DrawWorkAccess"), false,
		TEXT("Draws the work slots (green: taken, blue: free, yellow: villager is leaving) and waiting lines (orange) of all targets."));

	/** Diameter of the circle a villager needs. */
	double GetSpacing()
	{
		return GetDefault<UCropoutMassSettings>()->PlaceSpacing;
	}

	/** Neighbours may be a little closer than the diameter: directions are tried in steps. */
	constexpr double SqueezeFactor = 0.95;

	FVector GetVillagerLocation(const FMassEntityManager& EntityManager, const FMassEntityHandle Villager)
	{
		return FMassEntityView(EntityManager, Villager).GetFragmentData<FTransformFragment>().GetTransform().GetLocation();
	}

	template <typename T>
	T* FindFragment(const FMassEntityManager& EntityManager, const FMassEntityHandle Entity)
	{
		return EntityManager.IsEntityActive(Entity) ? FMassEntityView(EntityManager, Entity).GetFragmentDataPtr<T>() : nullptr;
	}

	bool OverlapsSlot(const FCropoutWorkSlotsFragment& Slots, const FVector& Point, const FMassEntityHandle Except)
	{
		const double MinDistance = GetSpacing() * SqueezeFactor;
		return Slots.Slots.ContainsByPredicate([&Point, Except, MinDistance](const FCropoutWorkSlot& Slot)
		{
			return Slot.Villager != Except && FVector::DistSquared2D(FVector(Slot.Location), Point) < FMath::Square(MinDistance);
		});
	}

	/** Directions from the target, the one towards From first, then alternating left and right. Ends when Function returns true. */
	bool TryDirections(const FCropoutTargetShape& Shape, const FCropoutApproachSettings& Approach, const FVector& From, const TFunctionRef<bool(const FVector&)> Function)
	{
		const bool bOneSide = Shape.OnlyFrom.IsSet();
		const FVector First = bOneSide ? Shape.OnlyFrom.GetValue() : (From - Shape.Center).GetSafeNormal2D(UE_SMALL_NUMBER, FVector::ForwardVector);
		const double Radius = Approach.Distance + (Approach.bFromBounds || bOneSide ? Shape.HalfSize.GetMin() : 0.0);
		// Fine enough that a villager is squeezed in close to its neighbour.
		const double Step = FMath::Clamp(FMath::RadiansToDegrees(GetSpacing() * 0.35 / FMath::Max(Radius, 1.0)), 5.0, 20.0);
		// A bridge piece is approached from the finished part only, a little to the left or right at most.
		const int32 NumSteps = FMath::FloorToInt32((bOneSide ? 50.0 : 180.0) / Step);
		for (int32 Index = 0; Index <= NumSteps * 2; ++Index)
		{
			const int32 Turn = (Index % 2 ? 1 : -1) * ((Index + 1) / 2);
			if (Function(First.RotateAngleAxis(Turn * Step, FVector::UpVector)))
			{
				return true;
			}
		}
		return false;
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// Shape and NavMesh
// ---------------------------------------------------------------------------------------------------------------------

bool FCropoutTargetShape::Get(const UCropoutWorldSubsystem& World, const FCropoutTargetRef& Target, FCropoutTargetShape& Out)
{
	if (Target.IsEntity())
	{
		FCropoutInteractableInfo Info;
		if (!World.GetInfo(Target.Entity, Info))
		{
			return false;
		}
		Out.Center = Info.Location;
		Out.HalfSize = Info.HalfSize;
		Out.Yaw = Info.Yaw;
		if (Info.bBridgeSegment)
		{
			Out.OnlyFrom = -Info.BridgeDirection;
		}
		return true;
	}
	const AActor* Actor = Target.GetActor();
	if (!Actor)
	{
		return false;
	}
	FVector BoundsCenter, BoundsExtent;
	Actor->GetActorBounds(false, BoundsCenter, BoundsExtent);
	Out.Center = FVector(BoundsCenter.X, BoundsCenter.Y, Actor->GetActorLocation().Z);
	Out.HalfSize = FVector2D(BoundsExtent);
	return true;
}

double FCropoutTargetShape::GetEdge(const FVector& Direction) const
{
	// The nearer of the two sides of the (rotated) rectangle that the direction meets.
	const FVector Local = Direction.RotateAngleAxis(-Yaw, FVector::UpVector);
	return FMath::Min(HalfSize.X / FMath::Max(FMath::Abs(Local.X), UE_KINDA_SMALL_NUMBER), HalfSize.Y / FMath::Max(FMath::Abs(Local.Y), UE_KINDA_SMALL_NUMBER));
}

FCropoutVillagerNav::FCropoutVillagerNav(UWorld* World, const UCropoutWorldSubsystem& InRegions, const FVector& InLocation, const float Radius, const float Height)
	: Regions(InRegions)
	, Location(InLocation)
	, Start(InLocation)
	, Extent(GetDefault<UCropoutMassSettings>()->NavProjectionExtent)
{
	System = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World);
	// A level can have one NavMesh per agent size. Pick the one that the path request will use: same radius and height.
	Data = System ? System->GetNavDataForProps(FNavAgentProperties(Radius, Height), Location) : nullptr;
	// The same start as the path request processor will use, so that "reachable" here means "path found" there, also for a
	// villager whose ground was cut away.
	Regions.FindWalkableStart(Location, Start);
}

bool FCropoutVillagerNav::Project(const FVector& Point, FVector& OutPoint) const
{
	FNavLocation Projected;
	if (!Data || !System->ProjectPointToNavigation(Point, Projected, Extent, Data))
	{
		return false;
	}
	OutPoint = Projected.Location;
	return true;
}

bool FCropoutVillagerNav::ProjectReachable(const FVector& Point, FVector& OutPoint) const
{
	return Project(Point, OutPoint) && Regions.AreConnected(Start, OutPoint);
}

bool FCropoutVillagerNav::IsReachableGround(const FVector& Point, FVector& OutPoint) const
{
	constexpr double Tolerance = 12.0;
	FNavLocation Projected;
	if (!Data || !System->ProjectPointToNavigation(Point, Projected, FVector(Tolerance, Tolerance, Extent.Z), Data))
	{
		return false;
	}
	OutPoint = Projected.Location;
	return Regions.AreConnected(Start, OutPoint);
}

bool FCropoutVillagerNav::HasStraightWay(const FVector& From, const FVector& To) const
{
	FVector Hit;
	return Data && !Data->Raycast(From, To, Hit, Data->GetDefaultQueryFilter());
}

bool FCropoutVillagerNav::FindApproach(const FCropoutTargetShape& Target, const FCropoutApproachSettings& Settings, FVector& OutPoint) const
{
	// The target itself usually blocks the NavMesh, so there is no path to its center. Try points around it.
	const FVector FirstDirection = Target.OnlyFrom.IsSet() ? Target.OnlyFrom.GetValue()
		: (Location - Target.Center).GetSafeNormal2D(UE_SMALL_NUMBER, FVector::ForwardVector);
	// A bridge piece is approached from the finished part only, a little to the left or right at most.
	const int32 NumDirections = Target.OnlyFrom.IsSet() ? 3 : FMath::Max(1, Settings.NumDirections);
	const double AngleStep = Target.OnlyFrom.IsSet() ? 25.0 : 360.0 / NumDirections;
	for (int32 Index = 0; Index < NumDirections; ++Index)
	{
		// 0, +1, -1, +2, -2, ... steps away from the first direction
		const int32 Step = (Index % 2 ? 1 : -1) * ((Index + 1) / 2);
		const FVector Direction = FirstDirection.RotateAngleAxis(AngleStep * Step, FVector::UpVector);
		const double Edge = Settings.bFromBounds || Target.OnlyFrom.IsSet() ? Target.GetEdge(Direction) : 0.0;
		if (ProjectReachable(Target.Center + Direction * (Edge + Settings.Distance), OutPoint))
		{
			return true;
		}
	}
	return false;
}

bool FCropoutVillagerNav::FindRowPoint(const FCropoutTargetShape& Target, const FCropoutApproachSettings& Settings, const FVector& Direction, FVector& OutPoint) const
{
	const bool bFromEdge = Settings.bFromBounds || Target.OnlyFrom.IsSet();
	const double First = Settings.Distance + (bFromEdge ? Target.GetEdge(Direction) : 0.0);
	// The target cuts a hole into the NavMesh, one villager radius wider than itself: its rim is where a villager touches it.
	// Beyond a whole villager outside the footprint it would not touch any more.
	const double Last = FMath::Max(First + 40.0, Target.GetEdge(Direction) + GetSpacing());
	constexpr double StepLength = 20.0;
	for (double Distance = First; Distance <= Last; Distance += StepLength)
	{
		if (IsReachableGround(Target.Center + Direction * Distance, OutPoint))
		{
			return true;
		}
	}
	return false;
}

// ---------------------------------------------------------------------------------------------------------------------
// Life cycle, sites
// ---------------------------------------------------------------------------------------------------------------------

bool UCropoutWorkAccessSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UCropoutWorkAccessSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UCropoutWorkAccessSubsystem, STATGROUP_Tickables);
}

FMassEntityManager* UCropoutWorkAccessSubsystem::GetEntityManager() const
{
	UMassEntitySubsystem* EntitySubsystem = UWorld::GetSubsystem<UMassEntitySubsystem>(GetWorld());
	return EntitySubsystem ? &EntitySubsystem->GetMutableEntityManager() : nullptr;
}

void UCropoutWorkAccessSubsystem::Tick(const float DeltaTime)
{
	Super::Tick(DeltaTime);
	FMassEntityManager* EntityManager = GetEntityManager();
	if (!EntityManager || EntityManager->IsProcessing())
	{
		return;
	}

	// Entities for targets that are actors. They can only be created now, outside of Mass's processing.
	for (const TWeakObjectPtr<AActor>& Pending : PendingActors)
	{
		const AActor* Actor = Pending.Get();
		if (!Actor)
		{
			continue;
		}
		const FMassArchetypeHandle Archetype = EntityManager->CreateArchetype({FTransformFragment::StaticStruct(), FCropoutWorkSlotsFragment::StaticStruct(),
			FCropoutWaitLineFragment::StaticStruct(), FCropoutActorSiteTag::StaticStruct()});
		FMassArchetypeSharedFragmentValues SharedValues;
		if (const FConstSharedStruct Points = FindAccessPoints(Actor->GetClass()); Points.IsValid())
		{
			SharedValues.Add(Points);
			SharedValues.Sort();
		}
		const FMassEntityHandle Site = EntityManager->CreateEntity(Archetype, SharedValues);
		FMassEntityView(*EntityManager, Site).GetFragmentData<FTransformFragment>().SetTransform(Actor->GetActorTransform());
		InitializeSlots(*EntityManager, Site, Actor->GetActorTransform());
		ActorSites.Add({Pending, Site});
	}
	PendingActors.Reset();

	for (int32 Index = ActorSites.Num() - 1; Index >= 0; --Index)
	{
		if (!ActorSites[Index].Actor.IsValid())
		{
			if (EntityManager->IsEntityValid(ActorSites[Index].Entity))
			{
				EntityManager->DestroyEntity(ActorSites[Index].Entity);
			}
			ActorSites.RemoveAtSwap(Index);
		}
	}

	if (CVarDrawWorkAccess.GetValueOnGameThread())
	{
		DrawDebug();
	}
}

FMassEntityHandle UCropoutWorkAccessSubsystem::GetSite(const FCropoutTargetRef& Target)
{
	if (Target.IsEntity())
	{
		return Target.Entity;
	}
	AActor* Actor = Target.GetActor();
	if (!Actor)
	{
		return FMassEntityHandle();
	}
	const FActorSite* Site = ActorSites.FindByPredicate([Actor](const FActorSite& Other) { return Other.Actor == Actor; });
	if (!Site)
	{
		PendingActors.AddUnique(Actor);
		return FMassEntityHandle();
	}
	return Site->Entity;
}

FCropoutTargetRef UCropoutWorkAccessSubsystem::GetTarget(const FMassEntityHandle Site) const
{
	const FActorSite* ActorSite = ActorSites.FindByPredicate([Site](const FActorSite& Other) { return Other.Entity == Site; });
	return ActorSite ? FCropoutTargetRef::FromActor(ActorSite->Actor.Get()) : FCropoutTargetRef::FromEntity(Site);
}

bool UCropoutWorkAccessSubsystem::IsWorkable(const FCropoutTargetRef& Target) const
{
	if (!Target.IsEntity())
	{
		return Target.GetActor() != nullptr;
	}
	const UCropoutWorldSubsystem* World = UWorld::GetSubsystem<UCropoutWorldSubsystem>(GetWorld());
	FCropoutInteractableInfo Info;
	if (!World || !World->GetInfo(Target.Entity, Info) || !Info.Type)
	{
		return false;
	}
	switch (Info.Type->Kind)
	{
	case ECropoutInteractableKind::Resource:
		return true;
	case ECropoutInteractableKind::Crop:
		return World->HasLabel(Target.Entity, TEXT("Ready")) || World->HasLabel(Target.Entity, TEXT("Harvest"));
	default:
		return World->HasLabel(Target.Entity, TEXT("Build"));
	}
}

FCropoutVillagerNav UCropoutWorkAccessSubsystem::MakeNav(const FMassEntityManager& EntityManager, const FMassEntityHandle Villager) const
{
	const FMassEntityView View(EntityManager, Villager);
	return FCropoutVillagerNav(GetWorld(), *UWorld::GetSubsystem<UCropoutWorldSubsystem>(GetWorld()), View.GetFragmentData<FTransformFragment>().GetTransform().GetLocation(),
		View.GetFragmentData<FAgentRadiusFragment>().Radius, View.GetFragmentData<FAgentHeightFragment>().Height);
}

// ---------------------------------------------------------------------------------------------------------------------
// Authored points
// ---------------------------------------------------------------------------------------------------------------------

FConstSharedStruct UCropoutWorkAccessSubsystem::FindAccessPoints(const UClass* ActorClass)
{
	FMassEntityManager* EntityManager = GetEntityManager();
	if (!ActorClass || !EntityManager)
	{
		return FConstSharedStruct();
	}
	if (const FConstSharedStruct* Known = AccessPointsByClass.Find(ActorClass))
	{
		return *Known;
	}

	FCropoutAccessPointsFragment Fragment;
	const auto AddPoint = [&Fragment](const FTransform& Transform)
	{
		Fragment.Points.Add({Transform.GetLocation(), static_cast<float>(Transform.Rotator().Yaw)});
	};
	// Components added in C++.
	for (const UActorComponent* Component : ActorClass->GetDefaultObject<AActor>()->GetComponents())
	{
		if (const UCropoutAccessPointComponent* Point = Cast<UCropoutAccessPointComponent>(Component))
		{
			AddPoint(Point->GetRelativeTransform());
		}
	}
	// Components added in the Blueprint editor, also in parent Blueprints: they exist as templates in the class. The actor is not
	// spawned for this.
	UBlueprintGeneratedClass::ForEachGeneratedClassInHierarchy(ActorClass, [ActorClass, &AddPoint](const UBlueprintGeneratedClass* Class)
	{
		if (const USimpleConstructionScript* Script = Class->SimpleConstructionScript)
		{
			UBlueprintGeneratedClass* Leaf = const_cast<UBlueprintGeneratedClass*>(Cast<UBlueprintGeneratedClass>(ActorClass));
			for (USCS_Node* Node : Script->GetAllNodes())
			{
				const UCropoutAccessPointComponent* Point = Node ? Cast<UCropoutAccessPointComponent>(Node->GetActualComponentTemplate(Leaf)) : nullptr;
				if (!Point)
				{
					continue;
				}
				FTransform Transform = Point->GetRelativeTransform();
				// Up to, but without, the root component: that one is the actor's own transform.
				for (USCS_Node* Parent = Script->FindParentNode(Node); Parent; Parent = Script->FindParentNode(Parent))
				{
					if (!Script->FindParentNode(Parent) && Parent->ParentComponentOrVariableName.IsNone())
					{
						break;
					}
					if (const USceneComponent* Scene = Cast<USceneComponent>(Parent->GetActualComponentTemplate(Leaf)))
					{
						Transform *= Scene->GetRelativeTransform();
					}
				}
				AddPoint(Transform);
			}
		}
		return true;
	});

	FConstSharedStruct Shared;
	if (!Fragment.Points.IsEmpty())
	{
		Shared = EntityManager->GetOrCreateConstSharedFragment(Fragment);
		UE_LOG(LogCropoutMass, Log, TEXT("%s: %d access points"), *ActorClass->GetName(), Fragment.Points.Num());
	}
	return AccessPointsByClass.Add(ActorClass, Shared);
}

void UCropoutWorkAccessSubsystem::InitializeSlots(const FMassEntityManager& EntityManager, const FMassEntityHandle Site, const FTransform& Transform)
{
	const FMassEntityView View(EntityManager, Site);
	const FCropoutAccessPointsFragment* Authored = View.GetConstSharedFragmentDataPtr<FCropoutAccessPointsFragment>();
	FCropoutWorkSlotsFragment* Slots = View.GetFragmentDataPtr<FCropoutWorkSlotsFragment>();
	if (!Authored || !Slots)
	{
		return;
	}
	// For good: nothing here moves, so the world coordinates never change again.
	for (const FCropoutAccessPoint& Point : Authored->Points)
	{
		FCropoutWorkSlot& Slot = Slots->Slots.AddDefaulted_GetRef();
		Slot.Location = FVector3f(Transform.TransformPosition(Point.Location));
		const FVector Facing = Transform.GetRotation().RotateVector(FRotator(0.f, Point.Yaw, 0.f).Vector()).GetSafeNormal2D(UE_SMALL_NUMBER, FVector::ForwardVector);
		Slot.Facing = FVector2f(FVector2D(Facing));
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// Slots
// ---------------------------------------------------------------------------------------------------------------------

void UCropoutWorkAccessSubsystem::PruneSlots(const FMassEntityManager& EntityManager, const FMassEntityHandle Site, FCropoutWorkSlotsFragment& Slots) const
{
	const bool bAuthored = FMassEntityView(EntityManager, Site).GetConstSharedFragmentDataPtr<FCropoutAccessPointsFragment>() != nullptr;
	for (int32 Index = Slots.Slots.Num() - 1; Index >= 0; --Index)
	{
		FCropoutWorkSlot& Slot = Slots.Slots[Index];
		if (!Slot.Villager.IsSet())
		{
			continue;
		}
		const FCropoutAccessFragment* Access = FindFragment<FCropoutAccessFragment>(EntityManager, Slot.Villager);
		bool bFree = !Access;
		if (Access && (Slot.bLeaving || Access->Site != Site || !Access->OwnsSlot()))
		{
			bFree = FVector::Dist2D(GetVillagerLocation(EntityManager, Slot.Villager), FVector(Slot.Location)) > GetSpacing();
		}
		if (!bFree)
		{
			continue;
		}
		Slots.FullUntil = 0.0;
		if (bAuthored)
		{
			Slot.Villager = FMassEntityHandle();
			Slot.bLeaving = false;
		}
		else
		{
			Slots.Slots.RemoveAtSwap(Index, EAllowShrinking::No);
		}
	}
}

bool UCropoutWorkAccessSubsystem::SearchSlot(const FMassEntityManager& EntityManager, const FMassEntityHandle Villager, const FMassEntityHandle Site,
	const FCropoutTargetShape& Shape, const FCropoutApproachSettings& Approach, const FCropoutVillagerNav& Nav, FFoundSlot& OutSlot, bool& bOutFull) const
{
	bOutFull = false;
	const UCropoutVillagerSubsystem* Villagers = UWorld::GetSubsystem<UCropoutVillagerSubsystem>(GetWorld());
	FCropoutWorkSlotsFragment* Slots = FindFragment<FCropoutWorkSlotsFragment>(EntityManager, Site);
	if (!Villagers || !Slots)
	{
		return false;
	}

	bool bBlocked = false;
	bool bFound = false;
	if (FMassEntityView(EntityManager, Site).GetConstSharedFragmentDataPtr<FCropoutAccessPointsFragment>())
	{
		// The designer's places: the nearest free one. Never any other.
		double BestDistance = UE_BIG_NUMBER;
		for (int32 Index = 0; Index < Slots->Slots.Num(); ++Index)
		{
			const FCropoutWorkSlot& Slot = Slots->Slots[Index];
			const FVector Location(Slot.Location);
			if (Slot.Villager.IsSet() && Slot.Villager != Villager)
			{
				bBlocked = true;
				continue;
			}
			FVector Place;
			if (!Nav.ProjectReachable(Location, Place) || FVector::Dist2D(Place, Location) > GetSpacing() * 0.5)
			{
				continue; // not on the ground villagers can reach
			}
			if (const double Distance = FVector::DistSquared2D(Location, Nav.GetLocation()); Distance < BestDistance)
			{
				BestDistance = Distance;
				OutSlot = {Place, FVector(FVector2D(Slot.Facing), 0.0), Index};
				bFound = true;
			}
		}
	}
	else
	{
		bFound = TryDirections(Shape, Approach, Nav.GetLocation(), [&](const FVector& Direction)
		{
			FVector Place;
			if (!Nav.FindRowPoint(Shape, Approach, Direction, Place))
			{
				return false;
			}
			if (OverlapsSlot(*Slots, Place, Villager) || !Villagers->IsPlaceFree(Place, Villager))
			{
				bBlocked = true;
				return false;
			}
			// Turned to the target, wherever around it the slot is.
			OutSlot = {Place, (Shape.Center - Place).GetSafeNormal2D(UE_SMALL_NUMBER, -Direction), INDEX_NONE};
			return true;
		});
	}

	bOutFull = !bFound && bBlocked;
	if (bOutFull)
	{
		// Cleared earlier when a slot becomes free, see PruneSlots.
		constexpr double RememberFull = 0.5;
		Slots->FullUntil = GetWorld()->GetTimeSeconds() + RememberFull;
	}
	return bFound;
}

bool UCropoutWorkAccessSubsystem::FindSlot(const FMassEntityManager& EntityManager, const FMassEntityHandle Villager, const FMassEntityHandle Site,
	const FCropoutTargetShape& Shape, const FCropoutApproachSettings& Approach, const FCropoutVillagerNav& Nav, bool& bOutFull)
{
	bOutFull = false;
	UCropoutVillagerSubsystem* Villagers = UWorld::GetSubsystem<UCropoutVillagerSubsystem>(GetWorld());
	FCropoutAccessFragment* Access = FindFragment<FCropoutAccessFragment>(EntityManager, Villager);
	FCropoutPathRequestFragment* Request = FindFragment<FCropoutPathRequestFragment>(EntityManager, Villager);
	FFoundSlot Found;
	if (!Villagers || !Access || !Request || !SearchSlot(EntityManager, Villager, Site, Shape, Approach, Nav, Found, bOutFull))
	{
		return false;
	}

	FCropoutWorkSlotsFragment& Slots = *FindFragment<FCropoutWorkSlotsFragment>(EntityManager, Site);
	if (Found.AuthoredIndex != INDEX_NONE)
	{
		Slots.Slots[Found.AuthoredIndex].Villager = Villager;
		Slots.Slots[Found.AuthoredIndex].bLeaving = false;
	}
	else
	{
		// Its own old slot, if it was just leaving one here.
		Slots.Slots.RemoveAllSwap([Villager](const FCropoutWorkSlot& Slot) { return Slot.Villager == Villager; }, EAllowShrinking::No);
		Slots.Slots.Add({Villager, FVector3f(Found.Place), FVector2f(FVector2D(Found.Facing)), false});
	}
	Villagers->TakePlace(Found.Place, Villager, *Request);
	Access->Site = Site;
	Access->State = ECropoutAccessState::HasSlot;
	Access->Place = Found.Place;
	Access->Facing = Found.Facing;
	return true;
}

ECropoutSlotForecast UCropoutWorkAccessSubsystem::GetForecast(const FMassEntityHandle Villager, const FCropoutTargetRef& Target, const FCropoutTargetShape& Shape,
	const FCropoutApproachSettings& Approach, const FCropoutVillagerNav& Nav, int32& OutWaiting)
{
	OutWaiting = 0;
	const FMassEntityManager* EntityManager = GetEntityManager();
	const FMassEntityHandle Site = GetSite(Target);
	FCropoutWorkSlotsFragment* Slots = EntityManager ? FindFragment<FCropoutWorkSlotsFragment>(*EntityManager, Site) : nullptr;
	FCropoutWaitLineFragment* Line = EntityManager ? FindFragment<FCropoutWaitLineFragment>(*EntityManager, Site) : nullptr;
	if (!Slots || !Line)
	{
		return ECropoutSlotForecast::Free; // an actor nobody has worked at yet
	}

	for (const FCropoutWaitSpot& Spot : Line->Spots)
	{
		OutWaiting += Spot.Villager.IsSet() && Spot.Villager != Villager ? 1 : 0;
	}
	// Whoever is gone or does something else leaves the list by itself in Leave. This is only for destroyed villagers.
	Line->Approaching.RemoveAllSwap([EntityManager](const FMassEntityHandle Other) { return !EntityManager->IsEntityActive(Other); }, EAllowShrinking::No);
	OutWaiting += Line->Approaching.Num() - (Line->Approaching.Contains(Villager) ? 1 : 0);
	if (OutWaiting > 0)
	{
		return ECropoutSlotForecast::Wait;
	}

	PruneSlots(*EntityManager, Site, *Slots);
	if (GetWorld()->GetTimeSeconds() < Slots->FullUntil)
	{
		return ECropoutSlotForecast::Wait;
	}
	FFoundSlot Found;
	bool bFull = false;
	if (SearchSlot(*EntityManager, Villager, Site, Shape, Approach, Nav, Found, bFull))
	{
		return ECropoutSlotForecast::Free;
	}
	return bFull ? ECropoutSlotForecast::Wait : ECropoutSlotForecast::Unreachable;
}

bool UCropoutWorkAccessSubsystem::TakeSlot(const FMassEntityHandle Villager, const FCropoutTargetRef& Target, const FCropoutApproachSettings& Approach)
{
	const FMassEntityManager* EntityManager = GetEntityManager();
	const UCropoutWorldSubsystem* World = UWorld::GetSubsystem<UCropoutWorldSubsystem>(GetWorld());
	FCropoutAccessFragment* Access = EntityManager ? FindFragment<FCropoutAccessFragment>(*EntityManager, Villager) : nullptr;
	if (!Access || !World)
	{
		return false;
	}
	const FMassEntityHandle Site = GetSite(Target);
	if (Site.IsSet() && Access->Site == Site && Access->OwnsSlot())
	{
		Access->State = ECropoutAccessState::HasSlot; // given to it while it was first in line
		return true;
	}
	if (Site.IsSet() && Access->Site == Site && Access->State == ECropoutAccessState::InLine)
	{
		return false; // sent to the same target again: it keeps its spot
	}
	Leave(Villager);

	FCropoutWorkSlotsFragment* Slots = FindFragment<FCropoutWorkSlotsFragment>(*EntityManager, Site);
	FCropoutWaitLineFragment* Line = FindFragment<FCropoutWaitLineFragment>(*EntityManager, Site);
	FCropoutTargetShape Shape;
	if (!FCropoutTargetShape::Get(*World, Target, Shape))
	{
		return false;
	}
	if (!Slots || !Line)
	{
		// The first one at an actor: its site is made in the next tick.
		Access->State = ECropoutAccessState::MustWait;
		return false;
	}
	const auto MustWait = [Access, Site, Line, Villager]()
	{
		Access->Site = Site;
		Access->State = ECropoutAccessState::MustWait;
		Line->Approaching.AddUnique(Villager); // until it joins the line or leaves
	};
	if (Line->Spots.ContainsByPredicate([](const FCropoutWaitSpot& Spot) { return Spot.Villager.IsSet(); }))
	{
		MustWait();
		return false;
	}
	PruneSlots(*EntityManager, Site, *Slots);
	bool bFull = false;
	if (FindSlot(*EntityManager, Villager, Site, Shape, Approach, MakeNav(*EntityManager, Villager), bFull))
	{
		return true;
	}
	if (bFull)
	{
		MustWait();
	}
	return false;
}

void UCropoutWorkAccessSubsystem::Leave(const FMassEntityHandle Villager)
{
	const FMassEntityManager* EntityManager = GetEntityManager();
	FCropoutAccessFragment* Access = EntityManager ? FindFragment<FCropoutAccessFragment>(*EntityManager, Villager) : nullptr;
	if (!Access)
	{
		return;
	}
	if (Access->State == ECropoutAccessState::InLine)
	{
		// The request was made for the spot. Nobody must lead the villager on along that path.
		FindFragment<FCropoutPathRequestFragment>(*EntityManager, Villager)->State = ECropoutPathState::None;
	}
	if (Access->Site.IsSet())
	{
		if (FCropoutWorkSlotsFragment* Slots = FindFragment<FCropoutWorkSlotsFragment>(*EntityManager, Access->Site))
		{
			for (FCropoutWorkSlot& Slot : Slots->Slots)
			{
				Slot.bLeaving |= Slot.Villager == Villager;
			}
		}
		if (FCropoutWaitLineFragment* Line = FindFragment<FCropoutWaitLineFragment>(*EntityManager, Access->Site))
		{
			Line->Approaching.RemoveSwap(Villager, EAllowShrinking::No);
			for (FCropoutWaitSpot& Spot : Line->Spots)
			{
				if (Spot.Villager == Villager)
				{
					Spot.Villager = FMassEntityHandle();
					Spot.Leaver = Villager;
					Spot.StartTime = 0.0;
				}
			}
		}
	}
	*Access = FCropoutAccessFragment();
}

// ---------------------------------------------------------------------------------------------------------------------
// Line
// ---------------------------------------------------------------------------------------------------------------------

bool UCropoutWorkAccessSubsystem::FindFirstSpot(const FMassEntityHandle Villager, const FCropoutTargetShape& Shape, const FCropoutApproachSettings& Approach,
	const FCropoutWorkSlotsFragment& Slots, const bool bAuthored, const FCropoutVillagerNav& Nav, FCropoutWaitSpot& OutSpot) const
{
	const UCropoutVillagerSubsystem* Villagers = UWorld::GetSubsystem<UCropoutVillagerSubsystem>(GetWorld());
	const double Spacing = GetSpacing();
	const auto TrySpot = [&](const FVector& RowPoint, const FVector& Direction)
	{
		FVector Place;
		// A little more than a villager behind the first row, so that who has finished can get out.
		if (!Nav.IsReachableGround(RowPoint + Direction * Spacing * 1.2, Place) || OverlapsSlot(Slots, Place, FMassEntityHandle())
			|| !Villagers || !Villagers->IsPlaceFree(Place, Villager))
		{
			return false;
		}
		OutSpot = FCropoutWaitSpot();
		OutSpot.Location = OutSpot.Anchor = Place;
		OutSpot.Direction = Direction;
		return true;
	};

	if (bAuthored)
	{
		// Behind the place that is nearest to where the villager comes from: "behind" is where a villager there turns its back to.
		TArray<const FCropoutWorkSlot*, TInlineAllocator<16>> Nearest;
		for (const FCropoutWorkSlot& Slot : Slots.Slots)
		{
			Nearest.Add(&Slot);
		}
		Nearest.Sort([&Nav](const FCropoutWorkSlot& A, const FCropoutWorkSlot& B)
		{
			return FVector::DistSquared2D(FVector(A.Location), Nav.GetLocation()) < FVector::DistSquared2D(FVector(B.Location), Nav.GetLocation());
		});
		for (const double Turn : {0.0, 35.0, -35.0, 70.0, -70.0})
		{
			for (const FCropoutWorkSlot* Slot : Nearest)
			{
				if (TrySpot(FVector(Slot->Location), -FVector(FVector2D(Slot->Facing), 0.0).RotateAngleAxis(Turn, FVector::UpVector)))
				{
					return true;
				}
			}
		}
		return false;
	}
	return TryDirections(Shape, Approach, Nav.GetLocation(), [&](const FVector& Direction)
	{
		FVector RowPoint;
		return Nav.FindRowPoint(Shape, Approach, Direction, RowPoint) && TrySpot(RowPoint, Direction);
	});
}

bool UCropoutWorkAccessSubsystem::FindNextSpot(const FMassEntityHandle Villager, const FCropoutWaitLineFragment& Line, const FCropoutWorkSlotsFragment& Slots,
	const FCropoutVillagerNav& Nav, FCropoutWaitSpot& OutSpot) const
{
	const UCropoutVillagerSubsystem* Villagers = UWorld::GetSubsystem<UCropoutVillagerSubsystem>(GetWorld());
	const FCropoutWaitSpot& Last = Line.Spots.Last();
	const double Spacing = GetSpacing();
	const double Variance = GetDefault<UCropoutMassSettings>()->WaitLineSideVariance;
	// Straight on if possible. Otherwise the line bends, as little as necessary, and goes on in the new direction.
	constexpr double TurnStep = 20.0;
	constexpr int32 MaxTurns = 6;
	const double FirstSide = FMath::RandBool() ? 1.0 : -1.0;
	for (int32 Index = 0; Index <= MaxTurns * 2; ++Index)
	{
		const double Turn = (Index % 2 ? FirstSide : -FirstSide) * ((Index + 1) / 2) * TurnStep;
		const FVector Direction = Last.Direction.RotateAngleAxis(Turn, FVector::UpVector);
		const FVector Side(-Direction.Y, Direction.X, 0.0);
		const FVector Anchor = Last.Anchor + Direction * Spacing * 1.1;
		FVector Place;
		if (!Nav.IsReachableGround(Anchor + Side * FMath::FRandRange(-Variance, Variance), Place) || !Nav.HasStraightWay(Last.Location, Place)
			|| OverlapsSlot(Slots, Place, FMassEntityHandle()) || !Villagers || !Villagers->IsPlaceFree(Place, Villager))
		{
			continue;
		}
		const bool bCrossesLine = Line.Spots.ContainsByPredicate([&Place, Spacing](const FCropoutWaitSpot& Spot)
		{
			return FVector::DistSquared2D(Spot.Location, Place) < FMath::Square(Spacing * 0.85);
		});
		if (bCrossesLine)
		{
			continue;
		}
		OutSpot = FCropoutWaitSpot();
		OutSpot.Location = Place;
		OutSpot.Anchor = FVector(Anchor.X, Anchor.Y, Place.Z);
		OutSpot.Direction = Direction;
		return true;
	}
	return false;
}

bool UCropoutWorkAccessSubsystem::FindLineEnd(const FMassEntityHandle Villager, const FCropoutTargetRef& Target, const FCropoutApproachSettings& Approach, FVector& OutLocation)
{
	const FMassEntityManager* EntityManager = GetEntityManager();
	const UCropoutWorldSubsystem* World = UWorld::GetSubsystem<UCropoutWorldSubsystem>(GetWorld());
	const FMassEntityHandle Site = GetSite(Target);
	if (!EntityManager || !World || !EntityManager->IsEntityActive(Villager))
	{
		return false;
	}
	const FCropoutWorkSlotsFragment* Slots = FindFragment<FCropoutWorkSlotsFragment>(*EntityManager, Site);
	const FCropoutWaitLineFragment* Line = FindFragment<FCropoutWaitLineFragment>(*EntityManager, Site);
	FCropoutTargetShape Shape;
	if (!Slots || !Line || !FCropoutTargetShape::Get(*World, Target, Shape))
	{
		return false;
	}
	if (!Line->Spots.IsEmpty())
	{
		OutLocation = Line->Spots.Last().Location;
		return true;
	}
	const bool bAuthored = FMassEntityView(*EntityManager, Site).GetConstSharedFragmentDataPtr<FCropoutAccessPointsFragment>() != nullptr;
	FCropoutWaitSpot Spot;
	if (!FindFirstSpot(Villager, Shape, Approach, *Slots, bAuthored, MakeNav(*EntityManager, Villager), Spot))
	{
		return false;
	}
	OutLocation = Spot.Location;
	return true;
}

bool UCropoutWorkAccessSubsystem::JoinLine(const FMassEntityHandle Villager, const FCropoutTargetRef& Target, const FCropoutApproachSettings& Approach)
{
	const FMassEntityManager* EntityManager = GetEntityManager();
	const UCropoutWorldSubsystem* World = UWorld::GetSubsystem<UCropoutWorldSubsystem>(GetWorld());
	const FMassEntityHandle Site = GetSite(Target);
	if (!EntityManager || !World || !EntityManager->IsEntityActive(Villager))
	{
		return false;
	}
	const FCropoutWorkSlotsFragment* Slots = FindFragment<FCropoutWorkSlotsFragment>(*EntityManager, Site);
	FCropoutWaitLineFragment* Line = FindFragment<FCropoutWaitLineFragment>(*EntityManager, Site);
	FCropoutTargetShape Shape;
	if (!Slots || !Line || !FCropoutTargetShape::Get(*World, Target, Shape))
	{
		return false;
	}
	Leave(Villager);
	const FCropoutVillagerNav Nav = MakeNav(*EntityManager, Villager);
	FCropoutWaitSpot Spot;
	if (Line->Spots.IsEmpty())
	{
		const bool bAuthored = FMassEntityView(*EntityManager, Site).GetConstSharedFragmentDataPtr<FCropoutAccessPointsFragment>() != nullptr;
		if (!FindFirstSpot(Villager, Shape, Approach, *Slots, bAuthored, Nav, Spot))
		{
			return false;
		}
		Line->Approach = Approach;
		Line->NextTry = 0.0;
	}
	else if (!FindNextSpot(Villager, *Line, *Slots, Nav, Spot))
	{
		return false;
	}
	Spot.Villager = Villager;
	Line->Spots.Add(Spot);
	MoveToSpot(*EntityManager, Villager, Site, Spot);
	SyncLineTag(Site);
	return true;
}

void UCropoutWorkAccessSubsystem::MoveToSpot(const FMassEntityManager& EntityManager, const FMassEntityHandle Villager, const FMassEntityHandle Site, const FCropoutWaitSpot& Spot) const
{
	const UCropoutMassSettings* Settings = GetDefault<UCropoutMassSettings>();
	const FMassEntityView View(EntityManager, Villager);
	FCropoutAccessFragment& Access = View.GetFragmentData<FCropoutAccessFragment>();
	Access.Site = Site;
	Access.State = ECropoutAccessState::InLine;
	Access.Place = Spot.Location;
	Access.Facing = -Spot.Direction;

	FCropoutPathRequestFragment& Request = View.GetFragmentData<FCropoutPathRequestFragment>();
	if (UCropoutVillagerSubsystem* Villagers = UWorld::GetSubsystem<UCropoutVillagerSubsystem>(GetWorld()))
	{
		Villagers->TakePlace(Spot.Location, Villager, Request);
	}
	Request.Destination = Spot.Location;
	Request.bHasDestination = false; // not for a Cropout Walk, the request is made here
	Request.SpeedScale = Settings->WaitLineSpeedScale;
	Request.EndDistance = 15.f;
	Request.ArrivalDistance = Settings->PlaceSpacing * 0.5f;
	Request.Request(static_cast<uint16>(Request.Serial + 1));
}

namespace
{
	/** Makes the tag match the line. Reads the line when it runs, so the order of several commands in one frame does not matter. */
	void ApplyLineTag(FMassEntityManager& EntityManager, const FMassEntityHandle Site)
	{
		const FCropoutWaitLineFragment* Line = FindFragment<FCropoutWaitLineFragment>(EntityManager, Site);
		if (!Line)
		{
			return;
		}
		if (Line->Spots.IsEmpty())
		{
			EntityManager.RemoveTagFromEntity(Site, FCropoutWaitLineTag::StaticStruct());
		}
		else
		{
			EntityManager.AddTagToEntity(Site, FCropoutWaitLineTag::StaticStruct());
		}
	}
}

void UCropoutWorkAccessSubsystem::SyncLineTag(const FMassEntityHandle Site) const
{
	FMassEntityManager* EntityManager = GetEntityManager();
	if (EntityManager->IsProcessing())
	{
		EntityManager->Defer().PushCommand<FMassDeferredChangeCompositionCommand>([Site](FMassEntityManager& Manager)
		{
			ApplyLineTag(Manager, Site);
		});
	}
	else
	{
		ApplyLineTag(*EntityManager, Site);
	}
}

void UCropoutWorkAccessSubsystem::UpdateLine(const FMassEntityHandle Site, UMassSignalSubsystem& Signals)
{
	const FMassEntityManager* EntityManager = GetEntityManager();
	const UCropoutWorldSubsystem* World = UWorld::GetSubsystem<UCropoutWorldSubsystem>(GetWorld());
	FCropoutWorkSlotsFragment* Slots = EntityManager ? FindFragment<FCropoutWorkSlotsFragment>(*EntityManager, Site) : nullptr;
	FCropoutWaitLineFragment* Line = EntityManager ? FindFragment<FCropoutWaitLineFragment>(*EntityManager, Site) : nullptr;
	if (!Slots || !Line || !World)
	{
		return;
	}
	TArray<FCropoutWaitSpot>& Spots = Line->Spots;
	const UCropoutMassSettings* Settings = GetDefault<UCropoutMassSettings>();
	const double Now = GetWorld()->GetTimeSeconds();
	const FCropoutTargetRef Target = GetTarget(Site);

	// Villagers that are gone, or were sent elsewhere without leaving (should not happen).
	for (FCropoutWaitSpot& Spot : Spots)
	{
		const FCropoutAccessFragment* Access = Spot.Villager.IsSet() ? FindFragment<FCropoutAccessFragment>(*EntityManager, Spot.Villager) : nullptr;
		if (Spot.Villager.IsSet() && (!Access || Access->Site != Site || Access->State != ECropoutAccessState::InLine))
		{
			Spot.Villager = FMassEntityHandle();
			Spot.StartTime = 0.0;
		}
	}

	FCropoutTargetShape Shape;
	if (!IsWorkable(Target) || !FCropoutTargetShape::Get(*World, Target, Shape))
	{
		// Nothing to wait for any more (used up, finished, has to grow): everybody chooses again what to do.
		for (const FCropoutWaitSpot& Spot : Spots)
		{
			if (FCropoutAccessFragment* Access = FindFragment<FCropoutAccessFragment>(*EntityManager, Spot.Villager))
			{
				*Access = FCropoutAccessFragment();
				Signals.SignalEntity(UE::Mass::Signals::NewStateTreeTaskRequired, Spot.Villager);
			}
		}
		Spots.Reset();
		SyncLineTag(Site);
		return;
	}

	// 1. A free slot for the first in line.
	const int32 NumSlots = Slots->Slots.Num();
	PruneSlots(*EntityManager, Site, *Slots);
	const bool bSlotFreed = Slots->Slots.Num() < NumSlots;
	if (Spots.Num() > 0 && Spots[0].Villager.IsSet() && (bSlotFreed || Now >= Line->NextTry))
	{
		constexpr double RetryInterval = 0.25;
		Line->NextTry = Now + RetryInterval;
		const FMassEntityHandle First = Spots[0].Villager;
		bool bFull = false;
		if (FindSlot(*EntityManager, First, Site, Shape, Line->Approach, MakeNav(*EntityManager, First), bFull))
		{
			FindFragment<FCropoutAccessFragment>(*EntityManager, First)->State = ECropoutAccessState::Granted;
			Spots[0].Villager = FMassEntityHandle();
			Spots[0].Leaver = First;
			Spots[0].StartTime = 0.0;
			Signals.SignalEntity(UE::Mass::Signals::NewStateTreeTaskRequired, First);
		}
	}

	// 2. The others move up. One starts only when the one before it has left the circle of its spot, and then not at once.
	const double Radius = GetSpacing() * 0.5;
	for (int32 Index = 1; Index < Spots.Num(); ++Index)
	{
		FCropoutWaitSpot& Next = Spots[Index - 1];
		FCropoutWaitSpot& Spot = Spots[Index];
		if (!Spot.Villager.IsSet() || Next.Villager.IsSet())
		{
			continue;
		}
		if (Next.StartTime == 0.0)
		{
			if (EntityManager->IsEntityActive(Next.Leaver) && FVector::Dist2D(GetVillagerLocation(*EntityManager, Next.Leaver), Next.Location) <= Radius)
			{
				continue;
			}
			Next.StartTime = Now + FMath::FRandRange(Settings->WaitLineStartDelayMin, FMath::Max(Settings->WaitLineStartDelayMin, Settings->WaitLineStartDelayMax));
		}
		if (Now < Next.StartTime)
		{
			continue;
		}
		Next.Villager = Spot.Villager;
		Next.StartTime = 0.0;
		Spot.Villager = FMassEntityHandle();
		Spot.Leaver = Next.Villager;
		Spot.StartTime = 0.0;
		MoveToSpot(*EntityManager, Next.Villager, Site, Next);
	}

	// 3. The end of the line, where nobody stands any more.
	while (!Spots.IsEmpty() && !Spots.Last().Villager.IsSet())
	{
		Spots.Pop(EAllowShrinking::No);
	}
	if (Spots.IsEmpty())
	{
		SyncLineTag(Site);
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// Debugging
// ---------------------------------------------------------------------------------------------------------------------

namespace
{
	void ForEachSite(FMassEntityManager& EntityManager, const TFunctionRef<void(FMassEntityHandle, const FTransform&, const FCropoutWorkSlotsFragment&, const FCropoutWaitLineFragment&)> Function)
	{
		FMassEntityQuery Query(EntityManager.AsShared());
		Query.AddRequirement<FTransformFragment>(EMassFragmentAccess::ReadOnly);
		Query.AddRequirement<FCropoutWorkSlotsFragment>(EMassFragmentAccess::ReadOnly);
		Query.AddRequirement<FCropoutWaitLineFragment>(EMassFragmentAccess::ReadOnly);
		FMassExecutionContext Context(EntityManager);
		Query.ForEachEntityChunk(Context, [&Function](FMassExecutionContext& ChunkContext)
		{
			const TConstArrayView<FTransformFragment> Transforms = ChunkContext.GetFragmentView<FTransformFragment>();
			const TConstArrayView<FCropoutWorkSlotsFragment> Slots = ChunkContext.GetFragmentView<FCropoutWorkSlotsFragment>();
			const TConstArrayView<FCropoutWaitLineFragment> Lines = ChunkContext.GetFragmentView<FCropoutWaitLineFragment>();
			for (FMassExecutionContext::FEntityIterator It = ChunkContext.CreateEntityIterator(); It; ++It)
			{
				if (!Slots[It].Slots.IsEmpty() || !Lines[It].Spots.IsEmpty())
				{
					Function(ChunkContext.GetEntity(It), Transforms[It].GetTransform(), Slots[It], Lines[It]);
				}
			}
		});
	}
}

FString UCropoutWorkAccessSubsystem::DescribeSites() const
{
	FString Text;
	FMassEntityManager* EntityManager = GetEntityManager();
	if (!EntityManager || EntityManager->IsProcessing())
	{
		return Text;
	}
	// Per site: "entity;x,y;slots;spots". A slot: villager,x,y,facing x,facing y,leaving. A spot: villager,x,y.
	// Then the villager there: x,y,looks x,looks y,action (0 none, 1 work, 2 deliver).
	const auto Describe = [EntityManager](const FMassEntityHandle Villager) -> FString
	{
		if (!EntityManager->IsEntityActive(Villager))
		{
			return TEXT(",0,0,0,0,0|");
		}
		const FMassEntityView View(*EntityManager, Villager);
		const FTransform& Transform = View.GetFragmentData<FTransformFragment>().GetTransform();
		const FVector Forward = Transform.GetRotation().GetForwardVector();
		return FString::Printf(TEXT(",%.0f,%.0f,%.3f,%.3f,%d|"), Transform.GetLocation().X, Transform.GetLocation().Y, Forward.X, Forward.Y,
			static_cast<int32>(View.GetFragmentData<FCropoutVillagerVisualFragment>().Action));
	};
	ForEachSite(*EntityManager, [&Text, &Describe](const FMassEntityHandle Site, const FTransform& Transform, const FCropoutWorkSlotsFragment& Slots, const FCropoutWaitLineFragment& Line)
	{
		Text += FString::Printf(TEXT("%d;%.0f,%.0f;"), Site.Index, Transform.GetLocation().X, Transform.GetLocation().Y);
		for (const FCropoutWorkSlot& Slot : Slots.Slots)
		{
			Text += FString::Printf(TEXT("%d,%.0f,%.0f,%.3f,%.3f,%d"), Slot.Villager.Index, Slot.Location.X, Slot.Location.Y, Slot.Facing.X, Slot.Facing.Y, Slot.bLeaving) + Describe(Slot.Villager);
		}
		Text += TEXT(";");
		for (const FCropoutWaitSpot& Spot : Line.Spots)
		{
			Text += FString::Printf(TEXT("%d,%.0f,%.0f"), Spot.Villager.Index, Spot.Location.X, Spot.Location.Y) + Describe(Spot.Villager);
		}
		Text += TEXT("\n");
	});
	return Text;
}

void UCropoutWorkAccessSubsystem::DrawDebug() const
{
#if ENABLE_DRAW_DEBUG
	const UWorld* World = GetWorld();
	const float Radius = static_cast<float>(GetSpacing() * 0.5);
	const auto Circle = [World, Radius](const FVector& Location, const FColor Color)
	{
		DrawDebugCircle(World, Location + FVector(0.0, 0.0, 12.0), Radius, 24, Color, false, -1.f, 0, 3.f, FVector::ForwardVector, FVector::RightVector, false);
	};
	ForEachSite(*GetEntityManager(), [&](FMassEntityHandle, const FTransform&, const FCropoutWorkSlotsFragment& Slots, const FCropoutWaitLineFragment& Line)
	{
		for (const FCropoutWorkSlot& Slot : Slots.Slots)
		{
			const FVector Location(Slot.Location);
			const FColor Color = !Slot.Villager.IsSet() ? FColor::Blue : Slot.bLeaving ? FColor::Yellow : FColor::Green;
			Circle(Location, Color);
			DrawDebugDirectionalArrow(World, Location + FVector(0.0, 0.0, 12.0), Location + FVector(FVector2D(Slot.Facing) * Radius, 12.0), 30.f, Color, false, -1.f, 0, 3.f);
		}
		for (int32 Index = 0; Index < Line.Spots.Num(); ++Index)
		{
			Circle(Line.Spots[Index].Location, FColor::Orange);
			if (Index > 0)
			{
				DrawDebugLine(World, Line.Spots[Index - 1].Location + FVector(0.0, 0.0, 12.0), Line.Spots[Index].Location + FVector(0.0, 0.0, 12.0), FColor::Orange, false, -1.f, 0, 2.f);
			}
		}
	});
#endif
}

// ---------------------------------------------------------------------------------------------------------------------
// Processor
// ---------------------------------------------------------------------------------------------------------------------

UCropoutWaitLineProcessor::UCropoutWaitLineProcessor()
	: LineQuery(*this)
	, VillagerQuery(*this)
{
	ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::AllNetModes);
	// After the StateTrees, where villagers join and leave. Before the path requests, so that who moves up starts this frame.
	ExecutionOrder.ExecuteInGroup = UE::Mass::ProcessorGroupNames::Tasks;
	ExecutionOrder.ExecuteAfter.Add(UE::Mass::ProcessorGroupNames::Behavior);
	ExecutionOrder.ExecuteBefore.Add(UCropoutPathRequestProcessor::StaticClass()->GetFName());
	bRequiresGameThreadExecution = true; // NavMesh queries
}

void UCropoutWaitLineProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager)
{
	LineQuery.AddRequirement<FCropoutWaitLineFragment>(EMassFragmentAccess::ReadWrite);
	LineQuery.AddRequirement<FCropoutWorkSlotsFragment>(EMassFragmentAccess::ReadWrite);
	LineQuery.AddTagRequirement<FCropoutWaitLineTag>(EMassFragmentPresence::All);
	LineQuery.AddSubsystemRequirement<UCropoutWorkAccessSubsystem>(EMassFragmentAccess::ReadWrite);
	LineQuery.AddSubsystemRequirement<UMassSignalSubsystem>(EMassFragmentAccess::ReadWrite);

	VillagerQuery.AddRequirement<FCropoutAccessFragment>(EMassFragmentAccess::ReadWrite);
	VillagerQuery.AddRequirement<FCropoutPathRequestFragment>(EMassFragmentAccess::ReadWrite);
	VillagerQuery.AddRequirement<FTransformFragment>(EMassFragmentAccess::ReadOnly);
	VillagerQuery.AddSubsystemRequirement<UCropoutVillagerSubsystem>(EMassFragmentAccess::ReadWrite);
	VillagerQuery.AddSubsystemRequirement<UCropoutWorldSubsystem>(EMassFragmentAccess::ReadOnly);
}

void UCropoutWaitLineProcessor::Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context)
{
	LineQuery.ForEachEntityChunk(Context, [](FMassExecutionContext& ChunkContext)
	{
		UCropoutWorkAccessSubsystem* Access = ChunkContext.GetMutableSubsystem<UCropoutWorkAccessSubsystem>();
		UMassSignalSubsystem* Signals = ChunkContext.GetMutableSubsystem<UMassSignalSubsystem>();
		if (!Access || !Signals)
		{
			return;
		}
		for (FMassExecutionContext::FEntityIterator It = ChunkContext.CreateEntityIterator(); It; ++It)
		{
			Access->UpdateLine(ChunkContext.GetEntity(It), *Signals);
		}
	});
}

UCropoutHoldPlaceProcessor::UCropoutHoldPlaceProcessor()
	: Query(*this)
{
	ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::AllNetModes);
	// The engine's standing avoidance moves the ghost, steering follows it in the next frame. This comes in between.
	ExecutionOrder.ExecuteAfter.Add(UE::Mass::ProcessorGroupNames::Avoidance);
	bRequiresGameThreadExecution = false; // only fragments
}

void UCropoutHoldPlaceProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager)
{
	Query.AddRequirement<FCropoutAccessFragment>(EMassFragmentAccess::ReadOnly);
	Query.AddRequirement<FMassMoveTargetFragment>(EMassFragmentAccess::ReadOnly);
	Query.AddRequirement<FMassGhostLocationFragment>(EMassFragmentAccess::ReadWrite);
}

void UCropoutHoldPlaceProcessor::Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context)
{
	Query.ParallelForEachEntityChunk(Context, [](FMassExecutionContext& ChunkContext)
	{
		const TConstArrayView<FCropoutAccessFragment> Accesses = ChunkContext.GetFragmentView<FCropoutAccessFragment>();
		const TConstArrayView<FMassMoveTargetFragment> MoveTargets = ChunkContext.GetFragmentView<FMassMoveTargetFragment>();
		const TArrayView<FMassGhostLocationFragment> Ghosts = ChunkContext.GetMutableFragmentView<FMassGhostLocationFragment>();
		for (FMassExecutionContext::FEntityIterator It = ChunkContext.CreateEntityIterator(); It; ++It)
		{
			if (Accesses[It].HasPlace() && MoveTargets[It].GetCurrentAction() == EMassMovementAction::Stand)
			{
				Ghosts[It].Location = MoveTargets[It].Center;
				Ghosts[It].Velocity = FVector::ZeroVector;
			}
		}
	});
}
