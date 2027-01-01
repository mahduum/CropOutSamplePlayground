#include "Mutants/CropoutUndergroundSubsystem.h"
#include "Components/DynamicMeshComponent.h"
#include "DrawDebugHelpers.h"
#include "DynamicMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Mass/CropoutMassSettings.h"
#include "Mass/CropoutMassTypes.h"
#include "Materials/MaterialInterface.h"
#include "Mutants/CropoutDayNightSubsystem.h"
#include "Mutants/CropoutMutantData.h"
#include "Mutants/CropoutMutantSubsystem.h"
#include "Mutants/CropoutTunnelActor.h"
#include "Segments/CropoutSegmentData.h"
#include "Segments/CropoutSegmentSubsystem.h"

namespace
{
	/** Values of Cropout.DrawTunnels. */
	enum class ECropoutTunnelView : int32
	{
		Hidden,
		/** Lines drawn on top of everything. */
		Lines,
		/** The mesh in the normal picture. The ground still covers it: look from below. */
		Mesh
	};

	TAutoConsoleVariable<int32> CVarDrawTunnels(TEXT("Cropout.DrawTunnels"), static_cast<int32>(ECropoutTunnelView::Hidden),
		TEXT("Debug view of nest and tunnels. 0: hidden, 1: lines on top of everything (red: being dug, grey: planned), 2: the mesh, seen from below."));

	FAutoConsoleCommandWithWorldAndArgs DigCommand(TEXT("Cropout.Dig"), TEXT("Lets the mutants dig towards X Y (cm)."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
		{
			UCropoutUndergroundSubsystem* Underground = UWorld::GetSubsystem<UCropoutUndergroundSubsystem>(World);
			if (Underground && Args.Num() == 2)
			{
				Underground->DigTowards(FVector(FCString::Atod(*Args[0]), FCString::Atod(*Args[1]), 0.0));
			}
		}));

	const TCHAR* ToString(const ECropoutDigResult Result)
	{
		switch (Result)
		{
		case ECropoutDigResult::Started: return TEXT("started");
		case ECropoutDigResult::Waits: return TEXT("waits for the tunnel it will branch off from");
		case ECropoutDigResult::AlreadyThere: return TEXT("already there");
		case ECropoutDigResult::TooManyDigs: return TEXT("already digging at as many places as allowed");
		default: return TEXT("no way");
		}
	}
}

bool UCropoutUndergroundSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UCropoutUndergroundSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UCropoutUndergroundSubsystem, STATGROUP_Tickables);
}

void UCropoutUndergroundSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	Data = UCropoutMutantData::FindFor(InWorld);
}

void UCropoutUndergroundSubsystem::StartNewGame(const FVector TownCenter)
{
	LoadGame(TownCenter, FCropoutMutantRecord());
}

void UCropoutUndergroundSubsystem::LoadGame(const FVector TownCenter, const FCropoutMutantRecord& Record)
{
	if (!Data)
	{
		return;
	}
	if (UCropoutDayNightSubsystem* DayNight = UWorld::GetSubsystem<UCropoutDayNightSubsystem>(GetWorld()))
	{
		if (Record.Hour >= 0.f)
		{
			DayNight->SetHour(Record.Hour);
		}
		else
		{
			DayNight->ResetHour();
		}
	}
	if (!BuildLandMap())
	{
		UE_LOG(LogCropoutMass, Warning, TEXT("No island found: there will be no mutants. Check Island Class in %s."), *Data->GetName());
		return;
	}
	if (const UCropoutSegmentData* SegmentData = Data->Segments.LoadSynchronous())
	{
		Segments = GetWorld()->GetSubsystem<UCropoutSegmentSubsystem>();
		Segments->OnDug.AddUObject(this, &UCropoutUndergroundSubsystem::FollowSegments);
		const bool bHasNest = Record.Segments.Cells.IsValidIndex(Record.Segments.Nest);
		Segments->Begin(*SegmentData, Land, Record.Segments, bHasNest ? TOptional<FVector>() : FindNestPlace(TownCenter, FMath::Rand()),
			Data->Tunnels.DigSpeed / CropoutSegments::CellSize);
	}
	else if (!Network.Load(Record.Tunnels))
	{
		PlaceNest(TownCenter);
	}
	ShowTunnels();
	if (Segments)
	{
		FollowSegments();
	}
	if (UCropoutMutantSubsystem* Mutants = UWorld::GetSubsystem<UCropoutMutantSubsystem>(GetWorld()))
	{
		Mutants->LoadNest(Record.Nest);
	}
}

