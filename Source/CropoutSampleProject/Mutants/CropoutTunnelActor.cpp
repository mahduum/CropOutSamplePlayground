#include "Mutants/CropoutTunnelActor.h"
#include "Components/DynamicMeshComponent.h"
#include "GeometryScript/MeshBasicEditFunctions.h"
#include "GeometryScript/MeshPrimitiveFunctions.h"
#include "Mass/CropoutMassTypes.h"
#include "Materials/MaterialInterface.h"
#include "Mutants/CropoutSenses.h"
#include "Mutants/CropoutTunnelField.h"
#include "Mutants/CropoutTunnelNetwork.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "Segments/CropoutSegmentNetwork.h"
#include "UDynamicMesh.h"

namespace
{
	/** Joints are a little wider than the tunnels, so that they close the gap at a sharp bend. */
	constexpr float JointScale = 1.1f;
	constexpr int32 MinRadialSteps = 6;
	constexpr int32 MaxRadialSteps = 24;
	constexpr float CentimetersPerMeter = 100.f;

	/** Also limited in the data asset, but values from code or Blueprints do not pass that limit. */
	int32 GetRadialSteps(const FCropoutTunnelSettings& Settings)
	{
		return FMath::Clamp(Settings.RadialSteps, MinRadialSteps, MaxRadialSteps);
	}

	/** Only the inside: whoever walks in a tunnel is then nearer to the camera than the wall kept in custom depth. */
	FGeometryScriptPrimitiveOptions GetInsideOut()
	{
		FGeometryScriptPrimitiveOptions Options;
		Options.bFlipOrientation = true;
		return Options;
	}

	void AppendSphere(UDynamicMesh* Mesh, const FVector& Center, const float Radius, const int32 Steps)
	{
		UGeometryScriptLibrary_MeshPrimitiveFunctions::AppendSphereLatLong(Mesh, GetInsideOut(), FTransform(Center), Radius, Steps, Steps);
	}

	UDynamicMeshComponent* CreateMeshComponent(AActor& Owner, const FName Name)
	{
		UDynamicMeshComponent* Component = Owner.CreateDefaultSubobject<UDynamicMeshComponent>(Name);
		Component->SetMobility(EComponentMobility::Movable);
		Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Component->SetGenerateOverlapEvents(false);
		Component->SetCanEverAffectNavigation(false);
		Component->SetCastShadow(false);
		Component->bRenderInMainPass = false;
		Component->bRenderInDepthPass = false;
		Component->bVisibleInRayTracing = false;
		Component->bAffectDistanceFieldLighting = false;
		Component->bAffectDynamicIndirectLighting = false;
		Component->bReceivesDecals = false;
		return Component;
	}
}

ACropoutTunnelActor::ACropoutTunnelActor()
{
	PrimaryActorTick.bCanEverTick = false;
	Finished = CreateMeshComponent(*this, TEXT("Finished"));
	RootComponent = Finished;
	Growing = CreateMeshComponent(*this, TEXT("Growing"));
	Growing->SetupAttachment(Finished);
	Hole = CreateMeshComponent(*this, TEXT("Hole"));
	Hole->SetupAttachment(Finished);
}

void ACropoutTunnelActor::SetMaterial(UMaterialInterface* Material)
{
	Finished->SetMaterial(0, Material);
	Growing->SetMaterial(0, Material);
	Hole->SetMaterial(0, Material);
}

UDynamicMesh* ACropoutTunnelActor::ResetScratch()
{
	if (!Scratch)
	{
		Scratch = NewObject<UDynamicMesh>(this);
	}
	Scratch->Reset();
	++MeshVersion; // everything that changes the mesh starts here
	return Scratch;
}

