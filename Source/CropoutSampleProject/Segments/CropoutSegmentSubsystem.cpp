#include "Segments/CropoutSegmentSubsystem.h"
#include "Engine/Canvas.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Mass/CropoutMassTypes.h"
#include "Mass/CropoutVillagerSubsystem.h"
#include "Mass/CropoutWorldSubsystem.h"
#include "EngineUtils.h"
#include "FoliageInstancedStaticMeshComponent.h"
#include "InstancedFoliageActor.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "MassEntityManager.h"
#include "MassEntitySubsystem.h"
#include "MassLODFragments.h"
#include "NavigationSystem.h"
#include "Segments/CropoutSegmentActor.h"
#include "Segments/CropoutSegmentData.h"
#include "Segments/CropoutSegmentVillagers.h"

using namespace CropoutSegments;

namespace
{
	/** Half size of the square around an entrance on which villagers walk. Its wall ends at 1.8 m. */
	constexpr double EntranceRing = 225.0;
	/** Cells a search for a way of the mutants looks at. */
	constexpr int32 MaxSearch = 20000;


	FVector GetDirection(const ECropoutSide Side) { return FVector(GetStep(Side)); }

	FAutoConsoleCommandWithWorldAndArgs DigTunnelsCommand(TEXT("Cropout.DigTunnels"), TEXT("Finishes every planned piece of the tunnels."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* World)
		{
			if (UCropoutSegmentSubsystem* Segments = UWorld::GetSubsystem<UCropoutSegmentSubsystem>(World))
			{
				Segments->DigEverything(ECropoutDigger::Villagers);
				Segments->DigEverything(ECropoutDigger::Mutants);
			}
		}));
}

bool UCropoutSegmentSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UCropoutSegmentSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UCropoutSegmentSubsystem, STATGROUP_Tickables);
}

FMassEntityManager* UCropoutSegmentSubsystem::GetEntityManager() const
{
	UMassEntitySubsystem* EntitySubsystem = UWorld::GetSubsystem<UMassEntitySubsystem>(GetWorld());
	return EntitySubsystem ? &EntitySubsystem->GetMutableEntityManager() : nullptr;
}

void UCropoutSegmentSubsystem::Begin(const UCropoutSegmentData& InData, const FCropoutLandMap& InLand, const FCropoutSegmentRecord& Record, const TOptional<FVector>& NestPlace, const float InMutantPiecesPerSecond)
{
	Data = &InData;
	MutantPiecesPerSecond = InMutantPiecesPerSecond;
	Land = InLand;
	if (!Network.Load(Record))
	{
		UE_LOG(LogCropoutMass, Warning, TEXT("The saved tunnels are damaged: the game starts without them."));
	}
	if (Network.GetRecord().Nest == INDEX_NONE && NestPlace.IsSet())
	{
		const FIntVector Center = GetPlace(NestPlace.GetValue(), -Data->NestFloor);
		if (!Network.Find(Center))
		{
			Network.AddNest(Center, Data->NestCells);
		}
	}
	FActorSpawnParameters Parameters;
	Parameters.ObjectFlags |= RF_Transient;
	ACropoutSegmentActor* NewActor = GetWorld()->SpawnActor<ACropoutSegmentActor>(Parameters);
	Actor = NewActor;
	if (NewActor)
	{
		NewActor->SetData(*Data);
	}
	HoleTarget = Data->HoleTarget.LoadSynchronous();
	Known.Reset();
	Cleared.Reset();
	UpdateAll();
}

// ---------------------------------------------------------------------------------------------------------------------
// Ground
// ---------------------------------------------------------------------------------------------------------------------

bool UCropoutSegmentSubsystem::IsFlooded(const UCropoutSegmentData& InData, const FCropoutLandMap& InLand, const FIntVector& Place)
{
	const FVector Center = GetLocation(Place);
	const double Top = Center.Z + CorridorHeight;
	const double Reach = CellSize * 0.5 + InData.FloodMargin;
	for (const double X : {-Reach, 0.0, Reach})
	{
		for (const double Y : {-Reach, 0.0, Reach})
		{
			const FVector Sample = Center + FVector(X, Y, 0.0);
			const int32 Cell = InLand.GetCell(Sample);
			if (Cell != INDEX_NONE && InLand.IsLand(Cell))
			{
				continue;
			}
			const double Bottom = InLand.GetHeight(Cell).Get(InData.SeaFloor);
			if (Top > Bottom - InData.FloodMargin)
			{
				return true;
			}
		}
	}
	return false;
}