bool UCropoutUndergroundSubsystem::CanDigMore() const
{
	if (Segments)
	{
		return Segments->GetMutantDigs() < FMath::Max(Data->Tunnels.MaxDigs, 1);
	}
	const FCropoutTunnelRecord& Record = Network.GetRecord();
	return Data && Record.Digs.Num() + Record.Waiting.Num() < FMath::Max(Data->Tunnels.MaxDigs, 1);
}

double UCropoutUndergroundSubsystem::GetFloorDepth(const double ToTheSide) const
{
	const double Radius = Data ? Data->Tunnels.GetRadius() : 0.0;
	return Segments ? CropoutSegments::CorridorHeight * 0.5 : FMath::Sqrt(FMath::Max(FMath::Square(Radius) - FMath::Square(ToTheSide), 0.0));
}

FVector UCropoutUndergroundSubsystem::GetGroundAbove(const FVector& Location) const
{
	const int32 Cell = Land.GetCell(Location);
	return FVector(Location.X, Location.Y, Cell != INDEX_NONE ? Land.GetLocation(Cell).Z : 0.0);
}

void UCropoutUndergroundSubsystem::OpenHole(const int32 Node, const FVector& Location)
{
	Hole = {Node, Location};
	if (TunnelActor.IsValid() && Data)
	{
		TunnelActor->SetHole(Network.GetRecord().Nodes[Node].Location, Location, Data->Tunnels);
	}
}

void UCropoutUndergroundSubsystem::CloseHole()
{
	Hole = FCropoutTunnelHole();
	if (TunnelActor.IsValid())
	{
		TunnelActor->ClearHole();
	}
}

void UCropoutUndergroundSubsystem::SetMarkedForSenses(const bool bMarked)
{
	if (TunnelActor.IsValid())
	{
		TunnelActor->SetMarkedForSenses(bMarked);
	}
}

int32 UCropoutUndergroundSubsystem::GetMeshVersion() const
{
	return TunnelActor.IsValid() ? TunnelActor->GetMeshVersion() : 0;
}

void UCropoutUndergroundSubsystem::CollectTriangles(const FBox& Box, FCropoutTunnelTriangles& Out) const
{
	if (TunnelActor.IsValid())
	{
		TunnelActor->CollectTriangles(Box, Out);
	}
}

FCropoutMutantRecord UCropoutUndergroundSubsystem::GetRecord(const FCropoutMutantRecord& Previous) const
{
	const UCropoutDayNightSubsystem* DayNight = UWorld::GetSubsystem<UCropoutDayNightSubsystem>(GetWorld());
	if (!IsStarted() || !DayNight)
	{
		return Previous;
	}
	FCropoutMutantRecord Record;
	Record.Hour = DayNight->GetHour();
	if (Segments)
	{
		Record.Segments = Segments->GetNetwork().GetRecord(); // the points are made from it again
	}
	else
	{
		Record.Tunnels = Network.GetRecord();
	}
	if (const UCropoutMutantSubsystem* Mutants = UWorld::GetSubsystem<UCropoutMutantSubsystem>(GetWorld()))
	{
		Mutants->SaveNest(Record.Nest);
	}
	return Record;
}

bool UCropoutUndergroundSubsystem::BuildLandMap()
{
	Land = FCropoutLandMap();
	const UClass* IslandClass = Data->IslandClass.LoadSynchronous();
	if (!IslandClass)
	{
		return false;
	}
	TArray<const UDynamicMeshComponent*> Islands;
	FBox Bounds(ForceInit);
	for (TActorIterator<ADynamicMeshActor> It(GetWorld(), const_cast<UClass*>(IslandClass)); It; ++It)
	{
		const UDynamicMeshComponent* Island = It->GetDynamicMeshComponent();
		Islands.Add(Island);
		Island->ProcessMesh([&Bounds, Island](const UE::Geometry::FDynamicMesh3& Mesh)
		{
			if (Mesh.TriangleCount() > 0)
			{
				Bounds += FBox(Mesh.GetBounds()).TransformBy(Island->GetComponentTransform());
			}
		});
	}
	if (!Bounds.IsValid)
	{
		return false;
	}

	// Read from the mesh, not with traces: no collision has to be ready, and trees and buildings cannot get in the way.
	Land.Initialize(FBox2D(FVector2D(Bounds.Min), FVector2D(Bounds.Max)), Data->LandCellSize);
	for (const UDynamicMeshComponent* Island : Islands)
	{
		const FTransform ToWorld = Island->GetComponentTransform();
		Island->ProcessMesh([this, &ToWorld](const UE::Geometry::FDynamicMesh3& Mesh)
		{
			for (const int32 Triangle : Mesh.TriangleIndicesItr())
			{
				FVector3d A, B, C;
				Mesh.GetTriVertices(Triangle, A, B, C);
				Land.AddTriangle(ToWorld.TransformPosition(A), ToWorld.TransformPosition(B), ToWorld.TransformPosition(C));
			}
		});
	}
	Land.Finish(Data->MinLandHeight);
	return true;
}

