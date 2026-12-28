#include "Mass/CropoutNavigation.h"
#include "Engine/World.h"
#include "Mass/CropoutMassSettings.h"
#include "Mass/CropoutMassTypes.h"
#include "Mass/CropoutWorldSubsystem.h"
#include "MassCommonFragments.h"
#include "MassCommonTypes.h"
#include "MassExecutionContext.h"
#include "MassMovementFragments.h"
#include "MassNavigationFragments.h"
#include "MassNavMeshNavigationFragments.h"
#include "MassSignalSubsystem.h"
#include "MassStateTreeTypes.h"
#include "NavCorridor.h"
#include "NavigationSystem.h"
#include "NavMesh/RecastNavMesh.h"

// ---------------------------------------------------------------------------------------------------------------------
// Path requests
// ---------------------------------------------------------------------------------------------------------------------

UCropoutPathRequestProcessor::UCropoutPathRequestProcessor()
	: RequestQuery(*this)
{
	ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::Standalone | EProcessorExecutionFlags::Server);
	// After the StateTrees made their requests this frame, before the engine follows the paths.
	ExecutionOrder.ExecuteInGroup = UE::Mass::ProcessorGroupNames::Tasks;
	ExecutionOrder.ExecuteAfter.Add(UE::Mass::ProcessorGroupNames::Behavior);
	// The engine class is not exported from its module, so it is named, not referenced (class name without the U).
	ExecutionOrder.ExecuteBefore.Add(TEXT("MassNavMeshPathFollowProcessor"));
	bRequiresGameThreadExecution = true; // NavMesh queries
}

void UCropoutPathRequestProcessor::InitializeInternal(UObject& Owner, const TSharedRef<FMassEntityManager>& EntityManager)
{
	Super::InitializeInternal(Owner, EntityManager);
	SignalSubsystem = UWorld::GetSubsystem<UMassSignalSubsystem>(Owner.GetWorld());
}

void UCropoutPathRequestProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager)
{
	RequestQuery.AddRequirement<FCropoutPathRequestFragment>(EMassFragmentAccess::ReadWrite);
	RequestQuery.AddRequirement<FTransformFragment>(EMassFragmentAccess::ReadOnly);
	RequestQuery.AddRequirement<FAgentRadiusFragment>(EMassFragmentAccess::ReadOnly);
	RequestQuery.AddRequirement<FAgentHeightFragment>(EMassFragmentAccess::ReadOnly);
	RequestQuery.AddRequirement<FMassMoveTargetFragment>(EMassFragmentAccess::ReadWrite);
	RequestQuery.AddRequirement<FMassDesiredMovementFragment>(EMassFragmentAccess::ReadOnly);
	RequestQuery.AddRequirement<FMassNavMeshCachedPathFragment>(EMassFragmentAccess::ReadWrite);
	RequestQuery.AddRequirement<FMassNavMeshShortPathFragment>(EMassFragmentAccess::ReadWrite);
	RequestQuery.AddConstSharedRequirement<FMassMovementParameters>();
}