void ACropoutTunnelActor::Rebuild(const FCropoutTunnelNetwork& Network, const FCropoutTunnelSettings& Settings)
{
	UDynamicMesh* Mesh = ResetScratch();
	if (Network.HasNest())
	{
		AppendSphere(Mesh, Network.GetRecord().Nodes[0].Location, Settings.NestRadius, GetRadialSteps(Settings));
	}
	TArray<TArray<int32>> Runs;
	Network.GetFinishedRuns(Runs);
	for (const TArray<int32>& Run : Runs)
	{
		AppendRun(Mesh, Network, Run, Settings);
	}
	for (const FCropoutTunnelLink& Link : Network.GetRecord().Links)
	{
		AppendRun(Mesh, Network, {Link.From, Link.To}, Settings);
	}
	Mesh->ProcessMesh([this](const UE::Geometry::FDynamicMesh3& Source) { Finished->SetMesh(UE::Geometry::FDynamicMesh3(Source)); });
	UpdateGrowing(Network, Settings);
}

void ACropoutTunnelActor::SetFlat(const FCropoutSegmentNetwork& Segments, const TMap<int32, int32>& CellNodes, const FCropoutTunnelNetwork& Network)
{
	using namespace CropoutSegments;
	UE::Geometry::FDynamicMesh3 Mesh;
	Mesh.EnableAttributes();
	UE::Geometry::FDynamicMeshUVOverlay* UVs = Mesh.Attributes()->PrimaryUV();
	UE::Geometry::FDynamicMeshNormalOverlay* Normals = Mesh.Attributes()->PrimaryNormals();
	// Seen from the inside only, like the tubes. U and V: two directions in the plane of the square, their cross product is its normal.
	const auto AddSquare = [&](const FVector& Center, const FVector& U, const FVector& V, const float Distance)
	{
		const FVector Normal = FVector::CrossProduct(U, V).GetSafeNormal();
		const FVector Corners[] = {Center - U - V, Center + U - V, Center + U + V, Center - U + V};
		const FVector2f Texture[] = {FVector2f(0.f, 0.f), FVector2f(1.f, 0.f), FVector2f(1.f, 1.f), FVector2f(0.f, 1.f)};
		int32 Vertices[4], UVIds[4], NormalIds[4];
		for (int32 Index = 0; Index < 4; ++Index)
		{
			Vertices[Index] = Mesh.AppendVertex(Corners[Index]);
			UVIds[Index] = UVs->AppendElement(FVector2f(Texture[Index].X, Distance / CentimetersPerMeter + Texture[Index].Y * 2.f));
			NormalIds[Index] = Normals->AppendElement(FVector3f(Normal));
		}
		for (const UE::Geometry::FIndex3i& Order : {UE::Geometry::FIndex3i(0, 1, 2), UE::Geometry::FIndex3i(0, 2, 3)})
		{
			// The winding decides which side is drawn.
			const FVector3d Facing = UE::Geometry::VectorUtil::Normal(FVector3d(Corners[Order.A]), FVector3d(Corners[Order.B]), FVector3d(Corners[Order.C]));
			const UE::Geometry::FIndex3i Wound = Facing.Dot(Normal) > 0.0 ? Order : UE::Geometry::FIndex3i(Order.A, Order.C, Order.B);
			const int32 Triangle = Mesh.AppendTriangle(Vertices[Wound.A], Vertices[Wound.B], Vertices[Wound.C]);
			UVs->SetTriangle(Triangle, UE::Geometry::FIndex3i(UVIds[Wound.A], UVIds[Wound.B], UVIds[Wound.C]));
			Normals->SetTriangle(Triangle, UE::Geometry::FIndex3i(NormalIds[Wound.A], NormalIds[Wound.B], NormalIds[Wound.C]));
		}
	};
	constexpr double Half = CellSize * 0.5;
	constexpr double HalfHeight = CorridorHeight * 0.5;
	const FVector Up(0.0, 0.0, HalfHeight);
	for (const TPair<int32, int32>& CellNode : CellNodes)
	{
		const FCropoutSegmentCell& Cell = Segments.GetCell(CellNode.Key);
		const float Distance = Network.GetRecord().Nodes[CellNode.Value].Distance;
		const FVector Middle = GetLocation(Cell.Place) + Up;
		if (!Segments.FindShaftBelow(Cell.Place))
		{
			AddSquare(Middle - Up, FVector(Half, 0.0, 0.0), FVector(0.0, Half, 0.0), Distance);
		}
		const bool bShaft = Segments.CanClimbUp(Cell);
		if (!bShaft)
		{
			AddSquare(Middle + Up, FVector(0.0, Half, 0.0), FVector(Half, 0.0, 0.0), Distance);
		}
		for (int32 Side = 0; Side < NumSides; ++Side)
		{
			const ECropoutSide Wall = static_cast<ECropoutSide>(Side);
			const FVector Outwards(GetStep(Wall));
			const FVector Along = FVector::CrossProduct(Up.GetSafeNormal(), Outwards);
			if (!Segments.IsPassable(Cell, Wall))
			{
				AddSquare(Middle + Outwards * Half, Up, Along * Half, Distance);
			}
			if (bShaft)
			{
				AddSquare(Middle + Outwards * Half + FVector(0.0, 0.0, CorridorHeight), Up, Along * Half, Distance);
			}
		}
	}
	++MeshVersion;
	Finished->SetMesh(MoveTemp(Mesh));
}

