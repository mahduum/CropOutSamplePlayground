#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Avoidance/MassAvoidanceFragments.h"
#include "MassCommonFragments.h"
#include "MassCrowdFragments.h"
#include "MassCrowdSettings.h"
#include "MassCrowdSubsystem.h"
#include "MassEntityBuilder.h"
#include "MassEntityManager.h"
#include "MassEntityUtils.h"
#include "MassNavigationFragments.h"
#include "MassZoneGraphNavigationFragments.h"
#include "MassZoneGraphNavigationUtils.h"
#include "Tests/AutomationCommon.h"
#include "ZoneGraphQuery.h"
#include "ZoneGraphRegionMassSubsystem.h"
#include "ZoneGraphRegionSubsystem.h"
#include "ZoneGraphRegionsMassSettings.h"
#include "ZoneGraphRegionsSettings.h"
#include "ZoneGraphSettings.h"
#include "ZoneGraphSubsystem.h"

namespace UE::ZoneGraphRegions::Tests
{
static const FZoneGraphTag CrowdTestTag(0);
static const FZoneGraphTag CrossingTestTag(3);
static const FZoneGraphTag PortalTestTag(30);
static const FZoneGraphTag ClosedTestTag(31);

/** One lane each way. */
static FZoneLaneProfile MakePath()
{
	FZoneLaneProfile Profile;
	Profile.Name = TEXT("Path");
	Profile.ID = FGuid(1, 1, 1, 1);
	for (const EZoneLaneDirection Direction : {EZoneLaneDirection::Forward, EZoneLaneDirection::Backward})
	{
		FZoneLaneDesc& Lane = Profile.Lanes.AddDefaulted_GetRef();
		Lane.Width = 100.0f;
		Lane.Direction = Direction;
		Lane.Tags = FZoneGraphTagMask(CrowdTestTag);
	}
	return Profile;
}

/** Known settings instead of those of the project. */
struct FAgentSettingsScope
{
	const TGuardValue<FZoneGraphBuildSettings> BuildGuard{const_cast<FZoneGraphBuildSettings&>(GetDefault<UZoneGraphSettings>()->GetBuildSettings()), FZoneGraphBuildSettings()};
	const TGuardValue<TArray<FZoneLaneProfile>> ProfilesGuard{const_cast<TArray<FZoneLaneProfile>&>(GetDefault<UZoneGraphSettings>()->GetLaneProfiles()), {MakePath()}};
	const TGuardValue<double> SizeGuard{GetMutableDefault<UZoneGraphRegionsSettings>()->RegionSize, 2500.0};
	const TGuardValue<FZoneGraphTag> PortalGuard{GetMutableDefault<UZoneGraphRegionsSettings>()->PortalTag, PortalTestTag};
	const TGuardValue<FZoneGraphTag> ClosedGuard{GetMutableDefault<UZoneGraphRegionsSettings>()->ClosedLaneTag, ClosedTestTag};
	const TGuardValue<float> ReturnGuard{GetMutableDefault<UZoneGraphRegionsMassSettings>()->ReturnRadius, 2000.0f};
	const TGuardValue<FZoneGraphTag> CrowdGuard{GetMutableDefault<UMassCrowdSettings>()->CrowdTag, CrowdTestTag};
	const TGuardValue<FZoneGraphTag> CrossingGuard{GetMutableDefault<UMassCrowdSettings>()->CrossingTag, CrossingTestTag};
};

static TArray<FZoneRoadPoint> MakeStraight(const FVector& Start, const FVector& End)
{
	const FVector Control = (End - Start) / 3.0;
	return {FZoneRoadPoint(Start, FVector::ZeroVector, Control), FZoneRoadPoint(End, -Control, FVector::ZeroVector)};
}

/** A small town with agents that walk around. The processors of the engine move them; this only chooses where they go, like a StateTree would. */
class FAgentTest
{
public:
	static constexpr float DeltaTime = 1.0f / 30.0f;
	static constexpr float Speed = 300.0f;
	static constexpr double Block = 2000.0;

