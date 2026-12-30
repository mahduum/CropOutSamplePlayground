#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Editor.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "FileHelpers.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Tests/AutomationEditorCommon.h"
#include "ZoneGraphData.h"
#include "ZoneGraphDelegates.h"
#include "ZoneGraphRegionBuilder.h"
#include "ZoneGraphRegionSubsystem.h"
#include "ZoneGraphSettings.h"
#include "ZoneGraphSubsystem.h"
#include "ZoneRoadLevelCapture.h"
#include "ZoneRoadLevelData.h"
#include "ZoneShapeActor.h"
#include "ZoneShapeComponent.h"

namespace UE::ZoneGraphRegions::Tests
{
/** Any profile of the project with lanes both ways, so that a crossing gets lanes. */
static const FZoneLaneProfile* FindProfile()
{
	return GetDefault<UZoneGraphSettings>()->GetLaneProfiles().FindByPredicate([](const FZoneLaneProfile& Profile)
	{
		const auto Has = [&Profile](const EZoneLaneDirection Direction) { return Profile.Lanes.ContainsByPredicate([Direction](const FZoneLaneDesc& Lane) { return Lane.Direction == Direction; }); };
		return Has(EZoneLaneDirection::Forward) && Has(EZoneLaneDirection::Backward);
	});
}

static FZoneShapePoint MakePoint(const FVector& Position, const double Yaw, const FZoneShapePointType Type, const float Tangent = 0.0f)
{
	FZoneShapePoint Point(Position);
	Point.Type = Type;
	Point.Rotation = FRotator(0.0, Yaw, 0.0);
	Point.TangentLength = Tangent;
	return Point;
}

static AZoneShape* SpawnShape(UWorld& World, const FZoneLaneProfile& Profile, const FTransform& Transform, const FZoneShapeType Type, const TArray<FZoneShapePoint>& Points, const bool bReversed = false)
{
	AZoneShape* Actor = World.SpawnActor<AZoneShape>(AZoneShape::StaticClass(), Transform);
	UZoneShapeComponent* Shape = Actor->FindComponentByClass<UZoneShapeComponent>();
	Shape->SetShapeType(Type);
	Shape->SetCommonLaneProfile(FZoneLaneProfileRef(Profile));
	Shape->SetReverseLaneProfile(bReversed);
	Shape->GetMutablePoints() = Points;
	Shape->UpdateShape();
	World.GetSubsystem<UZoneGraphSubsystem>()->GetBuilder().OnZoneShapeComponentChanged(*Shape);
	return Actor;
}

/** The unfinished level of the test: a crossing with four openings, roads to the west and north, and a curve in two parts. */
static void SpawnLevel(UWorld& World, const FZoneLaneProfile& Profile)
{
	using EType = FZoneShapePointType;
	SpawnShape(World, Profile, FTransform(FRotator(0, 30, 0), FVector(2000, 1000, 50)), FZoneShapeType::Polygon,
		{MakePoint(FVector(600, 0, 0), 180, EType::LaneProfile), MakePoint(FVector(0, 600, 0), -90, EType::LaneProfile), MakePoint(FVector(-600, 0, 0), 0, EType::LaneProfile), MakePoint(FVector(0, -600, 0), 90, EType::LaneProfile)});
	const FTransform Crossing(FRotator(0, 30, 0), FVector(2000, 1000, 50));
	SpawnShape(World, Profile, Crossing, FZoneShapeType::Spline, {MakePoint(FVector(-600, 0, 0), 180, EType::Sharp), MakePoint(FVector(-6000, 0, 0), 180, EType::Sharp)});
	SpawnShape(World, Profile, Crossing, FZoneShapeType::Spline, {MakePoint(FVector(500, 6000, 0), -90, EType::Bezier, 900), MakePoint(FVector(5, 605, 0), -90, EType::Bezier, 900)}, true);
	SpawnShape(World, Profile, FTransform(FVector(0, 20000, 0)), FZoneShapeType::Spline, {MakePoint(FVector(0, 0, 0), 0, EType::AutoBezier), MakePoint(FVector(2000, 500, 0), 0, EType::AutoBezier), MakePoint(FVector(4000, 0, 100), 0, EType::Bezier, 500)});
	SpawnShape(World, Profile, FTransform(FVector(4010, 20005, 100)), FZoneShapeType::Spline, {MakePoint(FVector(0, 0, 0), 0, EType::Bezier, 500), MakePoint(FVector(3000, 0, 0), 0, EType::Sharp)});
}

struct FComparedLane
{
	FVector Start, End;
	float Length = 0.0f;
	float Width = 0.0f;
	FZoneGraphTagMask Tags;
	int32 NumOutgoing = 0;
};

static TArray<FComparedLane> GetLanes(const FZoneGraphStorage& Storage)
{
	TArray<FComparedLane> Result;
	for (const FZoneLaneData& Lane : Storage.Lanes)
	{
		FComparedLane& Compared = Result.AddDefaulted_GetRef();
		Compared.Start = Storage.LanePoints[Lane.PointsBegin];
		Compared.End = Storage.LanePoints[Lane.GetLastPoint()];
		Compared.Length = Storage.LanePointProgressions[Lane.GetLastPoint()];
		Compared.Width = Lane.Width;
		Compared.Tags = Lane.Tags;
		for (int32 Link = Lane.LinksBegin; Link < Lane.LinksEnd; ++Link)
		{
			Compared.NumOutgoing += Storage.LaneLinks[Link].Type == EZoneLaneLinkType::Outgoing ? 1 : 0;
		}
	}
	return Result;
}

/** The game must build the same lanes from the captured roads as the editor builds from the shapes. */
static void CompareWithEditor(FAutomationTestBase& Test, const ULevel& Level)
{
	const AZoneRoadLevelData* Data = FindLevelData(Level);
	const AZoneGraphData* Graph = nullptr;
	for (const AActor* Actor : Level.Actors)
	{
		Graph = Graph ? Graph : Cast<AZoneGraphData>(Actor);
	}
	if (!Test.TestNotNull(TEXT("Level data"), Data) || !Test.TestNotNull(TEXT("Graph of the editor"), Graph))
	{
		return;
	}
	FZoneRoadNetwork Network;
	Network.AddLevelRoads(Data->GetRoads(), Data->GetActorTransform(), FGuid::NewGuid());
	FZoneGraphRegionBuildInput Input = FZoneGraphRegionBuildInput::Take(Network);
	Input.RegionSize = 0.0;
	Input.bLanesToUnusedOpenings = true;
	FZoneGraphRegionBuilder Builder;
	const FZoneGraphRegionBuildResult Built = Builder.Build(Input);
	if (!Test.TestEqual(TEXT("One region"), Built.Regions.Num(), 1))
	{
		return;
	}

	const TArray<FComparedLane> Expected = GetLanes(Graph->GetStorage());
	TArray<FComparedLane> Lanes = GetLanes(Built.Regions[0].Storage);
	Test.AddInfo(FString::Printf(TEXT("%d zones: %d lanes in the editor, %d in the game"), Graph->GetStorage().Zones.Num(), Expected.Num(), Lanes.Num()));
	Test.TestEqual(TEXT("Number of lanes"), Lanes.Num(), Expected.Num());
	double LargestGap = 0.0;
	for (const FComparedLane& Lane : Expected)
	{
		constexpr double Tolerance = 2.0; // lanes this close are linked
		const int32 Index = Lanes.IndexOfByPredicate([&](const FComparedLane& Other)
		{
			return Other.Start.Equals(Lane.Start, Tolerance) && Other.End.Equals(Lane.End, Tolerance) && FMath::IsNearlyEqual(Other.Length, Lane.Length, FMath::Max(5.0f, Lane.Length * 0.01f))
				&& Other.Width == Lane.Width && Other.Tags == Lane.Tags && Other.NumOutgoing == Lane.NumOutgoing;
		});
		if (Index == INDEX_NONE)
		{
			Test.AddError(FString::Printf(TEXT("No lane like the one from %s to %s, %.0f cm long with %d links"), *Lane.Start.ToString(), *Lane.End.ToString(), Lane.Length, Lane.NumOutgoing));
			continue;
		}
		LargestGap = FMath::Max3(LargestGap, FVector::Dist(Lanes[Index].Start, Lane.Start), FVector::Dist(Lanes[Index].End, Lane.End));
		Lanes.RemoveAtSwap(Index);
	}
	Test.AddInfo(FString::Printf(TEXT("Lane ends are at most %.3f cm apart"), LargestGap));
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FZoneRoadCaptureTest, "ZoneGraphRegions.Editor.SameAsEditor", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FZoneRoadCaptureTest::RunTest(const FString& Parameters)
{
	using namespace UE::ZoneGraphRegions;
	using namespace UE::ZoneGraphRegions::Tests;

	// With -ZoneRoadTestMaps=/Game/A+/Game/B maps of the project are compared as well
	FString MapList;
	if (FParse::Value(FCommandLine::Get(), TEXT("ZoneRoadTestMaps="), MapList))
	{
		TArray<FString> Maps;
		MapList.ParseIntoArray(Maps, TEXT("+"));
		for (const FString& Map : Maps)
		{
			AddInfo(Map);
			if (TestTrue(TEXT("Load the map"), FEditorFileUtils::LoadMap(Map)))
			{
				UE::ZoneGraphDelegates::OnZoneGraphRequestRebuild.Broadcast();
				CompareWithEditor(*this, *GEditor->GetEditorWorldContext().World()->PersistentLevel);
			}
		}
	}

	const FZoneLaneProfile* Profile = FindProfile();
	if (!Profile)
	{
		AddWarning(TEXT("Skipped: the project has no lane profile with lanes in both directions."));
		return true;
	}
	UWorld* World = FAutomationEditorCommonUtils::CreateNewMap();
	SpawnLevel(*World, *Profile);
	UE::ZoneGraphDelegates::OnZoneGraphRequestRebuild.Broadcast();
	CompareWithEditor(*this, *World->PersistentLevel);

	// Building again changes nothing, so the level does not have to be saved again
	AZoneRoadLevelData* Data = FindLevelData(*World->PersistentLevel);
	if (Data)
	{
		Data->GetPackage()->SetDirtyFlag(false);
		UpdateLevelData(*World->PersistentLevel);
		TestFalse(TEXT("The level stays clean"), Data->GetPackage()->IsDirty());
	}
	return true;
}

/** Plays the level in the editor: the shapes were never built, a player connects a road to them and removes one. */
DEFINE_LATENT_AUTOMATION_COMMAND_ONE_PARAMETER(FCheckLevelRoadsInPlay, FAutomationTestBase*, Test);

bool FCheckLevelRoadsInPlay::Update()
{
	using namespace UE::ZoneGraphRegions::Tests;
	UWorld* World = GEditor->PlayWorld;
	if (!World || !World->HasBegunPlay())
	{
		return FPlatformTime::Seconds() - StartTime > 60.0 && !Test->TestTrue(TEXT("Play starts"), false);
	}
	UZoneGraphRegionSubsystem* Roads = World->GetSubsystem<UZoneGraphRegionSubsystem>();
	const UZoneGraphSubsystem* ZoneGraph = World->GetSubsystem<UZoneGraphSubsystem>();
	const FZoneLaneProfile* Profile = FindProfile();

	TArray<FZoneRoadId> Splines;
	FZoneRoadId Crossing;
	for (const TPair<FZoneRoadId, FZoneRoad>& Road : Roads->GetNetwork().GetRoads())
	{
		Test->TestTrue(TEXT("Known as a level road"), Roads->IsLevelRoad(Road.Key));
		if (Road.Value.Type == EZoneRoadType::Junction)
		{
			Crossing = Road.Key;
		}
		else
		{
			Splines.Add(Road.Key);
		}
	}
	Test->TestEqual(TEXT("All splines are roads"), Splines.Num(), 4);
	if (!Test->TestTrue(TEXT("The polygon is a junction"), Crossing.IsValid()))
	{
		return true;
	}
	for (const FRegisteredZoneGraphData& Registered : ZoneGraph->GetRegisteredZoneGraphData())
	{
		Test->TestTrue(TEXT("Only graphs of the game are left"), !Registered.bInUse || Registered.ZoneGraphData->GetClass()->GetName() == TEXT("ZoneGraphRegionData"));
	}

	const auto GetOpenings = [Roads, Crossing]
	{
		return Roads->GetNetwork().FindRoad(Crossing)->Entries.FilterByPredicate([](const FZoneRoadJunctionEntry& Entry) { return Entry.IsOpen(); });
	};
	const TArray<FZoneRoadJunctionEntry> Openings = GetOpenings();
	if (!Test->TestEqual(TEXT("Two openings are unused"), Openings.Num(), 2))
	{
		return true;
	}
	bool bStart = false;
	bool bEnd = false;
	const FVector End = Openings[0].Position - Openings[0].Forward * 100.0;
	TArray<FZoneRoadPoint> Points;
	Points.AddDefaulted_GetRef().Position = End - Openings[0].Forward * 3000.0;
	Points.AddDefaulted_GetRef().Position = End;
	const FZoneRoadId Player = Roads->CreateConnectedRoad(FZoneLaneProfileRef(*Profile), Points, FZoneGraphTagMask::None, FZoneRoadConnectOptions(), bStart, bEnd);
	Roads->Flush();
	Test->TestTrue(TEXT("The road of the player is connected to the crossing of the designer"), bEnd && GetOpenings().Num() == 1);

	int32 NumLinked = 0;
	for (int32 LaneIndex = 0; LaneIndex < Profile->Lanes.Num(); ++LaneIndex)
	{
		FZoneLaneKey Key;
		Key.Road = Player;
		Key.EndEntry = static_cast<int32>(EZoneRoadEnd::End);
		Key.Lane = LaneIndex;
		TArray<FZoneGraphLinkedLane> Links;
		const FZoneGraphLaneHandle Lane = Roads->FindLane(Key);
		if (Lane.IsValid() && ZoneGraph->GetLinkedLanes(Lane, EZoneLaneLinkType::Outgoing, EZoneLaneLinkFlags::All, EZoneLaneLinkFlags::None, Links))
		{
			for (const FZoneGraphLinkedLane& Link : Links)
			{
				NumLinked += Roads->GetLaneKey(Link.DestLane).Road == Crossing ? 1 : 0;
			}
		}
	}
	Test->TestTrue(TEXT("Its lanes lead into the crossing"), NumLinked > 0);

	const int32 NumBefore = GetOpenings().Num();
	int32 NumOpened = 0;
	for (const FZoneRoadId Road : Splines)
	{
		Test->TestTrue(TEXT("The player removes a road of the designer"), Roads->DestroyRoad(Road));
	}
	Roads->Flush();
	NumOpened = GetOpenings().Num() - NumBefore;
	Test->TestEqual(TEXT("Both openings are free again"), NumOpened, 2);
	Test->TestEqual(TEXT("Only the crossing and the new road are left"), Roads->GetNetwork().GetRoads().Num(), 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FZoneRoadPlayTest, "ZoneGraphRegions.Editor.Play", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FZoneRoadPlayTest::RunTest(const FString& Parameters)
{
	using namespace UE::ZoneGraphRegions::Tests;
	const FZoneLaneProfile* Profile = FindProfile();
	if (!Profile)
	{
		AddWarning(TEXT("Skipped: the project has no lane profile with lanes in both directions."));
		return true;
	}
	SpawnLevel(*FAutomationEditorCommonUtils::CreateNewMap(), *Profile);
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FCheckLevelRoadsInPlay(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