void ACropoutTunnelActor::UpdateGrowing(const FCropoutTunnelNetwork& Network, const FCropoutTunnelSettings& Settings)
{
	UDynamicMesh* Mesh = ResetScratch();
	TArray<int32> Nodes;
	for (const FCropoutTunnelDig& Dig : Network.GetRecord().Digs)
	{
		Network.GetDugPoints(Dig, Nodes);
		AppendRun(Mesh, Network, Nodes, Settings);
	}
	Mesh->ProcessMesh([this](const UE::Geometry::FDynamicMesh3& Source) { Growing->SetMesh(UE::Geometry::FDynamicMesh3(Source)); });
}

void ACropoutTunnelActor::AddFinished(const FCropoutTunnelNetwork& Network, const FCropoutTunnelDig& Dig, const FCropoutTunnelSettings& Settings)
{
	UDynamicMesh* Mesh = ResetScratch();
	TArray<int32> Nodes;
	Network.GetDugPoints(Dig, Nodes);
	AppendRun(Mesh, Network, Nodes, Settings);
	for (const FCropoutTunnelLink& Link : Network.GetRecord().Links)
	{
		if (Link.From == Dig.EndNode)
		{
			AppendRun(Mesh, Network, {Link.From, Link.To}, Settings);
		}
	}
	UGeometryScriptLibrary_MeshBasicEditFunctions::AppendMesh(Finished->GetDynamicMesh(), Mesh, FTransform::Identity);
}

void ACropoutTunnelActor::AppendRun(UDynamicMesh* Mesh, const FCropoutTunnelNetwork& Network, const TConstArrayView<int32> Nodes, const FCropoutTunnelSettings& Settings) const
{
	if (Nodes.IsEmpty())
	{
		return;
	}
	TArray<FVector> Points;
	for (const int32 Node : Nodes)
	{
		Points.Add(Network.GetRecord().Nodes[Node].Location);
	}
	AppendTube(Mesh, Points, Network.GetRecord().Nodes[Nodes[0]].Distance, Settings);
}

void ACropoutTunnelActor::SetHole(const FVector& From, const FVector& To, const FCropoutTunnelSettings& Settings)
{
	UDynamicMesh* Mesh = ResetScratch();
	AppendTube(Mesh, {From, To}, 0.f, Settings);
	Mesh->ProcessMesh([this](const UE::Geometry::FDynamicMesh3& Source) { Hole->SetMesh(UE::Geometry::FDynamicMesh3(Source)); });
}

void ACropoutTunnelActor::ClearHole()
{
	Hole->SetMesh(UE::Geometry::FDynamicMesh3());
	++MeshVersion;
}

void ACropoutTunnelActor::SetMarkedForSenses(const bool bMarked)
{
	for (UDynamicMeshComponent* Component : {Finished.Get(), Growing.Get(), Hole.Get()})
	{
		CropoutSenses::Mark(*Component, ECropoutSenseLayer::Tunnel);
		Component->SetRenderCustomDepth(bMarked);
	}
}