	bool Start(FAutomationTestBase& InTest, const int32 InSize, const int32 NumAgents)
	{
		Test = &InTest;
		Size = InSize;
		if (!Test->TestTrue(TEXT("World"), Wrapper.CreateTestWorld(EWorldType::Game)) || !Wrapper.BeginPlayInTestWorld())
		{
			return false;
		}
		World = Wrapper.GetTestWorld();
		Regions = World->GetSubsystem<UZoneGraphRegionSubsystem>();
		ZoneGraph = World->GetSubsystem<UZoneGraphSubsystem>();
		Crowd = World->GetSubsystem<UMassCrowdSubsystem>();
		RegionAgents = World->GetSubsystem<UZoneGraphRegionMassSubsystem>();
		if (!Test->TestTrue(TEXT("Subsystems"), Regions && ZoneGraph && Crowd && RegionAgents))
		{
			return false;
		}
		Regions->OnPublished.AddLambda([this](const FZoneGraphRegionPublish&)
		{
			const FZoneGraphRegionAgentStats& Stats = RegionAgents->GetLastStats();
			NumKept += Stats.Kept;
			NumMoved += Stats.Moved;
			NumLost += Stats.Lost;
			++NumPublished;
		});

		BuildTown();
		Regions->Flush();

		FMassEntityManager& EntityManager = GetEntityManager();
		FMassZoneGraphNavigationParameters Parameters;
		Parameters.LaneFilter.NotTags = FZoneGraphTagMask(PortalTestTag);
		Parameters.QueryRadius = 600.0f;
		for (int32 Index = 0; Index < NumAgents; ++Index)
		{
			const FVector Place(Random.FRandRange(0.0f, (Size - 1) * Block), Random.RandHelper(Size) * Block, 0.0);
			UE::Mass::FEntityBuilder Builder = EntityManager.MakeEntityBuilder();
			Builder.Add<FMassCrowdTag>();
			Builder.Add<FTransformFragment>(FTransform(Place));
			Builder.Add<FAgentRadiusFragment>();
			Builder.Add<FMassMoveTargetFragment>();
			Builder.Add<FMassZoneGraphLaneLocationFragment>();
			Builder.Add<FMassZoneGraphPathRequestFragment>();
			Builder.Add<FMassZoneGraphShortPathFragment>();
			Builder.Add<FMassZoneGraphCachedLaneFragment>();
			Builder.Add<FMassLaneCacheBoundaryFragment>();
			Builder.Add<FMassNavigationEdgesFragment>();
			Builder.Add<FMassCrowdLaneTrackingFragment>();
			Builder.Add<FMassZoneGraphNavigationParameters>(Parameters);
			Agents.Add(Builder.Commit());
		}
		return true;
	}

	void Stop()
	{
		Regions->OnPublished.Clear();
		Wrapper.DestroyTestWorld(true);
	}

	/** One frame and all checks. @return false after the first error. */
	bool Tick()
	{
		ChooseTargets();
		Wrapper.TickTestWorld(DeltaTime);
		return Check();
	}

	FMassEntityManager& GetEntityManager() const { return UE::Mass::Utils::GetEntityManagerChecked(*World); }

	FZoneRoadId AddRoad(const FVector& From, const FVector& To) const
	{
		return Regions->CreateRoad(MakePath(), MakeStraight(From, To), FZoneGraphTagMask::None);
	}

	void BuildTown()
	{
		constexpr double Setback = 300.0;
		TMap<FIntPoint, TArray<FZoneRoadEndRef>> Ends;
		for (int32 X = 0; X < Size; ++X)
		{
			for (int32 Y = 0; Y < Size; ++Y)
			{
				for (const FIntPoint Step : {FIntPoint(1, 0), FIntPoint(0, 1)})
				{
					const FIntPoint To(X + Step.X, Y + Step.Y);
					if (To.X < Size && To.Y < Size)
					{
						const FVector Offset = FVector(Step.X, Step.Y, 0.0) * Setback;
						const FZoneRoadId Road = AddRoad(FVector(X, Y, 0) * Block + Offset, FVector(To.X, To.Y, 0) * Block - Offset);
						Ends.FindOrAdd(FIntPoint(X, Y)).Emplace(Road, EZoneRoadEnd::Start);
						Ends.FindOrAdd(To).Emplace(Road, EZoneRoadEnd::End);
					}
				}
			}
		}
		for (const TPair<FIntPoint, TArray<FZoneRoadEndRef>>& Crossing : Ends)
		{
			Regions->CreateJunction(Crossing.Value, FZoneGraphTagMask(CrossingTestTag), EZoneShapePolygonRoutingType::Bezier);
		}
	}