void UCropoutUndergroundSubsystem::PlaceNest(const FVector& TownCenter)
{
	const int32 Seed = FMath::Rand();
	if (const TOptional<FVector> Place = FindNestPlace(TownCenter, Seed))
	{
		Network.PlaceNest(Place.GetValue() - FVector(0.0, 0.0, Data->Tunnels.NestDepth), Seed);
	}
	else
	{
		UE_LOG(LogCropoutMass, Warning, TEXT("No place for a nest: the town center has no land around it."));
	}
}

void UCropoutUndergroundSubsystem::FollowSegments()
{
	const FCropoutSegmentNetwork& Cells = Segments->GetNetwork();
	TArray<int32> Reachable, Parents;
	Cells.GetReachable(Cells.GetRecord().Nest, Reachable, &Parents);
	// Points are only added: whoever is on the way keeps its numbers.
	TArray<int32, TInlineAllocator<6>> Neighbours;
	for (int32 Index = 0; Index < Reachable.Num(); ++Index)
	{
		const int32 Cell = Reachable[Index];
		if (!CellNodes.Contains(Cell))
		{
			const int32 Parent = Parents[Index] != INDEX_NONE ? CellNodes[Reachable[Parents[Index]]] : INDEX_NONE;
			const FVector Middle(0.0, 0.0, CropoutSegments::CorridorHeight * 0.5);
			CellNodes.Add(Cell, Network.AddPoint(CropoutSegments::GetLocation(Cells.GetCell(Cell).Place) + Middle, Parent));
		}
	}
	for (const int32 Cell : Reachable)
	{
		Cells.GetNeighbours(Cell, Neighbours);
		for (const int32 Neighbour : Neighbours)
		{
			const int32 A = CellNodes[Cell];
			const int32 B = CellNodes[Neighbour];
			if (!Network.GetNeighbours(A).Contains(B))
			{
				Network.Connect(A, B);
			}
		}
	}
	if (ACropoutTunnelActor* Actor = TunnelActor.Get())
	{
		Actor->SetFlat(Cells, CellNodes, Network);
	}
}

TOptional<FVector> UCropoutUndergroundSubsystem::FindNestPlace(const FVector& TownCenter, const int32 Seed) const
{
	const UCropoutSegmentData* SegmentData = Data->Segments.Get();
	// Only where a tunnel can reach the town center. Among all places that are far enough away one is chosen at random.
	const double Margin = Data->Tunnels.ShoreMargin + Data->Tunnels.NestRadius;
	TArray<float> Distances;
	TArray<int32> Places;
	int32 Farthest = INDEX_NONE;
	const int32 TownCell = Land.GetCell(TownCenter);
	Land.GetDistances(TownCell, Data->Tunnels.ShoreMargin, Distances);
	for (int32 Cell = 0; Cell < Land.Num(); ++Cell)
	{
		if (Distances[Cell] < 0.f || !Land.IsInland(Cell, Margin) || (SegmentData && !UCropoutSegmentSubsystem::IsNestDry(*SegmentData, Land, Land.GetLocation(Cell))))
		{
			continue;
		}
		if (FVector::Dist2D(Land.GetLocation(Cell), TownCenter) >= Data->NestMinTownDistance)
		{
			Places.Add(Cell);
		}
		if (Farthest == INDEX_NONE || Distances[Cell] > Distances[Farthest])
		{
			Farthest = Cell;
		}
	}
	const int32 Cell = Places.IsEmpty() ? Farthest : Places[FRandomStream(Seed).RandHelper(Places.Num())];
	return Cell != INDEX_NONE ? Land.GetLocation(Cell) : TOptional<FVector>();
}

void UCropoutUndergroundSubsystem::ShowTunnels()
{
	if (GetDefault<UCropoutMassSettings>()->MutantTunnels != ECropoutTunnelShape::Procedural && !Segments)
	{
		return;
	}
	if (!TunnelActor.IsValid())
	{
		FActorSpawnParameters Parameters;
		Parameters.ObjectFlags |= RF_Transient;
		TunnelActor = GetWorld()->SpawnActor<ACropoutTunnelActor>(Parameters);
	}
	if (ACropoutTunnelActor* Actor = TunnelActor.Get())
	{
		Actor->SetMaterial(Data->TunnelMaterial.LoadSynchronous());
		if (!Segments)
		{
			Actor->Rebuild(Network, Data->Tunnels);
		}
	}
}