bool UCropoutSegmentSubsystem::IsNestDry(const UCropoutSegmentData& InData, const FCropoutLandMap& InLand, const FVector& Location)
{
	const FIntVector Center = GetPlace(Location, -InData.NestFloor);
	const int32 Reach = InData.NestCells / 2;
	for (const int32 X : {-Reach, 0, Reach})
	{
		for (const int32 Y : {-Reach, 0, Reach})
		{
			if (IsFlooded(InData, InLand, Center + FIntVector(X, Y, 0)))
			{
				return false;
			}
		}
	}
	return true;
}

bool UCropoutSegmentSubsystem::IsFreeForEntrance(const FIntVector& Place) const
{
	const FVector Center = GetLocation(Place);
	constexpr int32 CellsBetweenEntrances = 3;
	for (const FCropoutSegmentCell& Cell : Network.GetRecord().Cells)
	{
		if (Cell.IsEntrance() && FMath::Max(FMath::Abs(Cell.Place.X - Place.X), FMath::Abs(Cell.Place.Y - Place.Y)) < CellsBetweenEntrances)
		{
			return false;
		}
	}
	const UCropoutWorldSubsystem* World = UWorld::GetSubsystem<UCropoutWorldSubsystem>(GetWorld());
	if (!Land.IsInland(Land.GetCell(Center), EntranceRing) || (World && !World->IsAreaFree(Center, FVector2D(EntranceRing), 0.f)))
	{
		return false;
	}
	// The town center and everything else that is not in the grids has cut its hole in the NavMesh.
	const UNavigationSystemV1* NavSystem = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
	constexpr double Accuracy = 30.0;
	constexpr double Height = 100.0;
	for (const FVector2D& Corner : {FVector2D(0.0, 0.0), FVector2D(-1.0, -1.0), FVector2D(-1.0, 1.0), FVector2D(1.0, -1.0), FVector2D(1.0, 1.0)})
	{
		FNavLocation OnNavMesh;
		if (NavSystem && !NavSystem->ProjectPointToNavigation(Center + FVector(Corner * EntranceRing, 0.0), OnNavMesh, FVector(Accuracy, Accuracy, Height)))
		{
			return false;
		}
	}
	return true;
}

FCropoutSegmentGround UCropoutSegmentSubsystem::GetGround(const ECropoutDigger Digger) const
{
	FCropoutSegmentGround Ground;
	Ground.MaxLength = Data->MaxRunLength;
	Ground.IsFlooded = [this](const FIntVector& Place) { return IsFlooded(*Data, Land, Place); };
	Ground.IsFreeForEntrance = [this](const FIntVector& Place) { return IsFreeForEntrance(Place); };
	if (Digger == ECropoutDigger::Villagers)
	{
		Ground.IsKnown = [this](const FIntVector& Place) { return IsKnown(Network.FindIndex(Place)); };
	}
	return Ground;
}

// ---------------------------------------------------------------------------------------------------------------------
// Building
// ---------------------------------------------------------------------------------------------------------------------

FCropoutSegmentPlan UCropoutSegmentSubsystem::Plan(const FCropoutSegmentDrawing& Drawing) const
{
	FCropoutSegmentPlan Result;
	if (!Data || (Drawing.Digger == ECropoutDigger::Villagers && !Data->bVillagersDig))
	{
		Result.Problem = ECropoutSegmentProblem::NotAllowed;
		return Result;
	}
	return CropoutSegmentPlanner::Plan(Network, Drawing, GetGround(Drawing.Digger));
}

bool UCropoutSegmentSubsystem::Build(const FCropoutSegmentPlan& Plan)
{
	if (!Data || !Plan.IsPossible())
	{
		return false;
	}
	Network.Add(Plan.Cells, Plan.Openings);
	UpdateAll();
	OnDug.Broadcast(); // opened walls can connect tunnels that are finished already
	return true;
}

bool UCropoutSegmentSubsystem::BuildRun(const ECropoutSegmentKind Kind, const FIntVector From, const FIntVector To)
{
	FCropoutSegmentDrawing Drawing;
	Drawing.Kind = Kind;
	Drawing.From = From;
	Drawing.To = To;
	const FCropoutSegmentPlan Result = Plan(Drawing);
	if (!Result.IsPossible())
	{
		UE_LOG(LogCropoutMass, Display, TEXT("Not built: %s at %s."), *UEnum::GetValueAsString(Result.Problem), *Result.ProblemPlace.ToString());
	}
	return Build(Result);
}