	TArray<FZoneRoadId> GetIds(const EZoneRoadType Type) const
	{
		TArray<FZoneRoadId> Ids;
		for (const TPair<FZoneRoadId, FZoneRoad>& Road : Regions->GetNetwork().GetRoads())
		{
			if (Road.Value.Type == Type)
			{
				Ids.Add(Road.Key);
			}
		}
		Ids.Sort();
		return Ids;
	}

	void ChooseTargets()
	{
		FMassEntityManager& EntityManager = GetEntityManager();
		TArray<FZoneGraphLinkedLane> Links;
		for (const FMassEntityHandle Agent : Agents)
		{
			const FMassZoneGraphLaneLocationFragment& Location = EntityManager.GetFragmentDataChecked<FMassZoneGraphLaneLocationFragment>(Agent);
			FMassZoneGraphShortPathFragment& Path = EntityManager.GetFragmentDataChecked<FMassZoneGraphShortPathFragment>(Agent);
			if (!Location.LaneHandle.IsValid() || !Path.IsDone())
			{
				continue;
			}
			FMassMoveTargetFragment& MoveTarget = EntityManager.GetFragmentDataChecked<FMassMoveTargetFragment>(Agent);
			FZoneGraphShortPathRequest& Request = EntityManager.GetFragmentDataChecked<FMassZoneGraphPathRequestFragment>(Agent).PathRequest;
			Request = FZoneGraphShortPathRequest();
			Request.StartPosition = MoveTarget.Center;
			Request.TargetDistance = Location.DistanceAlongLane + 600.0f;
			Request.EndOfPathIntent = EMassMovementAction::Move;
			if (Request.TargetDistance > Location.LaneLength)
			{
				const FZoneGraphStorage& Storage = *ZoneGraph->GetZoneGraphStorage(Location.LaneHandle.DataHandle);
				for (const EZoneLaneLinkType Type : {EZoneLaneLinkType::Outgoing, EZoneLaneLinkType::Adjacent})
				{
					UE::ZoneGraph::Query::GetLinkedLanes(Storage, Location.LaneHandle, Type, EZoneLaneLinkFlags::All, EZoneLaneLinkFlags::None, Links);
					Links.RemoveAll([&Storage](const FZoneGraphLinkedLane& Link) { return Storage.Lanes[Link.DestLane.Index].Tags.Contains(ClosedTestTag); });
					if (!Links.IsEmpty())
					{
						Request.TargetDistance = Type == EZoneLaneLinkType::Outgoing ? Location.LaneLength : Location.DistanceAlongLane;
						Request.NextLaneHandle = Links[Random.RandHelper(Links.Num())].DestLane;
						Request.NextExitLinkType = Type;
						break;
					}
				}
			}
			MoveTarget.CreateNewAction(EMassMovementAction::Move, *World);
			UE::MassNavigation::ActivateActionMove(*World, nullptr, Agent, *ZoneGraph, Location, Request, 20.0f, Speed, MoveTarget, Path,
				EntityManager.GetFragmentDataChecked<FMassZoneGraphCachedLaneFragment>(Agent));
		}
	}