bool UCropoutUndergroundSubsystem::DigTowards(const FVector Target)
{
	if (!Data)
	{
		return false;
	}
	if (Segments)
	{
		return Segments->DigTowards(Target);
	}
	const ECropoutDigResult Result = Network.DigTowards(Target, Land, Data->Tunnels);
	UE_LOG(LogCropoutMass, Verbose, TEXT("Digging towards %s: %s."), *Target.ToCompactString(), ToString(Result));
	return Result == ECropoutDigResult::Started || Result == ECropoutDigResult::Waits;
}

void UCropoutUndergroundSubsystem::SkipDigging(const float Seconds)
{
	if (!Data)
	{
		return;
	}
	// Point by point, so that tunnels that start on the way have their time too.
	const float Step = FMath::Max(Data->Tunnels.SegmentLength, 10.f) / FMath::Max(Data->Tunnels.DigSpeed, 1.f);
	for (float Left = Seconds; Left > 0.f && Network.IsDigging(); Left -= Step)
	{
		Dig(FMath::Min(Left, Step));
	}
}

void UCropoutUndergroundSubsystem::Tick(const float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (Network.IsDigging())
	{
		Dig(DeltaTime);
	}
	UpdateDebugView();
}

void UCropoutUndergroundSubsystem::Dig(const float Seconds)
{
	FCropoutDigChanges Changes;
	Network.Advance(Data->Tunnels.DigSpeed * Seconds, Data->Tunnels, Changes);
	if (ACropoutTunnelActor* Actor = TunnelActor.Get())
	{
		for (const FCropoutTunnelDig& Finished : Changes.Finished)
		{
			Actor->AddFinished(Network, Finished, Data->Tunnels);
		}
		if (Changes.bGrown)
		{
			Actor->UpdateGrowing(Network, Data->Tunnels);
		}
	}
	// It ran into another tunnel. From there on the way may be shorter from somewhere else.
	for (const FVector& Target : Changes.UnreachedTargets)
	{
		DigTowards(Target);
	}
	if (Changes.bGrown || !Changes.Finished.IsEmpty())
	{
		Network.StartWaiting(Land, Data->Tunnels);
	}
}

int32 UCropoutUndergroundSubsystem::GetTunnelTriangleCount() const
{
	return TunnelActor.IsValid() ? TunnelActor->GetTriangleCount() : 0;
}

void UCropoutUndergroundSubsystem::UpdateDebugView()
{
	const ECropoutTunnelView View = static_cast<ECropoutTunnelView>(CVarDrawTunnels.GetValueOnGameThread());
	const bool bShowMesh = View == ECropoutTunnelView::Mesh;
	if (bShowMesh != bMeshShownForDebug && TunnelActor.IsValid())
	{
		TunnelActor->SetShownInMainPass(bShowMesh);
		bMeshShownForDebug = bShowMesh;
	}
	if (View != ECropoutTunnelView::Lines || !Network.HasNest())
	{
		return;
	}

	constexpr float Thickness = 40.f;
	constexpr int32 NestSegments = 16;
	constexpr float OneFrame = -1.f;
	const auto DrawLine = [World = GetWorld()](const FVector& From, const FVector& To, const FColor& Color)
	{
		DrawDebugLine(World, From, To, Color, /*bPersistentLines*/ false, OneFrame, SDPG_Foreground, Thickness);
	};
	const FCropoutTunnelRecord& Record = Network.GetRecord();
	DrawDebugSphere(GetWorld(), Record.Nodes[0].Location, Data->Tunnels.NestRadius, NestSegments, FColor::Purple, false, OneFrame, SDPG_Foreground, Thickness);
	for (int32 Node = 1; Node < Record.Nodes.Num(); ++Node)
	{
		DrawLine(Record.Nodes[Node].Location, Record.Nodes[Record.Nodes[Node].Parent].Location, FColor::Orange);
	}
	for (const FCropoutTunnelLink& Link : Record.Links)
	{
		DrawLine(Record.Nodes[Link.From].Location, Record.Nodes[Link.To].Location, FColor::Yellow);
	}
	for (const FCropoutTunnelDig& CurrentDig : Record.Digs)
	{
		const FVector End = Record.Nodes[CurrentDig.EndNode].Location;
		const FVector Tip = End + (CurrentDig.Path[0] - End).GetClampedToMaxSize(CurrentDig.Progress);
		DrawLine(End, Tip, FColor::Red);
		FVector Before = Tip;
		for (const FVector& Point : CurrentDig.Path)
		{
			DrawLine(Before, Point, FColor::Silver);
			Before = Point;
		}
	}
}