void UCropoutSegmentSubsystem::UpdateAll()
{
	// What the villagers have drawn, and what can be reached from their entrances.
	TBitArray<> Now(Data->bShowMutantTunnels, Network.Num());
	TArray<int32> Cells;
	for (int32 Index = 0; Index < Network.Num(); ++Index)
	{
		const FCropoutSegmentCell& Cell = Network.GetCell(Index);
		Now[Index] |= Cell.Digger == ECropoutDigger::Villagers;
		if (Cell.IsEntrance())
		{
			Network.GetReachable(Index, Cells);
			for (const int32 Reached : Cells)
			{
				Now[Reached] = true;
			}
			if (!Entrances.Contains(Index))
			{
				FActorSpawnParameters Parameters;
				Parameters.ObjectFlags |= RF_Transient;
				ACropoutTunnelEntrance* Entrance = GetWorld()->SpawnActor<ACropoutTunnelEntrance>(FVector(Cell.Place.X * CellSize, Cell.Place.Y * CellSize, 0.0), FRotator::ZeroRotator, Parameters);
				if (Entrance)
				{
					Entrance->Cell = Index;
				}
				Entrances.Add(Index, Entrance);
			}
		}
	}
	Known = MoveTemp(Now);
	if (ACropoutSegmentActor* Shown = Actor.Get())
	{
		for (int32 Index = 0; Index < Network.Num(); ++Index)
		{
			Shown->Refresh(Network, Index, Known[Index]);
		}
	}
	UpdateEntrances();
	bHolesChanged = true;
}

void UCropoutSegmentSubsystem::UpdateEntrances()
{
	for (const TPair<int32, TWeakObjectPtr<ACropoutTunnelEntrance>>& Entrance : Entrances)
	{
		if (ACropoutTunnelEntrance* Found = Entrance.Value.Get())
		{
			Found->SetHasWork(HasWork(Entrance.Key));
		}
	}
}

void UCropoutSegmentSubsystem::SetSeenThroughHoles(const bool bSeen)
{
	if (bSeen != bSeenThroughHoles)
	{
		bSeenThroughHoles = bSeen;
		bHolesChanged = true;
	}
}

void UCropoutSegmentSubsystem::SetViewFloor(const int32 Floor)
{
	ViewFloor = Floor;
	bHolesChanged = true;
	if (ACropoutSegmentActor* Shown = Actor.Get())
	{
		Shown->SetViewFloor(Floor);
	}
}