void UCropoutPathRequestProcessor::Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context)
{
	UWorld* World = EntityManager.GetWorld();
	UNavigationSystemV1* NavSystem = World ? FNavigationSystem::GetCurrent<UNavigationSystemV1>(World) : nullptr;
	if (!NavSystem || !SignalSubsystem)
	{
		return;
	}

	const UCropoutWorldSubsystem* WorldSubsystem = UWorld::GetSubsystem<UCropoutWorldSubsystem>(World);

	// The budget. Requests beyond it stay Pending and are answered in one of the next frames. Villagers that wait a frame
	// longer just stand a moment longer; nobody notices, but a frame that takes 30 ms instead of 3 everybody does.
	int32 Budget = FMath::Max(1, GetDefault<UCropoutMassSettings>()->MaxPathSearchesPerFrame);
	TArray<FMassEntityHandle> ToWake;

	RequestQuery.ForEachEntityChunk(Context, [&](FMassExecutionContext& ChunkContext)
	{
		if (Budget <= 0)
		{
			return;
		}
		const TArrayView<FCropoutPathRequestFragment> Requests = ChunkContext.GetMutableFragmentView<FCropoutPathRequestFragment>();
		const TConstArrayView<FTransformFragment> Transforms = ChunkContext.GetFragmentView<FTransformFragment>();
		const TConstArrayView<FAgentRadiusFragment> Radii = ChunkContext.GetFragmentView<FAgentRadiusFragment>();
		const TConstArrayView<FAgentHeightFragment> Heights = ChunkContext.GetFragmentView<FAgentHeightFragment>();
		const TArrayView<FMassMoveTargetFragment> MoveTargets = ChunkContext.GetMutableFragmentView<FMassMoveTargetFragment>();
		const TConstArrayView<FMassDesiredMovementFragment> DesiredMovements = ChunkContext.GetFragmentView<FMassDesiredMovementFragment>();
		const TArrayView<FMassNavMeshCachedPathFragment> CachedPaths = ChunkContext.GetMutableFragmentView<FMassNavMeshCachedPathFragment>();
		const TArrayView<FMassNavMeshShortPathFragment> ShortPaths = ChunkContext.GetMutableFragmentView<FMassNavMeshShortPathFragment>();
		const FMassMovementParameters& MovementParams = ChunkContext.GetConstSharedFragment<FMassMovementParameters>();

		for (FMassExecutionContext::FEntityIterator It = ChunkContext.CreateEntityIterator(); It && Budget > 0; ++It)
		{
			FCropoutPathRequestFragment& Request = Requests[It];
			if (Request.State != ECropoutPathState::Pending)
			{
				continue;
			}
			--Budget;

			const FMassEntityHandle Entity = ChunkContext.GetEntity(It);
			const FVector Start = Transforms[It].GetTransform().GetLocation();
			const FNavAgentProperties AgentProperties(Radii[It].Radius, Heights[It].Height);
			const ANavigationData* NavData = NavSystem->GetNavDataForProps(AgentProperties, Start);
			FMassNavMeshShortPathFragment& ShortPath = ShortPaths[It];
			ToWake.Add(Entity);

			if (!NavData)
			{
				Request.State = ECropoutPathState::Failed;
				continue;
			}

			// Already there: no move. An empty short path counts as done, the Walk task succeeds when it is woken.
			const float NearEnough = Request.ArrivalDistance >= 0.f ? Request.ArrivalDistance : Radii[It].Radius;
			if (FVector::Dist2D(Start, Request.Destination) <= FMath::Max(Request.EndDistance, NearEnough))
			{
				ShortPath.Reset();
				Request.State = ECropoutPathState::Following;
				continue;
			}

			// The ground under a villager can be cut away while it works next to a growing shrub or a new building. No path
			// begins in such a hole, so the path begins at the nearest walkable ground, and the villager walks there first.
			FVector PathStart = Start;
			if (WorldSubsystem)
			{
				WorldSubsystem->FindWalkableStart(Start, PathStart);
			}

			FPathFindingQuery Query(NavSystem, *NavData, PathStart, Request.Destination);
			const FPathFindingResult Result = NavData->FindPath(AgentProperties, Query);
			// A partial path ends somewhere else, at the closest reachable point. For a villager that is no path.
			if (!Result.IsSuccessful() || !Result.Path.IsValid() || Result.Path->IsPartial())
			{
				Request.State = ECropoutPathState::Failed;
				continue;
			}

			Result.Path->RemoveOverlappingPoints(FNavCorridor::OverlappingPointTolerance);
			if (Result.Path->GetPathPoints().Num() < 2)
			{
				ShortPath.Reset();
				Request.State = ECropoutPathState::Following;
				continue;
			}

			// From here on the same as FMassNavMeshPathFollowTask::RequestPath: the path becomes a corridor, its first piece the
			// short path that the engine's path follow processor walks.
			FMassNavMeshCachedPathFragment& CachedPath = CachedPaths[It];
			CachedPath.NavPath = Result.Path;
			CachedPath.PathSource = EMassNavigationPathSource::NavMesh;
			CachedPath.Corridor = MakeShared<FNavCorridor>();
			FNavCorridorParams CorridorParams;
			CorridorParams.SetFromWidth(Request.CorridorWidth);
			CorridorParams.PathOffsetFromBoundaries = Request.OffsetFromBoundaries;
			CachedPath.Corridor->BuildFromPath(*CachedPath.NavPath, NavData->GetDefaultQueryFilter(), CorridorParams);

			ShortPath.RequestShortPath(CachedPath.Corridor, /*NavCorridorStartIndex*/0, /*NumLeadingPoints*/0, Request.EndDistance);
			CachedPath.NavPathNextStartIndex = static_cast<uint16>(FMath::Max(ShortPath.NumPoints
				- FMassNavMeshShortPathFragment::NumPointsBeyondUpdate - FMassNavMeshCachedPathFragment::NumLeadingPoints, 0));

			FMassMoveTargetFragment& MoveTarget = MoveTargets[It];
			float DesiredSpeed = FMath::Min(MovementParams.GenerateDesiredSpeed(Request.MovementStyle, Entity.Index) * Request.SpeedScale, MovementParams.MaxSpeed);
			DesiredSpeed = FMath::Min(DesiredSpeed, DesiredMovements[It].DesiredMaxSpeedOverride);
			MoveTarget.DesiredSpeed.Set(DesiredSpeed);
			MoveTarget.CreateNewAction(EMassMovementAction::Move, *World);
			// It stops at the goal. Avoidance then lets go near the end; otherwise the edge of the NavMesh pushes a villager away
			// from its work, which is always right at such an edge.
			MoveTarget.IntentAtGoal = EMassMovementAction::Stand;
			Request.State = ECropoutPathState::Following;
			Request.ProgressLocation = Start;
			// A walking villager needs no decision now: the path follow processor signals the end of the path.
			ToWake.Pop(EAllowShrinking::No);
		}
	});

	// Failed requests and "already there" need the tree to look at the result now. Signals are collected and sent after the
	// loop, as one batch.
	if (!ToWake.IsEmpty())
	{
		SignalSubsystem->SignalEntities(UE::Mass::Signals::NewStateTreeTaskRequired, ToWake);
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// Continuing long paths
// ---------------------------------------------------------------------------------------------------------------------

UCropoutPathContinueProcessor::UCropoutPathContinueProcessor()
	: FollowQuery(*this)
{
	ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::AllNetModes);
	// Right after the engine marked a piece as done, in the same frame, so the villager does not stop between two pieces.
	ExecutionOrder.ExecuteInGroup = UE::Mass::ProcessorGroupNames::Tasks;
	ExecutionOrder.ExecuteAfter.Add(TEXT("MassNavMeshPathFollowProcessor"));
	ExecutionOrder.ExecuteBefore.Add(UE::Mass::ProcessorGroupNames::Avoidance);
	// Touches nothing but fragments: may run on a worker thread, in parallel to other processors.
	bRequiresGameThreadExecution = false;
}

void UCropoutPathContinueProcessor::InitializeInternal(UObject& Owner, const TSharedRef<FMassEntityManager>& EntityManager)
{
	Super::InitializeInternal(Owner, EntityManager);
	SignalSubsystem = UWorld::GetSubsystem<UMassSignalSubsystem>(Owner.GetWorld());
}

void UCropoutPathContinueProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager)
{
	FollowQuery.AddRequirement<FCropoutPathRequestFragment>(EMassFragmentAccess::ReadWrite);
	FollowQuery.AddRequirement<FTransformFragment>(EMassFragmentAccess::ReadOnly);
	FollowQuery.AddRequirement<FMassMoveTargetFragment>(EMassFragmentAccess::ReadOnly);
	FollowQuery.AddRequirement<FMassNavMeshCachedPathFragment>(EMassFragmentAccess::ReadWrite);
	FollowQuery.AddRequirement<FMassNavMeshShortPathFragment>(EMassFragmentAccess::ReadWrite);
}

