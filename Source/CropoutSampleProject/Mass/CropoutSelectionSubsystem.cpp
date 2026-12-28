#include "Mass/CropoutSelectionSubsystem.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/HUD.h"
#include "GameFramework/PlayerController.h"
#include "Mass/CropoutInteractableTypes.h"
#include "Mass/CropoutMassSettings.h"
#include "Mass/CropoutVillagerSubsystem.h"
#include "Mass/CropoutWorldSubsystem.h"
#include "Mass/EntityFragments.h"
#include "MassEntityManager.h"
#include "MassEntitySubsystem.h"
#include "MassEntityView.h"
#include "Materials/MaterialInterface.h"

namespace
{
	/** Ray length used where the camera looks above the horizon. */
	constexpr double MaxRayLength = 200000.0;

	/** The part of a cursor ray in which something selectable can be. */
	struct FPickRay
	{
		FVector Start = FVector::ZeroVector;
		FVector End = FVector::ZeroVector;
		FVector Direction = FVector::ForwardVector;
		FVector Camera = FVector::ZeroVector;

		FBox GetFootprint(const double Margin) const
		{
			FBox Box(ForceInit);
			Box += Start;
			Box += End;
			return Box.ExpandBy(Margin);
		}
	};

	bool MakeRay(const APlayerController& Player, const FVector2D& ScreenPosition, FPickRay& Out)
	{
		if (!Player.DeprojectScreenPositionToWorld(ScreenPosition.X, ScreenPosition.Y, Out.Camera, Out.Direction))
		{
			return false;
		}
		// Between the highest selectable thing and a little below the ground. A camera inside that layer starts at itself.
		const UCropoutMassSettings* Settings = GetDefault<UCropoutMassSettings>();
		const auto DistanceToHeight = [&Out](const double Height)
		{
			const double Distance = Out.Direction.Z < -UE_KINDA_SMALL_NUMBER ? (Height - Out.Camera.Z) / Out.Direction.Z : MaxRayLength;
			return FMath::Clamp(Distance, 0.0, MaxRayLength);
		};
		Out.Start = Out.Camera + Out.Direction * DistanceToHeight(Settings->SelectableHeight);
		Out.End = Out.Camera + Out.Direction * DistanceToHeight(-Settings->GroundTolerance);
		return true;
	}

	/** Size of one screen pixel at one centimeter from the camera. */
	double GetPixelScale(const APlayerController& Player)
	{
		int32 Width = 0, Height = 0;
		Player.GetViewportSize(Width, Height);
		FVector Origin, Left, Right;
		if (Width < 2 || !Player.DeprojectScreenPositionToWorld(Width * 0.5f, Height * 0.5f, Origin, Left)
			|| !Player.DeprojectScreenPositionToWorld(Width * 0.5f + 1.f, Height * 0.5f, Origin, Right))
		{
			return 0.0;
		}
		return FVector::Dist(Left, Right);
	}

	/** Best candidate so far. A direct hit always beats a near miss. */
	struct FBestPick
	{
		FMassEntityHandle Entity;
		bool bDirect = false;
		/** Direct hits: distance along the ray. Near misses: distance from the ray, as a part of what is allowed. */
		double Score = UE_BIG_NUMBER;

		void Offer(const FMassEntityHandle InEntity, const bool bInDirect, const double InScore)
		{
			if (bInDirect != bDirect ? bInDirect : InScore < Score)
			{
				Entity = InEntity;
				bDirect = bInDirect;
				Score = InScore;
			}
		}
	};
}

bool UCropoutSelectionSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UCropoutSelectionSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UCropoutSelectionSubsystem, STATGROUP_Tickables);
}

void UCropoutSelectionSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);

	const UCropoutMassSettings* Settings = GetDefault<UCropoutMassSettings>();
	if (UStaticMesh* Mesh = Settings->SelectionMarkerMesh.LoadSynchronous())
	{
		FActorSpawnParameters SpawnParameters;
		SpawnParameters.ObjectFlags |= RF_Transient;
		if (AActor* Owner = InWorld.SpawnActor<AActor>(SpawnParameters))
		{
			Markers = NewObject<UInstancedStaticMeshComponent>(Owner, TEXT("SelectionMarkers"));
			Markers->SetStaticMesh(Mesh);
			if (UMaterialInterface* Material = Settings->SelectionMarkerMaterial.LoadSynchronous())
			{
				Markers->SetMaterial(0, Material);
			}
			Markers->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Markers->SetCanEverAffectNavigation(false);
			Markers->SetCastShadow(false);
			Owner->SetRootComponent(Markers);
			Markers->RegisterComponent();
		}
	}
	// Every HUD broadcasts this after drawing. It saves a HUD class or widget for one rectangle.
	DrawHandle = AHUD::OnHUDPostRender.AddUObject(this, &UCropoutSelectionSubsystem::DrawBox);
}

