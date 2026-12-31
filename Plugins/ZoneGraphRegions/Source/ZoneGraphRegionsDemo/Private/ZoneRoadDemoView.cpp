#include "ZoneRoadDemoView.h"
#include "Components/DynamicMeshComponent.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "Engine/World.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "UObject/ConstructorHelpers.h"
#include "ZoneGraphData.h"
#include "ZoneGraphRegionSubsystem.h"
#include "ZoneGraphSettings.h"
#include "ZoneGraphSubsystem.h"
#include "ZoneRoadTool.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(ZoneRoadDemoView)

namespace UE::ZoneGraphRegions::Demo
{
using UE::Geometry::FDynamicMesh3;
using UE::Geometry::FIndex3i;

static FDynamicMesh3 MakeMesh()
{
	FDynamicMesh3 Mesh;
	Mesh.EnableAttributes();
	return Mesh;
}

static int32 AddVertex(FDynamicMesh3& Mesh, const FVector& Position, const FVector& Up)
{
	Mesh.Attributes()->PrimaryNormals()->AppendElement(FVector3f(Up));
	return Mesh.AppendVertex(Position);
}

static void AddTriangle(FDynamicMesh3& Mesh, const int32 A, const int32 B, const int32 C)
{
	// Every vertex has one normal with the same index
	const int32 Triangle = Mesh.AppendTriangle(A, B, C);
	if (Triangle >= 0)
	{
		Mesh.Attributes()->PrimaryNormals()->SetTriangle(Triangle, FIndex3i(A, B, C));
	}
}

static void AddStrip(FDynamicMesh3& Mesh, TConstArrayView<FVector> Points, TConstArrayView<FVector> Ups, const double Width, const double Height)
{
	int32 LastLeft = INDEX_NONE;
	int32 LastRight = INDEX_NONE;
	for (int32 Index = 0; Index < Points.Num(); ++Index)
	{
		const FVector Forward = (Points[FMath::Min(Index + 1, Points.Num() - 1)] - Points[FMath::Max(Index - 1, 0)]).GetSafeNormal();
		const FVector Side = FVector::CrossProduct(Ups[Index], Forward).GetSafeNormal() * (Width * 0.5);
		const FVector Center = Points[Index] + Ups[Index] * Height;
		const int32 Left = AddVertex(Mesh, Center - Side, Ups[Index]);
		const int32 Right = AddVertex(Mesh, Center + Side, Ups[Index]);
		if (Index > 0)
		{
			AddTriangle(Mesh, LastLeft, Right, Left);
			AddTriangle(Mesh, LastLeft, LastRight, Right);
		}
		LastLeft = Left;
		LastRight = Right;
	}
}

static void AddArrows(FDynamicMesh3& Mesh, TConstArrayView<FVector> Points, TConstArrayView<FVector> Ups, const double Width, const double Height, const double Distance)
{
	double Next = Distance * 0.5;
	double Passed = 0.0;
	for (int32 Index = 0; Index + 1 < Points.Num(); ++Index)
	{
		const double Length = FVector::Dist(Points[Index], Points[Index + 1]);
		const FVector Forward = (Points[Index + 1] - Points[Index]).GetSafeNormal();
		const FVector Side = FVector::CrossProduct(Ups[Index], Forward).GetSafeNormal() * (Width * 0.2);
		for (; Next < Passed + Length; Next += Distance)
		{
			const FVector Center = Points[Index] + Forward * (Next - Passed) + Ups[Index] * Height;
			const int32 Left = AddVertex(Mesh, Center - Side, Ups[Index]);
			const int32 Right = AddVertex(Mesh, Center + Side, Ups[Index]);
			const int32 Tip = AddVertex(Mesh, Center + Forward * (Width * 0.5), Ups[Index]);
			AddTriangle(Mesh, Left, Right, Tip);
		}
		Passed += Length;
	}
}
}