	bool Check()
	{
		FMassEntityManager& EntityManager = GetEntityManager();
		TMap<FZoneGraphLaneHandle, int32> NumOnLane;
		NumWithoutLane = 0;
		for (int32 Index = 0; Index < Agents.Num(); ++Index)
		{
			const FMassEntityHandle Agent = Agents[Index];
			const FMassZoneGraphLaneLocationFragment& Location = EntityManager.GetFragmentDataChecked<FMassZoneGraphLaneLocationFragment>(Agent);
			const FMassMoveTargetFragment& MoveTarget = EntityManager.GetFragmentDataChecked<FMassMoveTargetFragment>(Agent);
			FTransform& Transform = EntityManager.GetFragmentDataChecked<FTransformFragment>(Agent).GetMutableTransform();

			// The body follows its target without delay. The target may never jump, whatever happens to the roads.
			const double Step = FVector::Dist(Transform.GetLocation(), MoveTarget.Center);
			MaxStep = FMath::Max(MaxStep, Step);
			Walked += Step;
			Transform.SetLocation(MoveTarget.Center);
			constexpr double MaxAllowedStep = 40.0; // 10 cm of movement, the rest is rounding of the engine at the ends of paths
			if (Step > MaxAllowedStep)
			{
				Test->AddError(FString::Printf(TEXT("Agent %d jumped %.0f cm on %s"), Index, Step, *Location.LaneHandle.ToString()));
				return false;
			}

			const FZoneGraphLaneHandle Tracked = EntityManager.GetFragmentDataChecked<FMassCrowdLaneTrackingFragment>(Agent).TrackedLaneHandle;
			if (Tracked.IsValid())
			{
				++NumOnLane.FindOrAdd(Tracked);
			}
			if (!Location.LaneHandle.IsValid())
			{
				++NumWithoutLane;
				continue;
			}
			float Length = 0.0f;
			if (!ZoneGraph->IsLaneValid(Location.LaneHandle) || !ZoneGraph->GetLaneLength(Location.LaneHandle, Length))
			{
				Test->AddError(FString::Printf(TEXT("Agent %d is on a lane that does not exist: %s"), Index, *Location.LaneHandle.ToString()));
				return false;
			}
			if (Regions->FindPortal(Location.LaneHandle) || !FMath::IsNearlyEqual(Length, Location.LaneLength, 0.1f) || Location.DistanceAlongLane < 0.0f || Location.DistanceAlongLane > Length + 0.1f)
			{
				Test->AddError(FString::Printf(TEXT("Agent %d has a wrong location: portal %d, distance %.1f, length %.1f, real length %.1f"), Index, Regions->FindPortal(Location.LaneHandle) != nullptr,
					Location.DistanceAlongLane, Location.LaneLength, Length));
				return false;
			}
			if (LastRegion.Num() == Agents.Num() && LastRegion[Index] != Location.LaneHandle.DataHandle.Index)
			{
				++NumCrossed;
			}
			LastRegion.SetNum(Agents.Num());
			LastRegion[Index] = Location.LaneHandle.DataHandle.Index;
		}

		// The counters of the crowd must be right on every lane that has one
		for (const FRegisteredZoneGraphData& Data : ZoneGraph->GetRegisteredZoneGraphData())
		{
			if (!Data.bInUse || !Data.ZoneGraphData)
			{
				continue;
			}
			const FZoneGraphStorage& Storage = Data.ZoneGraphData->GetStorage();
			for (int32 LaneIndex = 0; LaneIndex < Storage.Lanes.Num(); ++LaneIndex)
			{
				const FZoneGraphLaneHandle Lane(LaneIndex, Storage.DataHandle);
				const FCrowdTrackingLaneData* Tracking = Storage.Lanes[LaneIndex].Tags.Contains(CrowdTestTag) ? Crowd->GetCrowdTrackingLaneData(Lane) : nullptr;
				if (Tracking && Tracking->NumEntitiesOnLane != NumOnLane.FindRef(Lane))
				{
					Test->AddError(FString::Printf(TEXT("The crowd counts %d agents on %s, but there are %d"), Tracking->NumEntitiesOnLane, *Lane.ToString(), NumOnLane.FindRef(Lane)));
					return false;
				}
				NumCounted += Tracking ? Tracking->NumEntitiesOnLane : 0;
			}
		}
		return true;
	}