void UCropoutSegmentSubsystem::DrawHoles()
{
	if (ACropoutSegmentActor* Shown = Actor.Get())
	{
		Shown->SetSeenThroughHoles(bSeenThroughHoles);
	}
	for (const TPair<int32, TWeakObjectPtr<ACropoutTunnelEntrance>>& Entrance : Entrances)
	{
		if (ACropoutTunnelEntrance* Found = Entrance.Value.Get())
		{
			const bool bLit = bSeenThroughHoles && Network.GetCell(Entrance.Key).Stage != ECropoutSegmentStage::Planned;
			Found->SetLantern(bLit ? Data->ShaftLightIntensity : 0.f, Data->LightColor);
		}
	}
	if (!HoleTarget)
	{
		return;
	}
	// Red, the ground: the numbers are read by the material function MF_TunnelHole, keep both the same.
	// Green, the backdrop below the floor looked at: M_TunnelBackdrop is open where a shaft goes on downwards.
	constexpr int32 TunnelValue = 5;
	constexpr float Scale = 1.f / 8.f;
	TArray<FBox> NewCells;
	TMap<FIntPoint, FLinearColor> Texels; // floors lie above each other, and share them
	UCanvas* Canvas = nullptr;
	FVector2D Size;
	FDrawToRenderTargetContext Context;
	UKismetRenderingLibrary::ClearRenderTarget2D(this, HoleTarget, FLinearColor::Transparent);
	UKismetRenderingLibrary::BeginDrawCanvasToRenderTarget(this, HoleTarget, Canvas, Size, Context);
	if (Canvas)
	{
		for (int32 Index = 0; Index < Network.Num(); ++Index)
		{
			const FCropoutSegmentCell& Cell = Network.GetCell(Index);
			if (Cell.Place.Z == ViewFloor && IsKnown(Index) && Network.FindShaftBelow(Cell.Place))
			{
				Texels.FindOrAdd(FIntPoint(Cell.Place.X, Cell.Place.Y), FLinearColor::Transparent).G = 1.f;
			}
			// Deeper floors lie below the sea bed: nothing to cut there. A flooded tunnel is under open water, where a hole would be seen.
			if (Cell.Place.Z != GroundFloor - 1 || Cell.Stage == ECropoutSegmentStage::Planned || Cell.bFlooded || !IsKnown(Index))
			{
				continue;
			}
			if (!Cleared.Contains(Index))
			{
				Cleared.Add(Index);
				const FVector Floor = GetLocation(Cell.Place);
				const FVector Half(CellSize * 0.5, CellSize * 0.5, 0.0);
				NewCells.Emplace(Floor - Half, Floor + Half + FVector(0.0, 0.0, CorridorHeight));
			}
			const int32 Value = Cell.IsEntrance() ? 1 + static_cast<int32>(Cell.LadderSide) : TunnelValue;
			Texels.FindOrAdd(FIntPoint(Cell.Place.X, Cell.Place.Y), FLinearColor::Transparent).R = Value * Scale;
		}
		for (const TPair<FIntPoint, FLinearColor>& Texel : Texels)
		{
			const FVector2D Position(Texel.Key.X + Size.X * 0.5, Texel.Key.Y + Size.Y * 0.5);
			Canvas->K2_DrawTexture(nullptr, Position, FVector2D::UnitVector, FVector2D::ZeroVector, FVector2D::UnitVector, FLinearColor(Texel.Value.R, Texel.Value.G, 0.f, 1.f), BLEND_Opaque);
		}
	}
	UKismetRenderingLibrary::EndDrawCanvasToRenderTarget(this, Context);
	ClearFoliage(NewCells);
}

void UCropoutSegmentSubsystem::ClearFoliage(const TConstArrayView<FBox> Cells) const
{
	if (Cells.IsEmpty())
	{
		return;
	}
	for (TActorIterator<AInstancedFoliageActor> Foliage(GetWorld()); Foliage; ++Foliage)
	{
		TInlineComponentArray<UFoliageInstancedStaticMeshComponent*> Components(*Foliage);
		for (UFoliageInstancedStaticMeshComponent* Component : Components)
		{
			const UStaticMesh* Mesh = Component->GetStaticMesh();
			if (!Mesh)
			{
				continue;
			}
			// Not GetInstancesOverlappingBox: its search tree is out of date until the rebuild after the last removal is done.
			const FBox MeshBox = Mesh->GetBoundingBox();
			TArray<int32> Inside;
			for (int32 Index = 0; Index < Component->GetInstanceCount(); ++Index)
			{
				FTransform Transform;
				Component->GetInstanceTransform(Index, Transform, /*bWorldSpace*/ true);
				const FBox Box = MeshBox.TransformBy(Transform);
				if (Cells.ContainsByPredicate([&Box](const FBox& Cell) { return Cell.Intersect(Box); }))
				{
					Inside.Add(Index);
				}
			}
			Component->RemoveInstances(Inside);
		}
	}
}

void UCropoutSegmentSubsystem::Deinitialize()
{
	if (HoleTarget)
	{
		// The target is an asset and outlives the game: without this the level in the editor would keep the holes.
		HoleTarget->UpdateResourceImmediate(/*bClearRenderTarget*/ true);
		HoleTarget = nullptr;
	}
	Super::Deinitialize();
}