AZoneRoadDemoView::AZoneRoadDemoView()
{
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> DefaultMaterial(TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	Material = DefaultMaterial.Object;
	Colors = {
		{EZoneRoadDemoLayer::LevelRoads, FLinearColor(0.10f, 0.16f, 0.30f)},
		{EZoneRoadDemoLayer::PlayerRoads, FLinearColor(0.09f, 0.09f, 0.09f)},
		{EZoneRoadDemoLayer::Junctions, FLinearColor(0.22f, 0.20f, 0.16f)},
		{EZoneRoadDemoLayer::Arrows, FLinearColor(0.75f, 0.75f, 0.75f)},
		{EZoneRoadDemoLayer::NewRoad, FLinearColor(0.05f, 0.65f, 0.15f)},
		{EZoneRoadDemoLayer::Problem, FLinearColor(0.75f, 0.05f, 0.04f)},
		{EZoneRoadDemoLayer::Removed, FLinearColor(0.90f, 0.30f, 0.02f)},
		{EZoneRoadDemoLayer::NewArrows, FLinearColor(0.95f, 0.95f, 0.95f)},
	};
}

void AZoneRoadDemoView::BeginPlay()
{
	Super::BeginPlay();
	for (const TPair<EZoneRoadDemoLayer, FLinearColor>& Color : Colors)
	{
		UDynamicMeshComponent* Layer = NewObject<UDynamicMeshComponent>(this);
		Layer->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Layer->SetCastShadow(false);
		Layer->SetupAttachment(RootComponent);
		Layer->SetUsingAbsoluteLocation(true); // lanes are in world space
		Layer->SetUsingAbsoluteRotation(true);
		Layer->SetUsingAbsoluteScale(true);
		Layer->RegisterComponent();
		LayerMeshes.Add(Color.Key, Layer);
		if (Material)
		{
			UMaterialInstanceDynamic* Instance = UMaterialInstanceDynamic::Create(Material, Layer);
			Instance->SetVectorParameterValue(ColorParameter, Color.Value);
			Layer->SetMaterial(0, Instance);
		}
	}
	if (UZoneGraphRegionSubsystem* Roads = GetWorld()->GetSubsystem<UZoneGraphRegionSubsystem>())
	{
		Roads->OnRegionsChanged.AddUniqueDynamic(this, &AZoneRoadDemoView::ShowRoads);
	}
	ShowRoads();
}

void AZoneRoadDemoView::ShowRoads()
{
	using namespace UE::ZoneGraphRegions::Demo;
	const UZoneGraphSubsystem* ZoneGraph = GetWorld()->GetSubsystem<UZoneGraphSubsystem>();
	const UZoneGraphRegionSubsystem* Roads = GetWorld()->GetSubsystem<UZoneGraphRegionSubsystem>();
	if (!ZoneGraph || !Roads)
	{
		return;
	}
	TMap<EZoneRoadDemoLayer, FDynamicMesh3> Meshes;
	for (const EZoneRoadDemoLayer Layer : {EZoneRoadDemoLayer::LevelRoads, EZoneRoadDemoLayer::PlayerRoads, EZoneRoadDemoLayer::Junctions, EZoneRoadDemoLayer::Arrows})
	{
		Meshes.Add(Layer, MakeMesh());
	}
	for (const FRegisteredZoneGraphData& Registered : ZoneGraph->GetRegisteredZoneGraphData())
	{
		if (!Registered.bInUse || !Registered.ZoneGraphData)
		{
			continue;
		}
		const FZoneGraphStorage& Storage = Registered.ZoneGraphData->GetStorage();
		for (int32 Index = 0; Index < Storage.Lanes.Num(); ++Index)
		{
			const FZoneGraphLaneHandle Handle(Index, Storage.DataHandle);
			if (Roads->FindPortal(Handle))
			{
				continue;
			}
			const FZoneLaneKey Key = Roads->GetLaneKey(Handle);
			const FZoneRoad* Road = Roads->GetNetwork().FindRoad(Key.Road);
			const EZoneRoadDemoLayer Layer = Road && Road->Type == EZoneRoadType::Junction ? EZoneRoadDemoLayer::Junctions
				: Roads->IsLevelRoad(Key.Road) ? EZoneRoadDemoLayer::LevelRoads : EZoneRoadDemoLayer::PlayerRoads;
			const FZoneLaneData& Lane = Storage.Lanes[Index];
			const TConstArrayView<FVector> Points(&Storage.LanePoints[Lane.PointsBegin], Lane.PointsEnd - Lane.PointsBegin);
			const TConstArrayView<FVector> Ups(&Storage.LaneUpVectors[Lane.PointsBegin], Lane.PointsEnd - Lane.PointsBegin);

			// The lanes of a junction cross each other: a little lower than the roads, one above the other
			const double Height = Layer == EZoneRoadDemoLayer::Junctions ? 4.0 + (Index % 16) * 0.3 : 10.0;
			AddStrip(Meshes[Layer], Points, Ups, Lane.Width - Gap, Height);
			if (Layer != EZoneRoadDemoLayer::Junctions)
			{
				AddArrows(Meshes[EZoneRoadDemoLayer::Arrows], Points, Ups, Lane.Width, 14.0, ArrowDistance);
			}
		}
	}
	for (TPair<EZoneRoadDemoLayer, FDynamicMesh3>& Mesh : Meshes)
	{
		if (UDynamicMeshComponent* Layer = LayerMeshes.FindRef(Mesh.Key))
		{
			Layer->SetMesh(MoveTemp(Mesh.Value));
		}
	}
}

void AZoneRoadDemoView::ShowTool(const UZoneRoadTool& Tool)
{
	using namespace UE::ZoneGraphRegions::Demo;
	const bool bRemove = Tool.GetMode() == EZoneRoadToolMode::Remove;
	const EZoneRoadDemoLayer Shown = bRemove ? EZoneRoadDemoLayer::Removed : Tool.Plan.IsPossible() ? EZoneRoadDemoLayer::NewRoad : EZoneRoadDemoLayer::Problem;
	FDynamicMesh3 Mesh = MakeMesh();
	FDynamicMesh3 Arrows = MakeMesh();
	for (const FZoneRoadPreviewLane& Lane : Tool.Plan.Preview)
	{
		if (Lane.bHighlight)
		{
			AddStrip(Mesh, Lane.Points, Lane.Ups, Lane.Width - Gap, 20.0);
			if (!bRemove && !Tool.Plan.Junctions.Contains(Lane.Road))
			{
				AddArrows(Arrows, Lane.Points, Lane.Ups, Lane.Width, 24.0, ArrowDistance);
			}
		}
	}
	if (!bRemove && Tool.Plan.Preview.IsEmpty() && Tool.Drawing.Points.Num() > 1)
	{
		// No lanes for what cannot be built, so only the road as it was drawn
		const FZoneLaneProfile* Profile = GetDefault<UZoneGraphSettings>()->GetLaneProfileByRef(Tool.Profile);
		FZoneLaneProfile Chosen;
		if (Tool.bPlayerChoosesLanes && Profile)
		{
			Chosen = Tool.Lanes.MakeProfile(*Profile);
			Profile = &Chosen;
		}
		TArray<FVector> Points;
		constexpr int32 Steps = 16;
		for (int32 Index = 0; Index + 1 < Tool.Drawing.Points.Num(); ++Index)
		{
			const FZoneRoadPoint& From = Tool.Drawing.Points[Index];
			const FZoneRoadPoint& To = Tool.Drawing.Points[Index + 1];
			for (int32 Step = Index > 0 ? 1 : 0; Step <= Steps; ++Step)
			{
				Points.Add(FMath::CubicInterp(From.Position, From.OutControl * 3.0, To.Position, -To.InControl * 3.0, static_cast<double>(Step) / Steps));
			}
		}
		TArray<FVector> Ups;
		Ups.Init(FVector::UpVector, Points.Num());
		AddStrip(Mesh, Points, Ups, Profile ? Profile->GetLanesTotalWidth() : 100.0, 20.0);
	}
	for (const EZoneRoadDemoLayer Layer : {EZoneRoadDemoLayer::NewRoad, EZoneRoadDemoLayer::Problem, EZoneRoadDemoLayer::Removed})
	{
		if (UDynamicMeshComponent* Component = LayerMeshes.FindRef(Layer))
		{
			Component->SetMesh(Layer == Shown ? MoveTemp(Mesh) : MakeMesh());
		}
	}
	if (UDynamicMeshComponent* Component = LayerMeshes.FindRef(EZoneRoadDemoLayer::NewArrows))
	{
		Component->SetMesh(MoveTemp(Arrows));
	}
}