void ACropoutTunnelActor::AppendTube(UDynamicMesh* Mesh, const TConstArrayView<FVector> Points, float Distance, const FCropoutTunnelSettings& Settings)
{
	if (Points.Num() < 2)
	{
		return; // nothing dug yet
	}
	const int32 Steps = GetRadialSteps(Settings);

	// The first point is repeated at the end, so that the texture has a seam instead of being squeezed into the last side.
	TArray<FVector2D> Circle;
	for (int32 Step = 0; Step <= Steps; ++Step)
	{
		const double Angle = UE_DOUBLE_TWO_PI * (Step % Steps) / Steps;
		Circle.Add(FVector2D(FMath::Cos(Angle), FMath::Sin(Angle)) * Settings.GetRadius());
	}

	// X along the tunnel. The up direction is carried on from point to point: choosing it anew each time would twist the tube.
	TArray<FTransform> Path;
	TArray<float> Distances;
	// Straight up there is no up direction to begin with.
	const bool bSteep = FMath::Abs((Points[1] - Points[0]).GetSafeNormal().Z) > 0.9;
	FVector Up = bSteep ? FVector::ForwardVector : FVector::UpVector;
	for (int32 Index = 0; Index < Points.Num(); ++Index)
	{
		const FVector& Location = Points[Index];
		const FVector& Before = Points[FMath::Max(Index - 1, 0)];
		const FVector& After = Points[FMath::Min(Index + 1, Points.Num() - 1)];
		const FQuat Rotation = FRotationMatrix::MakeFromXZ(After - Before, Up).ToQuat();
		Up = Rotation.GetUpVector();
		Distance += static_cast<float>(FVector::Dist(Before, Location));
		Path.Add(FTransform(Rotation, Location));
		Distances.Add(Distance / CentimetersPerMeter);
	}

	UGeometryScriptDebug* Debug = NewObject<UGeometryScriptDebug>(GetTransientPackage());
	UGeometryScriptLibrary_MeshPrimitiveFunctions::AppendSweepPolyline(Mesh, GetInsideOut(), FTransform::Identity, Circle, Path,
		TArray<float>(), Distances, /*bLoop*/ false, /*StartScale*/ 1.f, /*EndScale*/ 1.f, /*RotationAngleDeg*/ 0.f, /*MiterLimit*/ 1.f, Debug);
	for (const FGeometryScriptDebugMessage& Message : Debug->Messages)
	{
		UE_LOG(LogCropoutMass, Warning, TEXT("Tunnel mesh: %s"), *Message.Message.ToString());
	}
	AppendSphere(Mesh, Path[0].GetLocation(), Settings.GetRadius() * JointScale, Steps);
	AppendSphere(Mesh, Path.Last().GetLocation(), Settings.GetRadius() * JointScale, Steps);
}

void ACropoutTunnelActor::SetShownInMainPass(const bool bShown)
{
	for (UDynamicMeshComponent* Component : {Finished.Get(), Growing.Get()})
	{
		Component->SetRenderInMainPass(bShown);
		Component->SetRenderInDepthPass(bShown);
	}
}

void ACropoutTunnelActor::CollectTriangles(const FBox& Box, FCropoutTunnelTriangles& Out) const
{
	for (const UDynamicMeshComponent* Component : {Finished.Get(), Growing.Get(), Hole.Get()})
	{
		const FTransform& ToWorld = Component->GetComponentTransform();
		Component->ProcessMesh([&Box, &Out, &ToWorld](const UE::Geometry::FDynamicMesh3& Mesh)
		{
			for (const int32 Triangle : Mesh.TriangleIndicesItr())
			{
				FVector A, B, C;
				Mesh.GetTriVertices(Triangle, A, B, C);
				FBox Bounds(ForceInit);
				Bounds += A = ToWorld.TransformPosition(A);
				Bounds += B = ToWorld.TransformPosition(B);
				Bounds += C = ToWorld.TransformPosition(C);
				if (Bounds.Intersect(Box))
				{
					Out.Corners.Append({A, B, C});
				}
			}
		});
	}
}

int32 ACropoutTunnelActor::GetTriangleCount() const
{
	int32 Count = 0;
	for (const UDynamicMeshComponent* Component : {Finished.Get(), Growing.Get()})
	{
		Component->ProcessMesh([&Count](const UE::Geometry::FDynamicMesh3& Mesh) { Count += Mesh.TriangleCount(); });
	}
	return Count;
}