void UCropoutSegmentSubsystem::NoteChanged(const int32 Cell)
{
	bHolesChanged = true; // the first stage opens the ground
	if (Network.GetCell(Cell).IsDug())
	{
		bDug = true; // several can be finished in one frame: one update in the next tick
		return;
	}
	ACropoutSegmentActor* Shown = Actor.Get();
	if (!Shown)
	{
		return;
	}
	// The piece and what touches it: its neighbour has lost a wall, or the floor above has a hole now. Diagonal ones count
	// for the timber of chambers.
	const FIntVector Place = Network.GetCell(Cell).Place;
	for (int32 X = -1; X <= 1; ++X)
	{
		for (int32 Y = -1; Y <= 1; ++Y)
		{
			const int32 Near = Network.FindIndex(Place + FIntVector(X, Y, 0));
			if (Near != INDEX_NONE)
			{
				Shown->Refresh(Network, Near, IsKnown(Near));
			}
		}
	}
	const int32 Above = Network.FindIndex(Place + FIntVector(0, 0, 1));
	if (Above != INDEX_NONE)
	{
		Shown->Refresh(Network, Above, IsKnown(Above));
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// Every frame
// ---------------------------------------------------------------------------------------------------------------------

void UCropoutSegmentSubsystem::Tick(const float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!Data)
	{
		return;
	}
	DigMutants(DeltaTime);
	if (bDug)
	{
		bDug = false;
		UpdateAll();
		OnDug.Broadcast();
	}
	MoveVillagers();
	if (bHolesChanged)
	{
		bHolesChanged = false;
		DrawHoles();
	}

	TimeToCheck -= DeltaTime;
	if (TimeToCheck <= 0.f)
	{
		constexpr float CheckInterval = 2.f;
		TimeToCheck = CheckInterval;
		// Villagers that no longer exist. Everyone else gives its piece back by itself.
		const FMassEntityManager* EntityManager = GetEntityManager();
		for (auto It = Claims.CreateIterator(); It; ++It)
		{
			if (!EntityManager || !EntityManager->IsEntityActive(It.Key()))
			{
				It.RemoveCurrent();
			}
		}
	}
}

void UCropoutSegmentSubsystem::MoveVillagers()
{
	FMassEntityManager* EntityManager = GetEntityManager();
	UCropoutVillagerSubsystem* Villagers = UWorld::GetSubsystem<UCropoutVillagerSubsystem>(GetWorld());
	// Changing tags moves entities in memory: not while Mass processes them.
	if (PendingMoves.IsEmpty() || !EntityManager || !Villagers || EntityManager->RequiresDeferredCommands())
	{
		return;
	}
	const TMap<FMassEntityHandle, bool> Moves = MoveTemp(PendingMoves);
	PendingMoves.Reset();
	for (const TPair<FMassEntityHandle, bool>& Move : Moves)
	{
		if (!EntityManager->IsEntityActive(Move.Key))
		{
			continue;
		}
		// The engine's tag for "no steering, no avoidance" fits: both only know the surface.
		if (Move.Value)
		{
			EntityManager->AddTagToEntity(Move.Key, FCropoutBelowGroundTag::StaticStruct());
			EntityManager->AddTagToEntity(Move.Key, FMassOffLODTag::StaticStruct());
			Villagers->LeaveGrid(Move.Key);
		}
		else
		{
			EntityManager->RemoveTagFromEntity(Move.Key, FCropoutBelowGroundTag::StaticStruct());
			EntityManager->RemoveTagFromEntity(Move.Key, FMassOffLODTag::StaticStruct());
		}
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// Mutants
// ---------------------------------------------------------------------------------------------------------------------

void UCropoutSegmentSubsystem::DigMutants(const float DeltaTime)
{
	const float Amount = DeltaTime * MutantPiecesPerSecond;
	for (int32 Index = 0; Index < Network.Num(); ++Index)
	{
		const FCropoutSegmentCell& Cell = Network.GetCell(Index);
		if (Cell.Digger == ECropoutDigger::Mutants && !Cell.IsDug() && Network.Dig(Index, Amount))
		{
			NoteChanged(Index);
		}
	}
}

int32 UCropoutSegmentSubsystem::GetMutantDigs() const
{
	int32 Count = 0;
	for (const FCropoutSegmentCell& Cell : Network.GetRecord().Cells)
	{
		Count += Cell.Digger == ECropoutDigger::Mutants && Network.CanDig(Cell) ? 1 : 0;
	}
	return Count;
}

bool UCropoutSegmentSubsystem::DigTowards(const FVector& Target)
{
	const int32 Nest = Network.GetRecord().Nest;
	if (!Data || Nest == INDEX_NONE)
	{
		return false;
	}
	const FIntVector Place = GetPlace(Target, Network.GetCell(Nest).Place.Z);
	// Close enough counts: raiders walk the rest on the surface.
	constexpr int32 NearCells = 1;
	for (int32 X = -NearCells; X <= NearCells; ++X)
	{
		for (int32 Y = -NearCells; Y <= NearCells; ++Y)
		{
			const FCropoutSegmentCell* Near = Network.Find(Place + FIntVector(X, Y, 0));
			if (Near && !Near->bFlooded && Near->Digger == ECropoutDigger::Mutants)
			{
				return false;
			}
		}
	}
	TArray<int32> Sources;
	Network.GetReachable(Nest, Sources);
	FCropoutSegmentNetwork After = Network;
	TArray<FCropoutSegmentPlan> Plans;
	if (!CropoutSegmentPlanner::PlanWay(After, Sources, Place, ECropoutDigger::Mutants, GetGround(ECropoutDigger::Mutants), MaxSearch, Plans) || Plans.IsEmpty())
	{
		return false;
	}
	Network = MoveTemp(After);
	UpdateAll();
	OnDug.Broadcast();
	return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Villagers
// ---------------------------------------------------------------------------------------------------------------------

int32 UCropoutSegmentSubsystem::CountDiggers(const int32 Piece) const
{
	int32 Count = 0;
	for (const TPair<FMassEntityHandle, int32>& Claim : Claims)
	{
		Count += Claim.Value == Piece ? 1 : 0;
	}
	return Count;
}

int32 UCropoutSegmentSubsystem::Claim(const FMassEntityHandle Villager, const int32 Cell, const bool bOnSurface)
{
	Release(Villager);
	if (!Data || Cell < 0 || Cell >= Network.Num())
	{
		return INDEX_NONE;
	}
	if (!Network.GetCell(Cell).IsDug())
	{
		// The first piece of a shaft, dug from the surface.
		if (bOnSurface && Network.CanDig(Network.GetCell(Cell)) && CountDiggers(Cell) < Data->DiggersAtEntrance)
		{
			Claims.Add(Villager, Cell);
			return Cell;
		}
		return INDEX_NONE;
	}
	TMultiMap<FIntVector, int32> Pieces;
	for (int32 Index = 0; Index < Network.Num(); ++Index)
	{
		const FCropoutSegmentCell& Piece = Network.GetCell(Index);
		if (Piece.Digger == ECropoutDigger::Villagers && Piece.From.Z != GroundFloor && Network.CanDig(Piece))
		{
			Pieces.Add(Piece.From, Index);
		}
	}
	if (Pieces.IsEmpty())
	{
		return INDEX_NONE;
	}
	TArray<int32> Reachable;
	Network.GetReachable(Cell, Reachable);
	for (const int32 From : Reachable)
	{
		TArray<int32, TInlineAllocator<4>> Found;
		Pieces.MultiFind(Network.GetCell(From).Place, Found);
		for (const int32 Piece : Found)
		{
			if (CountDiggers(Piece) < Data->DiggersPerPiece)
			{
				// Two diggers stand side by side: whoever comes takes the free side.
				for (const TPair<FMassEntityHandle, int32>& Other : Claims)
				{
					if (Other.Value == Piece && !OnTheRight.Contains(Other.Key))
					{
						OnTheRight.Add(Villager);
						break;
					}
				}
				Claims.Add(Villager, Piece);
				return Piece;
			}
		}
	}
	return INDEX_NONE;
}

void UCropoutSegmentSubsystem::Release(const FMassEntityHandle Villager)
{
	Claims.Remove(Villager);
	OnTheRight.Remove(Villager);
}

bool UCropoutSegmentSubsystem::HasWork(const int32 Entrance) const
{
	if (Network.CanDig(Network.GetCell(Entrance)))
	{
		return true;
	}
	TArray<int32> Reachable;
	Network.GetReachable(Entrance, Reachable);
	TSet<FIntVector> Places;
	for (const int32 Cell : Reachable)
	{
		Places.Add(Network.GetCell(Cell).Place);
	}
	return Network.GetRecord().Cells.ContainsByPredicate([&Places](const FCropoutSegmentCell& Cell)
	{
		return Cell.Digger == ECropoutDigger::Villagers && !Cell.IsDug() && Places.Contains(Cell.From);
	});
}

void UCropoutSegmentSubsystem::Work(const int32 Piece, const float Seconds)
{
	if (Data && Piece >= 0 && Piece < Network.Num() && Network.Dig(Piece, Seconds / FMath::Max(Data->SecondsPerPiece, UE_KINDA_SMALL_NUMBER)))
	{
		NoteChanged(Piece);
	}
}

void UCropoutSegmentSubsystem::GetDigPlace(const FMassEntityHandle Villager, const int32 Piece, FCropoutSegmentPoint& OutPlace, FVector& OutFace) const
{
	const FCropoutSegmentCell& Cell = Network.GetCell(Piece);
	const FVector From = GetLocation(Cell.From);
	// Towards the piece, or for a shaft that goes on below towards its ladder.
	const FVector Direction = Cell.bShaftUp && Cell.From.Z > Cell.Place.Z ? GetDirection(Cell.LadderSide) : FVector(Cell.Place - Cell.From);
	const bool bDown = Cell.From.Z != Cell.Place.Z;
	constexpr double ToPiece = 45.0;
	constexpr double ToOpening = -BesideOpening;
	constexpr double BesideEachOther = 38.0;
	const FVector Right = FVector::CrossProduct(FVector::UpVector, Direction);
	OutPlace.Location = From + Direction * (bDown ? ToOpening : ToPiece) + Right * (Data->DiggersPerPiece < 2 ? 0.0 : OnTheRight.Contains(Villager) ? BesideEachOther : -BesideEachOther);
	OutPlace.Cell = Network.FindIndex(Cell.From);
	OutFace = Direction;
}

FVector UCropoutSegmentSubsystem::GetExit(const int32 Entrance) const
{
	const FCropoutSegmentCell& Cell = Network.GetCell(Entrance);
	const FVector Center(Cell.Place.X * CellSize, Cell.Place.Y * CellSize, 0.0);
	const UNavigationSystemV1* NavSystem = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
	// In front of the way in, otherwise on one of the other sides.
	constexpr double FromTheWall = 70.0;
	const FVector Extent(60.0, 60.0, 100.0);
	const FVector Front = Center - GetDirection(Cell.LadderSide) * (EntranceRing + FromTheWall);
	for (const double Angle : {0.0, 90.0, -90.0, 180.0})
	{
		FNavLocation OnNavMesh;
		if (NavSystem && NavSystem->ProjectPointToNavigation(Center + (Front - Center).RotateAngleAxis(Angle, FVector::UpVector), OnNavMesh, Extent))
		{
			// Not all on the same spot: two villagers in one place cannot avoid each other.
			constexpr double Spread = 60.0;
			const FVector Beside = OnNavMesh.Location + FVector(FMath::FRandRange(-Spread, Spread), FMath::FRandRange(-Spread, Spread), 0.0);
			FNavLocation BesideOnNavMesh;
			return NavSystem->ProjectPointToNavigation(Beside, BesideOnNavMesh, Extent) ? BesideOnNavMesh.Location : OnNavMesh.Location;
		}
	}
	return Front;
}

bool UCropoutSegmentSubsystem::FindWay(const FCropoutSegmentPoint& From, const int32 Entrance, const int32 To, TArray<FCropoutSegmentPoint>& OutPoints) const
{
	OutPoints.Reset();
	// Around the wall: along a square, by the shorter direction.
	const auto WalkAround = [&OutPoints](const FVector& Center, const FVector& Start, const FVector& End)
	{
		const double StartAngle = (Start - Center).Rotation().Yaw;
		const double Turn = FMath::FindDeltaAngleDegrees(StartAngle, (End - Center).Rotation().Yaw);
		constexpr double Quarter = 90.0;
		constexpr double Corner = 45.0;
		for (int32 Index = 0; Index < NumSides; ++Index)
		{
			// Corners in the order in which they are passed.
			const double First = Turn > 0.0 ? FMath::CeilToDouble((StartAngle - Corner) / Quarter) * Quarter + Corner : FMath::FloorToDouble((StartAngle - Corner) / Quarter) * Quarter + Corner;
			const double Angle = First + FMath::Sign(Turn) * Index * Quarter;
			if (FMath::Abs(Angle - StartAngle) >= FMath::Abs(Turn))
			{
				break;
			}
			const FVector Direction = FRotator(0.0, Angle, 0.0).Vector();
			OutPoints.Add({Center + FVector(FMath::Sign(Direction.X), FMath::Sign(Direction.Y), 0.0) * EntranceRing, INDEX_NONE});
		}
		OutPoints.Add({End, INDEX_NONE});
	};
	struct FTop
	{
		FVector Center, WayIn, Beside, Ladder;
	};
	const auto GetTop = [this](const int32 Cell)
	{
		const FCropoutSegmentCell& Top = Network.GetCell(Cell);
		const FVector Center(Top.Place.X * CellSize, Top.Place.Y * CellSize, 0.0);
		const FVector Direction = GetDirection(Top.LadderSide);
		return FTop{Center, Center - Direction * EntranceRing, Center - Direction * BesideOpening, Center + Direction * ClimbDistance};
	};
	const auto IsInsideWall = [](const FTop& Top, const FVector& Location)
	{
		constexpr double Wall = 130.0;
		return FMath::Max(FMath::Abs(Location.X - Top.Center.X), FMath::Abs(Location.Y - Top.Center.Y)) < Wall;
	};

	// 1. In.
	int32 Start = From.Cell;
	if (Start == INDEX_NONE)
	{
		const FTop Top = GetTop(Entrance);
		const bool bInside = IsInsideWall(Top, From.Location);
		if (To == INDEX_NONE)
		{
			if (bInside)
			{
				OutPoints.Add({Top.Beside, INDEX_NONE});
				OutPoints.Add({Top.WayIn, INDEX_NONE});
				WalkAround(Top.Center, Top.WayIn, GetExit(Entrance));
			}
			else
			{
				WalkAround(Top.Center, From.Location, GetExit(Entrance));
			}
			return true;
		}
		if (!bInside)
		{
			WalkAround(Top.Center, From.Location, Top.WayIn);
		}
		OutPoints.Add({Top.Beside, INDEX_NONE});
		OutPoints.Add({Top.Ladder, INDEX_NONE});
		OutPoints.Add({Top.Ladder + FVector(0.0, 0.0, Network.GetCell(Entrance).Place.Z * FloorHeight), Entrance});
		Start = Entrance;
	}

	// 2. From cell to cell.
	const int32 Exit = To == INDEX_NONE ? Network.FindEntrance(Start) : INDEX_NONE;
	const int32 End = To == INDEX_NONE ? Exit : To;
	TArray<int32> Cells;
	if (End != INDEX_NONE)
	{
		Network.FindPath(Start, End, Cells);
	}
	if (Cells.IsEmpty())
	{
		return false;
	}
	for (int32 Index = 0; Index < Cells.Num(); ++Index)
	{
		const FCropoutSegmentCell& Cell = Network.GetCell(Cells[Index]);
		const FVector Center = GetLocation(Cell.Place);
		const FCropoutSegmentCell* ShaftBelow = Network.FindShaftBelow(Cell.Place);
		OutPoints.Add({ShaftBelow ? Center - GetDirection(ShaftBelow->LadderSide) * BesideOpening : Center, Cells[Index]});
		if (Cells.IsValidIndex(Index + 1) && Network.GetCell(Cells[Index + 1]).Place.Z != Cell.Place.Z)
		{
			const FCropoutSegmentCell& Next = Network.GetCell(Cells[Index + 1]);
			const FVector Ladder = GetDirection((Cell.Place.Z < Next.Place.Z ? Cell : Next).LadderSide) * ClimbDistance;
			OutPoints.Add({Center + Ladder, Cells[Index]});
			OutPoints.Add({GetLocation(Next.Place) + Ladder, Cells[Index + 1]});
		}
	}

	// 3. Out.
	if (To == INDEX_NONE)
	{
		const FTop Top = GetTop(Exit);
		OutPoints.Add({Top.Ladder + FVector(0.0, 0.0, Network.GetCell(Exit).Place.Z * FloorHeight), Exit});
		OutPoints.Add({Top.Ladder, INDEX_NONE});
		OutPoints.Add({Top.Beside, INDEX_NONE});
		OutPoints.Add({Top.WayIn, INDEX_NONE});
		WalkAround(Top.Center, Top.WayIn, GetExit(Exit));
	}
	return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------------------------------------------------

void UCropoutSegmentSubsystem::DigEverything(const ECropoutDigger Digger)
{
	for (bool bAny = true; bAny && Data;)
	{
		bAny = false;
		for (int32 Index = 0; Index < Network.Num(); ++Index)
		{
			const FCropoutSegmentCell& Cell = Network.GetCell(Index);
			if (Cell.Digger == Digger && Network.CanDig(Cell))
			{
				Network.Dig(Index, 1.f);
				bAny = true;
				bDug = true;
			}
		}
	}
}

int32 UCropoutSegmentSubsystem::GetNumUndug(const ECropoutDigger Digger) const
{
	int32 Count = 0;
	for (const FCropoutSegmentCell& Cell : Network.GetRecord().Cells)
	{
		Count += Cell.Digger == Digger && !Cell.IsDug() ? 1 : 0;
	}
	return Count;
}