void UCropoutPathContinueProcessor::Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context)
{
	const UCropoutMassSettings* Settings = GetDefault<UCropoutMassSettings>();
	const float BlockedTime = Settings->BlockedTime;
	const float ArrivalDistance = Settings->BlockedArrivalDistance;
	const int32 MaxRetries = Settings->BlockedMaxRetries;
	// Chunks run in parallel and share this list. It is only touched in the rare case that a villager is blocked.
	FCriticalSection WakeLock;
	TArray<FMassEntityHandle> ToWake;

	FollowQuery.ParallelForEachEntityChunk(Context, [BlockedTime, ArrivalDistance, MaxRetries, &WakeLock, &ToWake](FMassExecutionContext& ChunkContext)
	{
		const float DeltaTime = ChunkContext.GetDeltaTimeSeconds();
		const TArrayView<FCropoutPathRequestFragment> Requests = ChunkContext.GetMutableFragmentView<FCropoutPathRequestFragment>();
		const TConstArrayView<FTransformFragment> Transforms = ChunkContext.GetFragmentView<FTransformFragment>();
		const TConstArrayView<FMassMoveTargetFragment> MoveTargets = ChunkContext.GetFragmentView<FMassMoveTargetFragment>();
		const TArrayView<FMassNavMeshCachedPathFragment> CachedPaths = ChunkContext.GetMutableFragmentView<FMassNavMeshCachedPathFragment>();
		const TArrayView<FMassNavMeshShortPathFragment> ShortPaths = ChunkContext.GetMutableFragmentView<FMassNavMeshShortPathFragment>();

		for (FMassExecutionContext::FEntityIterator It = ChunkContext.CreateEntityIterator(); It; ++It)
		{
			FMassNavMeshShortPathFragment& ShortPath = ShortPaths[It];
			FMassNavMeshCachedPathFragment& CachedPath = CachedPaths[It];
			FCropoutPathRequestFragment& Request = Requests[It];
			if (Request.State != ECropoutPathState::Following)
			{
				continue;
			}
			if (!ShortPath.IsDone() && MoveTargets[It].GetCurrentAction() == EMassMovementAction::Move)
			{
				const FVector Location = Transforms[It].GetTransform().GetLocation();
				constexpr double AheadDistance = 40.0; // less is only swaying to and fro
				if (FVector::DistSquared2D(Location, Request.ProgressLocation) > FMath::Square(AheadDistance))
				{
					Request.ProgressLocation = Location;
					Request.BlockedSeconds = 0.f;
					Request.BlockedRetries = 0;
					continue;
				}
				Request.BlockedSeconds += DeltaTime;
				if (Request.BlockedSeconds < BlockedTime)
				{
					continue;
				}
				Request.BlockedSeconds = 0.f;
				if (FVector::Dist2D(Location, Request.Destination) <= (Request.ArrivalDistance >= 0.f ? Request.ArrivalDistance : ArrivalDistance))
				{
					ShortPath.bPartialResult = false;
					ShortPath.bDone = true; // the Walk task succeeds
				}
				else if (Request.BlockedRetries < MaxRetries)
				{
					++Request.BlockedRetries;
					Request.State = ECropoutPathState::Pending;
					continue;
				}
				else
				{
					Request.State = ECropoutPathState::Failed;
				}
				FScopeLock Lock(&WakeLock);
				ToWake.Add(ChunkContext.GetEntity(It));
				continue;
			}
			if (!ShortPath.IsDone() || !ShortPath.bPartialResult || !CachedPath.Corridor.IsValid())
			{
				continue;
			}
			// Same as FMassNavMeshPathFollowTask::UpdateShortPath.
			ShortPath.RequestShortPath(CachedPath.Corridor, CachedPath.NavPathNextStartIndex, FMassNavMeshCachedPathFragment::NumLeadingPoints, Request.EndDistance);
			CachedPath.NavPathNextStartIndex += static_cast<uint16>(FMath::Max(ShortPath.NumPoints
				- FMassNavMeshShortPathFragment::NumPointsBeyondUpdate - FMassNavMeshCachedPathFragment::NumLeadingPoints, 0));
		}
	});

	if (SignalSubsystem && !ToWake.IsEmpty())
	{
		SignalSubsystem->SignalEntities(UE::Mass::Signals::NewStateTreeTaskRequired, ToWake);
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// Regions
// ---------------------------------------------------------------------------------------------------------------------

namespace
{
	int32 FindRoot(TArray<int32>& Parents, int32 Index)
	{
		while (Parents[Index] != Index)
		{
			Parents[Index] = Parents[Parents[Index]]; // path halving keeps the trees flat
			Index = Parents[Index];
		}
		return Index;
	}
}

bool FCropoutNavRegions::Rebuild(const ARecastNavMesh& NavMesh)
{
	PolyRegions.Reset();
	RegionAreas.Reset();
	NumRegions = 0;
	bBuilt = false;
	BuiltFromUpdateCount = NavMesh.GetTotalUpdatedTilesCount();

	// 1. Every polygon gets an index.
	TArray<NavNodeRef> Polys;
	TArray<FNavPoly> TilePolys;
	TArray<FNavTileRef> Tiles;
	NavMesh.GetAllNavMeshTiles(Tiles);
	for (const FNavTileRef Tile : Tiles)
	{
		TilePolys.Reset();
		if (NavMesh.GetPolysInTile(Tile, TilePolys))
		{
			for (const FNavPoly& Poly : TilePolys)
			{
				PolyRegions.Add(Poly.Ref, Polys.Num());
				Polys.Add(Poly.Ref);
			}
		}
	}
	if (Polys.IsEmpty())
	{
		return false;
	}

	// 2. Union-find: neighbours are joined into one set.
	TArray<int32> Parents;
	Parents.SetNumUninitialized(Polys.Num());
	for (int32 Index = 0; Index < Parents.Num(); ++Index)
	{
		Parents[Index] = Index;
	}
	TArray<NavNodeRef> Neighbors;
	for (int32 Index = 0; Index < Polys.Num(); ++Index)
	{
		Neighbors.Reset();
		NavMesh.GetPolyNeighbors(Polys[Index], Neighbors);
		for (const NavNodeRef Neighbor : Neighbors)
		{
			if (const int32* NeighborIndex = PolyRegions.Find(Neighbor))
			{
				const int32 A = FindRoot(Parents, Index);
				const int32 B = FindRoot(Parents, *NeighborIndex);
				if (A != B)
				{
					Parents[B] = A;
				}
			}
		}
	}

	// 3. Each set root becomes a region number 0..N-1.
	TMap<int32, int32> RootToRegion;
	for (TPair<NavNodeRef, int32>& Pair : PolyRegions)
	{
		const int32 Root = FindRoot(Parents, Pair.Value);
		int32* Region = RootToRegion.Find(Root);
		if (!Region)
		{
			Region = &RootToRegion.Add(Root, NumRegions++);
			RegionAreas.Add(0.0);
		}
		Pair.Value = *Region;
		RegionAreas[*Region] += NavMesh.GetPolySurfaceArea(Pair.Key) / 10000.0; // cm2 to m2
	}
	bBuilt = true;
	return true;
}

int32 FCropoutNavRegions::FindRegion(const ARecastNavMesh& NavMesh, const FVector& Location, const FVector& Extent) const
{
	const NavNodeRef Poly = NavMesh.FindNearestPoly(Location, Extent);
	const int32* Region = Poly != INVALID_NAVNODEREF ? PolyRegions.Find(Poly) : nullptr;
	return Region ? *Region : INDEX_NONE;
}
