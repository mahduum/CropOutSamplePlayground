#include "Segments/CropoutSegmentActor.h"
#include "Components/BoxComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/PostProcessComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/StaticMesh.h"
#include "Mass/CropoutMassTypes.h"
#include "Materials/MaterialInterface.h"
#include "Segments/CropoutSegmentData.h"
#include "UObject/ConstructorHelpers.h"

using namespace CropoutSegments;

ACropoutSegmentActor::ACropoutSegmentActor()
{
	PrimaryActorTick.bCanEverTick = false;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent->SetMobility(EComponentMobility::Static); // the pieces are static and can only be attached to a static root

	Backdrop = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Backdrop"));
	Backdrop->SetupAttachment(RootComponent);
	Backdrop->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Backdrop->SetCanEverAffectNavigation(false);
	Backdrop->SetCastShadow(false);
	Backdrop->SetVisibility(false);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Plane(TEXT("/Engine/BasicShapes/Plane.Plane"));
	Backdrop->SetStaticMesh(Plane.Object);

	Light = CreateDefaultSubobject<UDirectionalLightComponent>(TEXT("Light"));
	Light->SetupAttachment(RootComponent);
	Light->SetMobility(EComponentMobility::Movable);
	Light->SetCastShadows(false);
	Light->bAtmosphereSunLight = false;
	// The tunnels are lit by this light only, by day and by night (see AddPool). It also lights the villagers in them.
	Light->SetLightingChannels(true, true, false);
	// Two directional lights are in the level while it is on.
	Light->SetForwardShadingPriority(1);
	Light->SetRelativeRotation(FRotator(-65.0, 35.0, 0.0));
	Light->SetVisibility(false);

	Picture = CreateDefaultSubobject<UPostProcessComponent>(TEXT("Picture"));
	Picture->SetupAttachment(RootComponent);
	Picture->bUnbound = true;
	Picture->bEnabled = false;
	Picture->Priority = 10.f;
	Picture->Settings.bOverride_AutoExposureMinBrightness = true;
	Picture->Settings.bOverride_AutoExposureMaxBrightness = true;
}

void ACropoutSegmentActor::SetData(const UCropoutSegmentData& Data)
{
	for (const TPair<FName, TSoftObjectPtr<UStaticMesh>>& Piece : Data.Pieces)
	{
		Meshes.Add(Piece.Key, Piece.Value.LoadSynchronous());
	}
	HologramMaterial = Data.HologramMaterial.LoadSynchronous();
	Backdrop->SetMaterial(0, Data.BackdropMaterial.LoadSynchronous());
	// The plane is 1 x 1 m: wider than any island, so that its edge is never seen.
	constexpr double BackdropSize = 1000.0;
	Backdrop->SetRelativeScale3D(FVector(BackdropSize, BackdropSize, 1.0));
	Light->SetIntensity(Data.LightIntensity);
	Light->SetLightColor(Data.LightColor);
	Picture->Settings.AutoExposureMinBrightness = Data.Exposure;
	Picture->Settings.AutoExposureMaxBrightness = Data.Exposure;
}

bool ACropoutSegmentActor::IsShown(const FPool& Pool) const
{
	if (ViewFloor == GroundFloor)
	{
		// All floors: the ground covers everything but what lies under a hole, and a shaft can go down several of them.
		// Plans below ground are not seen from up here.
		return Pool.Layer == ECropoutPieceLayer::Entrance || (bSeenThroughHoles && !Pool.bHologram);
	}
	// Deeper floors lie under the backdrop, which is open where a shaft goes on: there the next room is seen with its ladder.
	return (Pool.Layer != ECropoutPieceLayer::Entrance && Pool.Floor < ViewFloor) || (Pool.Layer == ECropoutPieceLayer::Room && Pool.Floor == ViewFloor);
}