void UCropoutSelectionSubsystem::Deinitialize()
{
	AHUD::OnHUDPostRender.Remove(DrawHandle);
	DrawHandle.Reset();
	Markers = nullptr; // belongs to its actor, which the world destroys
	Super::Deinitialize();
}

const FMassEntityManager* UCropoutSelectionSubsystem::GetEntityManager() const
{
	const UMassEntitySubsystem* EntitySubsystem = UWorld::GetSubsystem<UMassEntitySubsystem>(GetWorld());
	return EntitySubsystem ? &EntitySubsystem->GetEntityManager() : nullptr;
}

bool UCropoutSelectionSubsystem::GetLocation(const FMassEntityHandle Entity, FVector& OutLocation) const
{
	const FMassEntityManager* EntityManager = GetEntityManager();
	if (!EntityManager || !EntityManager->IsEntityActive(Entity))
	{
		return false;
	}
	OutLocation = FMassEntityView(*EntityManager, Entity).GetFragmentData<FTransformFragment>().GetTransform().GetLocation();
	return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Picking
// ---------------------------------------------------------------------------------------------------------------------

FMassEntityHandle UCropoutSelectionSubsystem::Pick(const APlayerController& Player, const FVector2D& ScreenPosition, const ECropoutSelectableFlags Selectables) const
{
	const FMassEntityManager* EntityManager = GetEntityManager();
	FPickRay Ray;
	if (!EntityManager || !MakeRay(Player, ScreenPosition, Ray))
	{
		return FMassEntityHandle();
	}
	const UCropoutMassSettings* Settings = GetDefault<UCropoutMassSettings>();

	// Villagers first. They are small and move in front of and behind large things, so they win over interactables.
	const UCropoutVillagerSubsystem* Villagers = UWorld::GetSubsystem<UCropoutVillagerSubsystem>(GetWorld());
	if (Villagers && EnumHasAnyFlags(Selectables, ECropoutSelectableFlags::Villagers))
	{
		// Zoomed out a villager is only a few pixels wide. Around the pointer a circle of this many pixels counts as well.
		const double PixelScale = GetPixelScale(Player) * Settings->MinPickRadius;
		const double LargestMiss = PixelScale * FVector::Dist(Ray.Camera, Ray.End);
		TArray<FCropoutGridItem> Found;
		Villagers->GetGrid().Query(Ray.GetFootprint(LargestMiss), Found);
		FBestPick Best;
		for (const FCropoutGridItem& Item : Found)
		{
			if (!EntityManager->IsEntityActive(Item.Entity))
			{
				continue;
			}
			const FMassEntityView View(*EntityManager, Item.Entity);
			const FCropoutVillagerParameters& Parameters = View.GetConstSharedFragmentData<FCropoutVillagerParameters>();
			const FVector Foot = View.GetFragmentData<FTransformFragment>().GetTransform().GetLocation();
			const double Radius = Parameters.AgentRadius;
			const FVector Bottom = Foot + FVector(0.0, 0.0, Radius);
			const FVector Top = Foot + FVector(0.0, 0.0, FMath::Max<double>(Radius, Parameters.AgentHeight - Radius));
			FVector OnRay, OnAxis;
			FMath::SegmentDistToSegmentSafe(Ray.Start, Ray.End, Bottom, Top, OnRay, OnAxis);
			const double Miss = FVector::Dist(OnRay, OnAxis);
			const double Along = FVector::Dist(Ray.Camera, OnRay);
			if (Miss <= Radius)
			{
				Best.Offer(Item.Entity, true, Along);
			}
			else if (const double Allowed = PixelScale * Along; Miss <= Allowed)
			{
				Best.Offer(Item.Entity, false, Miss / Allowed);
			}
		}
		if (Best.Entity.IsSet())
		{
			return Best.Entity;
		}
	}

	const UCropoutWorldSubsystem* World = UWorld::GetSubsystem<UCropoutWorldSubsystem>(GetWorld());
	if (World && EnumHasAnyFlags(Selectables, ECropoutSelectableFlags::Interactables))
	{
		TArray<FMassEntityHandle> Found;
		World->FindInBox(Ray.GetFootprint(0.0), ECropoutInteractableKindFlags::All, Found);
		FBestPick Best;
		for (const FMassEntityHandle Entity : Found)
		{
			FTransform Transform;
			FBox Bounds;
			if (!World->GetMeshBounds(Entity, Transform, Bounds))
			{
				continue;
			}
			// In the space of the mesh its bounds are an upright box, however the interactable is turned.
			const FVector Start = Transform.InverseTransformPosition(Ray.Start);
			const FVector End = Transform.InverseTransformPosition(Ray.End);
			FVector HitLocation, HitNormal;
			float HitTime = 0.f;
			if (FMath::LineExtentBoxIntersection(Bounds, Start, End, FVector::ZeroVector, HitLocation, HitNormal, HitTime))
			{
				Best.Offer(Entity, true, HitTime);
			}
		}
		return Best.Entity;
	}
	return FMassEntityHandle();
}

bool UCropoutSelectionSubsystem::PickLocation(APlayerController* Player, const FVector2D ScreenPosition, const int32 Selectables, FVector& Location) const
{
	return Player && GetLocation(Pick(*Player, ScreenPosition, static_cast<ECropoutSelectableFlags>(Selectables)), Location);
}

bool UCropoutSelectionSubsystem::UpdatePointer(const APlayerController* Player)
{
	if (!Player)
	{
		return false;
	}
	if (bPointerIsScreenCenter)
	{
		int32 Width = 0, Height = 0;
		Player->GetViewportSize(Width, Height);
		PointerPosition = FVector2D(Width, Height) * 0.5;
		return true;
	}
	float X = 0.f, Y = 0.f;
	bool bTouched = false;
	Player->GetInputTouchState(ETouchIndex::Touch1, X, Y, bTouched);
	if (bTouched || Player->GetMousePosition(X, Y))
	{
		PointerPosition = FVector2D(X, Y);
		return true;
	}
	return false;
}

FVector UCropoutSelectionSubsystem::UpdateHover(APlayerController* Player, const FVector GroundPoint, const bool bScreenCenter)
{
	bPointerIsScreenCenter = bScreenCenter;
	if (!UpdatePointer(Player) || BoxStart.IsSet())
	{
		return GroundPoint;
	}
	// While an order is given only its target matters, not the villagers standing around it.
	const ECropoutSelectableFlags Selectables = OrderVillager.IsSet() ? ECropoutSelectableFlags::Interactables : ECropoutSelectableFlags::All;
	FVector Location;
	return GetLocation(Pick(*Player, PointerPosition, Selectables), Location) ? FVector(Location.X, Location.Y, GroundPoint.Z) : GroundPoint;
}

// ---------------------------------------------------------------------------------------------------------------------
// Gestures
// ---------------------------------------------------------------------------------------------------------------------

ECropoutPressResult UCropoutSelectionSubsystem::Press(APlayerController* Player)
{
	return PressAt(Player, GetPointer(Player));
}

ECropoutPressResult UCropoutSelectionSubsystem::PressAt(APlayerController* Player, const FVector2D ScreenPosition)
{
	bPressed = true;
	PressPosition = ScreenPosition;
	FPickRay Ray;
	PressGround = Player && MakeRay(*Player, ScreenPosition, Ray) ? Ray.End : FVector::ZeroVector;
	OrderVillager = Player ? Pick(*Player, ScreenPosition, ECropoutSelectableFlags::Villagers) : FMassEntityHandle();
	if (!OrderVillager.IsSet())
	{
		return ECropoutPressResult::Ground;
	}
	if (!Selection.Contains(OrderVillager))
	{
		Selection = {OrderVillager};
	}
	return ECropoutPressResult::Villager;
}

bool UCropoutSelectionSubsystem::IsClick(const APlayerController& Player, const FVector2D& ScreenPosition) const
{
	// Both have to be the same. Dragging the camera keeps the ground under the mouse, only the screen position changes. With
	// a gamepad the pointer stays in the middle of the screen and the camera moves, so only the ground changes.
	const double Tolerance = GetDefault<UCropoutMassSettings>()->ClickTolerance;
	FVector2D GroundOnScreen;
	return FVector2D::Distance(PressPosition, ScreenPosition) <= Tolerance
		&& Player.ProjectWorldLocationToScreen(PressGround, GroundOnScreen)
		&& FVector2D::Distance(GroundOnScreen, ScreenPosition) <= Tolerance;
}

bool UCropoutSelectionSubsystem::Release(APlayerController* Player, AActor* HoverActor)
{
	return ReleaseAt(Player, GetPointer(Player), HoverActor);
}

bool UCropoutSelectionSubsystem::ReleaseAt(APlayerController* Player, const FVector2D ScreenPosition, AActor* HoverActor)
{
	if (!bPressed || !Player)
	{
		return false;
	}
	const UCropoutMassSettings* Settings = GetDefault<UCropoutMassSettings>();
	const FMassEntityHandle Villager = OrderVillager;
	const bool bClick = IsClick(*Player, ScreenPosition);
	bPressed = false;
	OrderVillager = FMassEntityHandle();

	if (Villager.IsSet() && bClick)
	{
		Selection = {Villager}; // a click on one of a group selects only that one
		return false;
	}
	if (!Villager.IsSet() && !bClick)
	{
		return false; // the camera was dragged
	}

	FOrder Order;
	const FMassEntityHandle Entity = Pick(*Player, ScreenPosition, ECropoutSelectableFlags::Interactables);
	if (Entity.IsSet())
	{
		Order.Target = FCropoutTargetRef::FromEntity(Entity);
	}
	else if (HoverActor)
	{
		const UCropoutWorldSubsystem* World = UWorld::GetSubsystem<UCropoutWorldSubsystem>(GetWorld());
		const FMassEntityHandle Shown = World ? World->GetProxyEntity(HoverActor) : FMassEntityHandle();
		Order.Target = Shown.IsSet() ? FCropoutTargetRef::FromEntity(Shown) : FCropoutTargetRef::FromActor(HoverActor);
	}
	const UCropoutVillagerSubsystem* Villagers = UWorld::GetSubsystem<UCropoutVillagerSubsystem>(GetWorld());
	const bool bOrder = Villagers && !Selection.IsEmpty() && !Villagers->GetJobFor(Order.Target).IsNone();
	if (bOrder)
	{
		Order.Villagers = Selection;
		Orders.Add(MoveTemp(Order));
	}
	if (!bOrder || !Settings->bKeepSelectionAfterOrder)
	{
		Selection.Reset();
	}
	return bOrder;
}

void UCropoutSelectionSubsystem::BeginBox(APlayerController* Player)
{
	bPressed = false;
	OrderVillager = FMassEntityHandle();
	BoxStart = GetPointer(Player);
}

int32 UCropoutSelectionSubsystem::EndBox(APlayerController* Player)
{
	if (!BoxStart.IsSet())
	{
		return Selection.Num();
	}
	const FVector2D Start = BoxStart.GetValue();
	BoxStart.Reset();
	const FVector2D End = GetPointer(Player);
	if (FVector2D::Distance(Start, End) <= GetDefault<UCropoutMassSettings>()->ClickTolerance)
	{
		ClearSelection();
		return 0;
	}
	return SelectBox(Player, Start, End);
}

int32 UCropoutSelectionSubsystem::SelectBox(APlayerController* Player, const FVector2D CornerA, const FVector2D CornerB)
{
	Selection.Reset();
	const FMassEntityManager* EntityManager = GetEntityManager();
	const UCropoutVillagerSubsystem* Villagers = UWorld::GetSubsystem<UCropoutVillagerSubsystem>(GetWorld());
	if (!Player || !EntityManager || !Villagers)
	{
		return 0;
	}

	// 1. The ground the rectangle covers, as an axis aligned box: the cells of the grid to look at.
	const FBox2D Rectangle(FVector2D::Min(CornerA, CornerB), FVector2D::Max(CornerA, CornerB));
	FBox Ground(ForceInit);
	for (const FVector2D& Corner : {Rectangle.Min, FVector2D(Rectangle.Max.X, Rectangle.Min.Y), Rectangle.Max, FVector2D(Rectangle.Min.X, Rectangle.Max.Y)})
	{
		FPickRay Ray;
		if (!MakeRay(*Player, Corner, Ray))
		{
			return 0;
		}
		Ground += Ray.Start;
		Ground += Ray.End;
	}
	TArray<FCropoutGridItem> Found;
	Villagers->GetGrid().Query(Ground, Found);

	// 2. Exact test on the screen, with the middle of the body: what looks inside is inside.
	for (const FCropoutGridItem& Item : Found)
	{
		if (!EntityManager->IsEntityActive(Item.Entity))
		{
			continue;
		}
		const FMassEntityView View(*EntityManager, Item.Entity);
		const FVector Middle = View.GetFragmentData<FTransformFragment>().GetTransform().GetLocation()
			+ FVector(0.0, 0.0, View.GetConstSharedFragmentData<FCropoutVillagerParameters>().AgentHeight * 0.5);
		FVector2D OnScreen;
		if (Player->ProjectWorldLocationToScreen(Middle, OnScreen) && Rectangle.IsInsideOrOn(OnScreen))
		{
			Selection.AddUnique(Item.Entity);
		}
	}
	return Selection.Num();
}

void UCropoutSelectionSubsystem::ClearSelection()
{
	Selection.Reset();
	OrderVillager = FMassEntityHandle();
	bPressed = false;
	BoxStart.Reset();
}

bool UCropoutSelectionSubsystem::GetOrderStart(FVector& Location) const
{
	return GetLocation(OrderVillager, Location);
}

TArray<FVector> UCropoutSelectionSubsystem::GetSelectedLocations() const
{
	TArray<FVector> Locations;
	for (const FMassEntityHandle Entity : Selection)
	{
		FVector Location;
		if (GetLocation(Entity, Location))
		{
			Locations.Add(Location);
		}
	}
	return Locations;
}

// ---------------------------------------------------------------------------------------------------------------------
// Every frame
// ---------------------------------------------------------------------------------------------------------------------

void UCropoutSelectionSubsystem::Tick(const float DeltaTime)
{
	Super::Tick(DeltaTime);
	const FMassEntityManager* EntityManager = GetEntityManager();
	if (!EntityManager)
	{
		return;
	}
	Selection.RemoveAll([EntityManager](const FMassEntityHandle Entity) { return !EntityManager->IsEntityActive(Entity); });
	if (!EntityManager->IsProcessing())
	{
		FlushOrders();
	}
	UpdateMarkers();
}

void UCropoutSelectionSubsystem::FlushOrders()
{
	UCropoutVillagerSubsystem* Villagers = UWorld::GetSubsystem<UCropoutVillagerSubsystem>(GetWorld());
	const TArray<FOrder> Pending = MoveTemp(Orders);
	Orders.Reset();
	for (const FOrder& Order : Pending)
	{
		for (const FMassEntityHandle Villager : Order.Villagers)
		{
			if (Villagers)
			{
				Villagers->CommandEntity(Villager, Order.Target);
			}
		}
	}
}

void UCropoutSelectionSubsystem::UpdateMarkers()
{
	if (!Markers || (Selection.IsEmpty() && Markers->GetInstanceCount() == 0))
	{
		return;
	}
	const UCropoutMassSettings* Settings = GetDefault<UCropoutMassSettings>();
	const double MeshRadius = Markers->GetStaticMesh() ? FMath::Max(1.0, Markers->GetStaticMesh()->GetBounds().BoxExtent.X) : 1.0;
	const FVector Scale(Settings->SelectionMarkerRadius / MeshRadius, Settings->SelectionMarkerRadius / MeshRadius, 1.0);
	TArray<FTransform> Transforms;
	for (const FVector& Location : GetSelectedLocations())
	{
		Transforms.Emplace(FQuat::Identity, Location + FVector(0.0, 0.0, Settings->SelectionMarkerHeight), Scale);
	}
	if (Transforms.Num() == Markers->GetInstanceCount())
	{
		Markers->BatchUpdateInstancesTransforms(0, Transforms, /*bWorldSpace*/true, /*bMarkRenderStateDirty*/true, /*bTeleport*/true);
	}
	else
	{
		Markers->ClearInstances();
		Markers->AddInstances(Transforms, /*bShouldReturnIndices*/false, /*bWorldSpace*/true);
	}
}

void UCropoutSelectionSubsystem::DrawBox(AHUD* HUD, UCanvas*) const
{
	// The broadcast is global: other worlds (a second PIE window) draw their own box. The canvas passed is the debug canvas,
	// so the box is drawn with the functions of the HUD, which use the one for the game.
	if (!BoxStart.IsSet() || !HUD || HUD->GetWorld() != GetWorld())
	{
		return;
	}
	const UCropoutMassSettings* Settings = GetDefault<UCropoutMassSettings>();
	const FVector2D Min = FVector2D::Min(BoxStart.GetValue(), PointerPosition);
	const FVector2D Size = FVector2D::Max(BoxStart.GetValue(), PointerPosition) - Min;
	const double Line = Settings->SelectionBoxThickness;
	HUD->DrawRect(Settings->SelectionBoxFill, Min.X, Min.Y, Size.X, Size.Y);
	HUD->DrawRect(Settings->SelectionBoxBorder, Min.X, Min.Y, Size.X, Line);
	HUD->DrawRect(Settings->SelectionBoxBorder, Min.X, Min.Y + Size.Y, Size.X + Line, Line);
	HUD->DrawRect(Settings->SelectionBoxBorder, Min.X, Min.Y, Line, Size.Y);
	HUD->DrawRect(Settings->SelectionBoxBorder, Min.X + Size.X, Min.Y, Line, Size.Y);
}