	FAutomationTestBase* Test = nullptr;
	FTestWorldWrapper Wrapper;
	UWorld* World = nullptr;
	UZoneGraphRegionSubsystem* Regions = nullptr;
	UZoneGraphSubsystem* ZoneGraph = nullptr;
	UMassCrowdSubsystem* Crowd = nullptr;
	UZoneGraphRegionMassSubsystem* RegionAgents = nullptr;
	FRandomStream Random{4321};
	TArray<FMassEntityHandle> Agents;
	TArray<int32> LastRegion;
	int32 Size = 0;
	int32 NumWithoutLane = 0;
	int32 NumCrossed = 0;
	int32 NumPublished = 0;
	int32 NumKept = 0;
	int32 NumMoved = 0;
	int32 NumLost = 0;
	int64 NumCounted = 0;
	double MaxStep = 0.0;
	double Walked = 0.0;
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FZoneGraphRegionAgentsTest, "ZoneGraphRegions.Mass.AgentsWhileRoadsChange", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FZoneGraphRegionAgentsTest::RunTest(const FString& Parameters)
{
	using namespace UE::ZoneGraphRegions::Tests;
	const FAgentSettingsScope SettingsScope;
	FAgentTest Agents;
	if (!Agents.Start(*this, 5, 150))
	{
		return false;
	}

	// First they only walk
	bool bOk = true;
	for (int32 Frame = 0; Frame < 900 && bOk; ++Frame)
	{
		bOk = Agents.Tick();
	}
	TestEqual(TEXT("Everyone has a lane"), Agents.NumWithoutLane, 0);
	TestTrue(TEXT("Agents cross borders"), Agents.NumCrossed > Agents.Agents.Num());
	TestTrue(TEXT("Agents were counted on lanes"), Agents.NumCounted > 0);
	const double WalkedWithoutEdits = Agents.Walked;
	AddInfo(FString::Printf(TEXT("Without edits: %d border crossings, %.0f cm per agent, largest step %.1f cm"), Agents.NumCrossed, Agents.Walked / Agents.Agents.Num(), Agents.MaxStep));
	TestTrue(TEXT("Agents kept walking"), Agents.Walked / Agents.Agents.Num() > 0.8 * FAgentTest::Speed * FAgentTest::DeltaTime * 900);

	// Then the roads change below them
	Agents.NumCrossed = 0;
	Agents.Walked = 0.0;
	UZoneGraphRegionSubsystem& Regions = *Agents.Regions;
	for (int32 Frame = 0; Frame < 3000 && bOk; ++Frame)
	{
		if (Frame % 7 == 0)
		{
			const TArray<FZoneRoadId> Roads = Agents.GetIds(EZoneRoadType::Road);
			const FZoneRoadId Road = Roads[Agents.Random.RandHelper(Roads.Num())];
			TArray<FZoneRoadPoint> Points = Regions.GetNetwork().FindRoad(Road)->Points;
			switch (Agents.Random.RandHelper(10))
			{
			case 0: // bend
				Points[0].OutControl.Z += Agents.Random.FRandRange(-100.0f, 100.0f);
				Points[0].OutControl += FVector::CrossProduct(FVector::UpVector, Points[0].OutControl) * Agents.Random.FRandRange(-0.3f, 0.3f);
				Regions.SetRoadPoints(Road, Points);
				break;
			case 1: // move
				for (FZoneRoadPoint& Point : Points)
				{
					Point.Position += FVector(Agents.Random.FRandRange(-60.0f, 60.0f), Agents.Random.FRandRange(-60.0f, 60.0f), 0.0f);
				}
				Regions.SetRoadPoints(Road, Points);
				break;
			case 2:
				if (Roads.Num() > 30)
				{
					Regions.DestroyRoad(Road);
				}
				break;
			case 3:
				Regions.SplitRoad(Road, 0, Agents.Random.FRandRange(0.2f, 0.8f), 0.0f);
				break;
			case 4: // out of a road's end, or a new one next to it
				Agents.AddRoad(Points.Last().Position, Points.Last().Position + FVector(Agents.Random.FRandRange(-2500.0f, 2500.0f), Agents.Random.FRandRange(-2500.0f, 2500.0f), 0.0f));
				break;
			case 5:
			{
				FZoneLaneKey Lane;
				Lane.Road = Road;
				Lane.EndEntry = static_cast<int32>(EZoneRoadEnd::End);
				Regions.SetLaneClosed(Lane, Agents.Random.RandHelper(2) == 0);
				break;
			}
			case 7: // one more lane, for part of the road or all of it
				Regions.AddLane(Road, Agents.Random.RandHelper(2) == 0 ? EZoneRoadSide::Left : EZoneRoadSide::Right, 0.0, Agents.Random.FRandRange(800.0f, 6000.0f), FZoneRoadConnectOptions());
				break;
			case 8:
				Regions.RemoveLane(Road, Agents.Random.RandHelper(6), 0.0, Agents.Random.FRandRange(800.0f, 6000.0f), FZoneRoadConnectOptions());
				break;
			case 6: // from the far end, so all lanes turn around
				Regions.SetRoadPoints(Road, MakeStraight(Points.Last().Position, Points[0].Position));
				break;
			default:
				if (Agents.Random.RandHelper(10) == 0)
				{
					Regions.RebuildAll();
				}
				break;
			}
			if (Agents.Random.RandHelper(5) == 0)
			{
				Regions.Flush(); // the others are built in the background
			}
		}
		bOk = Agents.Tick();
	}
	AddInfo(FString::Printf(TEXT("With edits: %d publishes, %d border crossings, %.0f cm per agent, largest step %.1f cm; handles updated %d, agents moved to a lane %d, without a lane %d, now %d"),
		Agents.NumPublished, Agents.NumCrossed, Agents.Walked / Agents.Agents.Num(), Agents.MaxStep, Agents.NumKept, Agents.NumMoved, Agents.NumLost, Agents.NumWithoutLane));
	TestTrue(TEXT("Every kind of update happened"), Agents.NumKept > 0 && Agents.NumMoved > 0);
	Agents.Stop();
	return bOk;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FZoneGraphRegionLostAgentsTest, "ZoneGraphRegions.Mass.LostAgents", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FZoneGraphRegionLostAgentsTest::RunTest(const FString& Parameters)
{
	using namespace UE::ZoneGraphRegions::Tests;
	const FAgentSettingsScope SettingsScope;
	FAgentTest Agents;
	if (!Agents.Start(*this, 3, 60))
	{
		return false;
	}
	bool bOk = true;
	const auto TickFrames = [&](const int32 Num)
	{
		for (int32 Frame = 0; Frame < Num && bOk; ++Frame)
		{
			bOk = Agents.Tick();
		}
	};
	TickFrames(100);
	TestEqual(TEXT("Everyone has a lane"), Agents.NumWithoutLane, 0);

	// No roads at all
	for (const EZoneRoadType Type : {EZoneRoadType::Junction, EZoneRoadType::Road})
	{
		for (const FZoneRoadId Id : Agents.GetIds(Type))
		{
			Agents.Regions->DestroyRoad(Id);
		}
	}
	Agents.Regions->Flush();
	TickFrames(5);
	Agents.Walked = 0.0;
	TickFrames(60);
	TestEqual(TEXT("Everyone lost their lane"), Agents.NumWithoutLane, Agents.Agents.Num());
	TestEqual(TEXT("Everyone stands still"), Agents.Walked, 0.0);

	// The same roads again, with other ids
	Agents.BuildTown();
	Agents.Regions->Flush();
	TickFrames(60);
	TestEqual(TEXT("Everyone has a lane again"), Agents.NumWithoutLane, 0);
	TestTrue(TEXT("Everyone walks again"), Agents.Walked / Agents.Agents.Num() > 0.7 * FAgentTest::Speed * FAgentTest::DeltaTime * 60);

	// The only road is farther away than the query radius: they walk back to it. A road beyond the return radius does not help.
	Agents.Regions->SetNetwork(FZoneRoadNetwork());
	Agents.AddRoad(FVector(-1500.0, -1000.0, 0.0), FVector(-1500.0, 5000.0, 0.0));
	Agents.Regions->Flush();
	const int32 NumTooFar = Agents.RegionAgents->GetLastStats().Lost;
	TestTrue(TEXT("Those nearby return, the others wait"), NumTooFar > 0 && NumTooFar < Agents.Agents.Num());
	TickFrames(300);
	TestEqual(TEXT("The others still wait"), Agents.NumWithoutLane, NumTooFar);
	Agents.BuildTown();
	Agents.Regions->Flush();
	TickFrames(30);
	TestEqual(TEXT("Nobody waits any more"), Agents.NumWithoutLane, 0);

	// Agents can disappear while roads change
	for (int32 Index = 0; Index < 30; ++Index)
	{
		Agents.GetEntityManager().DestroyEntity(Agents.Agents.Pop());
	}
	Agents.LastRegion.Reset();
	Agents.Regions->RebuildAll();
	TickFrames(60);
	Agents.Stop();
	return bOk;
}

#endif // WITH_DEV_AUTOMATION_TESTS