int32 ACropoutSegmentActor::FindOrAddPool(const FCropoutSegmentPiece& Piece, const int32 Floor)
{
	const FKey Key{Piece.Name, Floor, Piece.bHologram};
	if (const int32* Found = PoolIndices.Find(Key))
	{
		return *Found;
	}
	const TObjectPtr<UStaticMesh>* Mesh = Meshes.Find(Piece.Name);
	if (!Mesh || !*Mesh)
	{
		UE_LOG(LogCropoutMass, Warning, TEXT("No mesh for the tunnel piece %s."), *Piece.Name.ToString());
		return PoolIndices.Add(Key, INDEX_NONE); // once is enough
	}
	if (Piece.bHologram && !HologramMaterial)
	{
		UE_LOG(LogCropoutMass, Warning, TEXT("No hologram material: the planned tunnel piece %s is not shown."), *Piece.Name.ToString());
		return PoolIndices.Add(Key, INDEX_NONE);
	}
	UInstancedStaticMeshComponent* Component = NewObject<UInstancedStaticMeshComponent>(this, NAME_None, RF_Transient);
	Component->SetMobility(EComponentMobility::Static);
	Component->SetStaticMesh(*Mesh);
	Component->SetGenerateOverlapEvents(false);
	if (Piece.bHologram)
	{
		for (int32 Slot = 0; Slot < Component->GetNumMaterials(); ++Slot)
		{
			Component->SetMaterial(Slot, HologramMaterial);
		}
		Component->SetCastShadow(false);
	}
	const bool bEntrance = Piece.Layer == ECropoutPieceLayer::Entrance;
	// On the surface the sun falls through the holes. Below ground there is only the light of this actor, see the constructor.
	Component->SetLightingChannels(bEntrance || ViewFloor == GroundFloor, !bEntrance, false);
	if (bEntrance)
	{
		// Like a building, planned or not: villagers walk around it, nothing is built on it.
		Component->SetCollisionProfileName(UCollisionProfile::BlockAllDynamic_ProfileName);
	}
	else
	{
		Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	Component->SetCanEverAffectNavigation(bEntrance);

	const int32 Index = Pools.Add({Component, Piece.Layer, Floor, Piece.bHologram});
	Component->SetVisibility(IsShown(Pools[Index]));
	Component->SetupAttachment(RootComponent);
	Component->RegisterComponent();
	AddInstanceComponent(Component);
	PoolIndices.Add(Key, Index);
	return Index;
}

void ACropoutSegmentActor::Refresh(const FCropoutSegmentNetwork& Network, const int32 Cell, const bool bKnown)
{
	if (Instances.Num() <= Cell)
	{
		Instances.SetNum(Cell + 1);
	}
	for (const FInstance& Old : Instances[Cell])
	{
		UInstancedStaticMeshComponent* Component = Pools[Old.Pool].Component.Get();
		if (Component && Component->IsValidId(Old.Id))
		{
			Component->RemoveInstanceById(Old.Id);
		}
	}
	Instances[Cell].Reset();
	if (!bKnown)
	{
		return;
	}
	TArray<FCropoutSegmentPiece> Pieces;
	CropoutSegmentLayout::GetPieces(Network, Network.GetCell(Cell), Pieces);
	for (const FCropoutSegmentPiece& Piece : Pieces)
	{
		const int32 Pool = FindOrAddPool(Piece, Network.GetCell(Cell).Place.Z);
		if (UInstancedStaticMeshComponent* Component = Pool != INDEX_NONE ? Pools[Pool].Component.Get() : nullptr)
		{
			Instances[Cell].Add({Pool, Component->AddInstanceById(Piece.Transform, /*bWorldSpace*/ true)});
		}
	}
}

void ACropoutSegmentActor::SetSeenThroughHoles(const bool bSeen)
{
	if (bSeen != bSeenThroughHoles)
	{
		bSeenThroughHoles = bSeen;
		UpdatePools();
	}
}

void ACropoutSegmentActor::UpdatePools()
{
	for (const FPool& Pool : Pools)
	{
		if (UInstancedStaticMeshComponent* Component = Pool.Component.Get())
		{
			const bool bEntrance = Pool.Layer == ECropoutPieceLayer::Entrance;
			Component->SetVisibility(IsShown(Pool));
			Component->SetLightingChannels(bEntrance || ViewFloor == GroundFloor, !bEntrance, false);
		}
	}
}

void ACropoutSegmentActor::SetViewFloor(const int32 Floor)
{
	ViewFloor = Floor;
	UpdatePools();
	const bool bBelow = Floor != GroundFloor;
	constexpr double UnderTheFloor = 30.0;
	Backdrop->SetWorldLocation(FVector(0.0, 0.0, Floor * FloorHeight - UnderTheFloor));
	Backdrop->SetVisibility(bBelow);
	Light->SetVisibility(bBelow);
	Picture->bEnabled = bBelow;
}

const FName ACropoutTunnelEntrance::JobTag(TEXT("Dig"));
const FName ACropoutTunnelEntrance::WorkTag(TEXT("DigWork"));

ACropoutTunnelEntrance::ACropoutTunnelEntrance()
{
	PrimaryActorTick.bCanEverTick = false;
	Box = CreateDefaultSubobject<UBoxComponent>(TEXT("Box"));
	RootComponent = Box;
	// The size of the low wall. Villagers find their work places around it.
	constexpr double HalfSize = 175.0;
	constexpr double HalfHeight = 60.0;
	Box->SetBoxExtent(FVector(HalfSize, HalfSize, HalfHeight));
	// The player's cursor looks for actors it overlaps. No trace and nobody who walks is stopped.
	Box->SetCollisionProfileName(UCollisionProfile::NoCollision_ProfileName);
	Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	Box->SetCollisionObjectType(ECC_WorldDynamic);
	Box->SetCollisionResponseToAllChannels(ECR_Overlap);
	Box->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
	Box->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	Box->SetGenerateOverlapEvents(true);
	Box->SetCanEverAffectNavigation(false);
	Tags.Add(JobTag);

	Lantern = CreateDefaultSubobject<UPointLightComponent>(TEXT("Lantern"));
	Lantern->SetupAttachment(RootComponent);
	// In the room below the shaft, and its reach ends just above the ground.
	constexpr double Depth = 230.0;
	constexpr float Reach = 300.f;
	Lantern->SetUsingAbsoluteLocation(false);
	Lantern->SetRelativeLocation(FVector(0.0, 0.0, -Depth));
	Lantern->SetAttenuationRadius(Reach);
	Lantern->SetIntensityUnits(ELightUnits::Candelas);
	Lantern->SetCastShadows(false);
	Lantern->SetLightingChannels(true, true, false); // the pieces and the villagers on the ladder
	Lantern->SetVisibility(false);
}

void ACropoutTunnelEntrance::SetHasWork(const bool bHasWork)
{
	if (bHasWork)
	{
		Tags.AddUnique(WorkTag);
	}
	else
	{
		Tags.Remove(WorkTag);
	}
}

void ACropoutTunnelEntrance::SetLantern(const float Intensity, const FLinearColor& Color)
{
	Lantern->SetIntensity(Intensity);
	Lantern->SetLightColor(Color);
	Lantern->SetVisibility(Intensity > 0.f);
}
