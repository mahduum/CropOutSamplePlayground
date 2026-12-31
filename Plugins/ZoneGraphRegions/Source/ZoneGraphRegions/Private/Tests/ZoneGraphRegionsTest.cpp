#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"
#include "Tests/AutomationCommon.h"
#include "ZoneGraphQuery.h"
#include "ZoneGraphRegionBuilder.h"
#include "ZoneGraphRegionData.h"
#include "ZoneGraphRegionSubsystem.h"
#include "ZoneGraphRegionsSettings.h"
#include "ZoneGraphSettings.h"
#include "ZoneGraphSubsystem.h"
#include "../ZoneRoadCurve.h"
#include "ZoneRoadLevelData.h"
#include "ZoneRoadNetwork.h"
#include "ZoneRoadPlanner.h"
#include "ZoneRoadTool.h"

namespace UE::ZoneGraphRegions::Tests
{
static const FZoneGraphTag WalkTag(0);
static const FZoneGraphTag DriveTag(1);
static const FZoneGraphTag TestPortalTag(30);
static const FZoneGraphTag TestClosedTag(31);

constexpr double TestRegionSize = 5000.0;

/** Pavement, two lanes with a spacer between them, pavement. The pavements go both ways only as a pair, so the profile looks the same from both ends. */
static FZoneLaneProfile MakeStreet()
{
	FZoneLaneProfile Profile;
	Profile.Name = TEXT("Street");
	Profile.ID = FGuid(1, 2, 3, 4);
	const auto AddLane = [&Profile](const float Width, const EZoneLaneDirection Direction, const FZoneGraphTag Tag)
	{
		FZoneLaneDesc& Lane = Profile.Lanes.AddDefaulted_GetRef();
		Lane.Width = Width;
		Lane.Direction = Direction;
		Lane.Tags = FZoneGraphTagMask(Tag);
	};
	AddLane(80.0f, EZoneLaneDirection::Forward, WalkTag);
	AddLane(150.0f, EZoneLaneDirection::Forward, DriveTag);
	AddLane(50.0f, EZoneLaneDirection::None, DriveTag);
	AddLane(150.0f, EZoneLaneDirection::Backward, DriveTag);
	AddLane(80.0f, EZoneLaneDirection::Backward, WalkTag);
	return Profile;
}

/** One way, so it can only be continued in its own direction. */
static FZoneLaneProfile MakeOneWay()
{
	FZoneLaneProfile Profile;
	Profile.Name = TEXT("OneWay");
	Profile.ID = FGuid(5, 6, 7, 8);
	FZoneLaneDesc& Lane = Profile.Lanes.AddDefaulted_GetRef();
	Lane.Tags = FZoneGraphTagMask(DriveTag);
	return Profile;
}

/** Replaces the ZoneGraph settings of the project by known ones during a test. The engine reads them while it tessellates and links. */
struct FSettingsScope
{
	const TGuardValue<FZoneGraphBuildSettings> BuildGuard{const_cast<FZoneGraphBuildSettings&>(GetDefault<UZoneGraphSettings>()->GetBuildSettings()), FZoneGraphBuildSettings()};
	const TGuardValue<TArray<FZoneLaneProfile>> ProfilesGuard{const_cast<TArray<FZoneLaneProfile>&>(GetDefault<UZoneGraphSettings>()->GetLaneProfiles()), {MakeStreet(), MakeOneWay()}};
};

static FZoneGraphRegionBuildInput TakeInput(FZoneRoadNetwork& Network, const double RegionSize = TestRegionSize)
{
	FZoneGraphRegionBuildInput Input = FZoneGraphRegionBuildInput::Take(Network);
	Input.PortalTag = TestPortalTag;
	Input.RegionSize = RegionSize;
	Input.PortalLength = 100.0;
	return Input;
}

static TArray<FZoneRoadPoint> MakeLine(const FVector& Start, const FVector& End, const double Bend = 0.0)
{
	const FVector Side = FVector::CrossProduct(FVector::UpVector, End - Start).GetSafeNormal() * Bend;
	const FVector Control = (End - Start) / 3.0;
	return {FZoneRoadPoint(Start, FVector::ZeroVector, Control + Side), FZoneRoadPoint(End, -Control + Side, FVector::ZeroVector)};
}

/** What a region holds for the game, by key: independent of regions, handles and order. */
struct FLane
{
	bool operator==(const FLane& Other) const { return Hash == Other.Hash && Tags == Other.Tags && Links == Other.Links; }

	uint32 Hash = 0;
	FZoneGraphTagMask Tags;
	TArray<FString> Links;
};

static FString ToString(const FZoneLaneKey& Key)
{
	return FString::Printf(TEXT("%lld:%d-%d:%x"), Key.Road.Value, Key.StartEntry, Key.EndEntry, Key.Lane);
}

/** Collects the published regions of a builder over several builds. */
struct FGraph
{
	void Apply(FZoneGraphRegionBuildResult&& Result)
	{
		for (FZoneGraphBuiltRegion& Region : Result.Regions)
		{
			if (Region.Storage.Lanes.IsEmpty())
			{
				Regions.Remove(Region.Region);
			}
			else
			{
				Regions.Add(Region.Region, MoveTemp(Region));
			}
		}
	}

	TMap<FString, FLane> GetLanes() const
	{
		TMap<FString, FLane> Lanes;
		for (const TPair<int32, FZoneGraphBuiltRegion>& Region : Regions)
		{
			const FZoneGraphStorage& Storage = Region.Value.Storage;
			const FZoneGraphRegionTable& Table = Region.Value.Table;
			const int32 NumLanes = Table.LaneKeys.Num();
			for (int32 Index = 0; Index < NumLanes; ++Index)
			{
				FLane& Lane = Lanes.Add(ToString(Table.LaneKeys[Index]));
				Lane.Hash = Table.LaneHashes[Index];
				Lane.Tags = Storage.Lanes[Index].Tags;
				for (int32 Link = Storage.Lanes[Index].LinksBegin; Link < Storage.Lanes[Index].LinksEnd; ++Link)
				{
					const FZoneLaneLinkData& Data = Storage.LaneLinks[Link];
					const bool bPortal = Data.DestLaneIndex >= NumLanes;
					const FZoneLaneKey& Dest = bPortal ? Table.Portals[Data.DestLaneIndex - NumLanes].Target : Table.LaneKeys[Data.DestLaneIndex];
					Lane.Links.Add(FString::Printf(TEXT("%s %d %d"), *ToString(Dest), static_cast<int32>(Data.Type), Data.Flags));
				}
				Lane.Links.Sort();
			}
		}
		return Lanes;
	}

	/** Every copy must be the lane it stands for, with its current tags. */
	bool CheckPortals(FAutomationTestBase& Test) const
	{
		const TMap<FString, FLane> Lanes = GetLanes();
		bool bOk = true;
		for (const TPair<int32, FZoneGraphBuiltRegion>& Region : Regions)
		{
			const FZoneGraphRegionTable& Table = Region.Value.Table;
			for (int32 Index = 0; Index < Table.Portals.Num(); ++Index)
			{
				const FLane* Lane = Lanes.Find(ToString(Table.Portals[Index].Target));
				bOk &= Test.TestNotNull(TEXT("Lane of a portal"), Lane)
					&& Test.TestTrue(TEXT("Portal has the tags of its lane"), Region.Value.Storage.Lanes[Table.LaneKeys.Num() + Index].Tags == (Lane->Tags | FZoneGraphTagMask(TestPortalTag)));
			}
		}
		return bOk;
	}

	TMap<int32, FZoneGraphBuiltRegion> Regions;
};

static bool TestSameLanes(FAutomationTestBase& Test, const TCHAR* What, const FGraph& Partial, const FGraph& Full)
{
	const TMap<FString, FLane> A = Partial.GetLanes();
	const TMap<FString, FLane> B = Full.GetLanes();
	bool bOk = Test.TestEqual(FString::Printf(TEXT("%s: number of lanes"), What), A.Num(), B.Num());
	for (const TPair<FString, FLane>& Lane : B)
	{
		const FLane* Same = A.Find(Lane.Key);
		if (!Same || !(*Same == Lane.Value))
		{
			Test.AddError(FString::Printf(TEXT("%s: lane %s differs (%s). Partial links [%s], full links [%s]"), What, *Lane.Key, !Same ? TEXT("missing") : Same->Hash != Lane.Value.Hash ? TEXT("shape") : TEXT("tags or links"),
				Same ? *FString::Join(Same->Links, TEXT(", ")) : TEXT(""), *FString::Join(Lane.Value.Links, TEXT(", "))));
			return false;
		}
	}
	return bOk;
}

/** Builds all roads from nothing. */
static FGraph BuildAll(const FZoneRoadNetwork& Network, const double RegionSize)
{
	FZoneRoadNetwork Copy = Network;
	Copy.MarkAllChanged();
	FZoneGraphRegionBuilder Builder;
	FGraph Graph;
	Graph.Apply(Builder.Build(TakeInput(Copy, RegionSize)));
	return Graph;
}

/** Streets between crossings. */
struct FTown
{
	explicit FTown(const int32 Size)
	{
		constexpr double Block = 3000.0;
		constexpr double Setback = 400.0;
		const FZoneLaneProfileRef Street(MakeStreet());
		TMap<FIntPoint, TArray<FZoneRoadEndRef>> Ends;
		for (int32 X = 0; X < Size; ++X)
		{
			for (int32 Y = 0; Y < Size; ++Y)
			{
				for (const FIntPoint Step : {FIntPoint(1, 0), FIntPoint(0, 1)})
				{
					const FIntPoint From(X, Y);
					const FIntPoint To = From + Step;
					if (To.X >= Size || To.Y >= Size)
					{
						continue;
					}
					const FVector Direction(Step.X, Step.Y, 0.0);
					const FZoneRoadId Road = Network.CreateRoad(Street, MakeLine(FVector(X, Y, 0) * Block + Direction * Setback, FVector(To.X, To.Y, 0) * Block - Direction * Setback, 200.0));
					Ends.FindOrAdd(From).Emplace(Road, EZoneRoadEnd::Start);
					Ends.FindOrAdd(To).Emplace(Road, EZoneRoadEnd::End);
				}
			}
		}
		for (const TPair<FIntPoint, TArray<FZoneRoadEndRef>>& Crossing : Ends)
		{
			Network.CreateJunction(Crossing.Value);
		}
	}

	TArray<FZoneRoadId> GetIds(const EZoneRoadType Type) const
	{
		TArray<FZoneRoadId> Ids;
		for (const TPair<FZoneRoadId, FZoneRoad>& Road : Network.GetRoads())
		{
			if (Road.Value.Type == Type)
			{
				Ids.Add(Road.Key);
			}
		}
		Ids.Sort();
		return Ids;
	}

	FZoneRoadNetwork Network;
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FZoneRoadNetworkTest, "ZoneGraphRegions.Network", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FZoneRoadNetworkTest::RunTest(const FString& Parameters)
{
	using namespace UE::ZoneGraphRegions::Tests;
	const FSettingsScope SettingsScope;
	const FZoneLaneProfileRef Street(MakeStreet());

	FZoneRoadNetwork Network;
	TestFalse(TEXT("A road needs two points"), Network.CreateRoad(Street, {FZoneRoadPoint()}).IsValid());
	TestFalse(TEXT("A road needs a length"), Network.CreateRoad(Street, MakeLine(FVector::ZeroVector, FVector::ZeroVector)).IsValid());
	TestFalse(TEXT("A road needs numbers"), Network.CreateRoad(Street, MakeLine(FVector::ZeroVector, FVector(NAN, 0, 0))).IsValid());

	const FZoneRoadId Road = Network.CreateRoad(Street, MakeLine(FVector::ZeroVector, FVector(4000, 0, 0), 500.0));
	const FZoneRoadId Side = Network.CreateRoad(Street, MakeLine(FVector(4000, 500, 0), FVector(4000, 3000, 0)));
	const FZoneRoadId Junction = Network.CreateJunction({FZoneRoadEndRef(Road, EZoneRoadEnd::End), FZoneRoadEndRef(Side, EZoneRoadEnd::Start)});
	const int32 FarEntry = Network.FindRoad(Junction)->Entries[0].Id;

	FZoneLaneKey Lane;
	Lane.Road = Road;
	Lane.EndEntry = static_cast<int32>(EZoneRoadEnd::End);
	FZoneLaneTagChange Closed;
	Closed.Added = FZoneGraphTagMask(TestClosedTag);
	Network.SetLaneTags(Lane, Closed);

	// The curve stays where it is, also after the pieces are joined again
	const FVector Middle = Network.FindRoad(Road)->Points[0].Position;
	TestFalse(TEXT("No room for the gap"), Network.SplitRoad(Road, 0, 0.5f, 3000.0f).IsValid());
	const FZoneRoadId Second = Network.SplitRoad(Road, 0, 0.5f, 0.0f);
	if (!TestTrue(TEXT("Split"), Second.IsValid()))
	{
		return false;
	}
	TestTrue(TEXT("Start did not move"), Network.FindRoad(Road)->Points[0].Position == Middle);
	TestTrue(TEXT("The parts meet"), Network.FindRoad(Road)->Points.Last().Position == Network.FindRoad(Second)->Points[0].Position);
	TestTrue(TEXT("The junction follows to the second part"), Network.FindRoad(Junction)->Entries[0].Road == FZoneRoadEndRef(Second, EZoneRoadEnd::End));
	TestEqual(TEXT("The entry keeps its id"), Network.FindRoad(Junction)->Entries[0].Id, FarEntry);
	FZoneLaneKey SecondLane = Lane;
	SecondLane.Road = Second;
	TestTrue(TEXT("The lane is closed in the second part"), Network.GetLaneTags(SecondLane) == Closed);

	Network.SetLaneTags(SecondLane, FZoneLaneTagChange());
	TestFalse(TEXT("Closed and open lanes do not merge"), Network.MergeRoads(Road, Second));
	Network.SetLaneTags(SecondLane, Closed);
	TestTrue(TEXT("Merge"), Network.MergeRoads(Road, Second));
	TestTrue(TEXT("The junction follows back"), Network.FindRoad(Junction)->Entries[0].Road == FZoneRoadEndRef(Road, EZoneRoadEnd::End));
	TestNull(TEXT("The second part is gone"), Network.FindRoad(Second));

	// Prepending: the second road ends where the first begins
	const FZoneRoadId Before = Network.CreateRoad(Street, MakeLine(FVector(-2000, 0, 0), FVector(0, 0, 0)));
	Network.SetLaneTags(Lane, FZoneLaneTagChange());
	TestTrue(TEXT("Merge at the start"), Network.MergeRoads(Road, Before));
	TestTrue(TEXT("Starts at the other road"), Network.FindRoad(Road)->Points[0].Position == FVector(-2000, 0, 0));

	// A junction follows its roads
	Network.SetRoadPoints(Side, MakeLine(FVector(4000, 800, 0), FVector(4000, 3000, 0)));
	TestTrue(TEXT("The entry moved"), Network.FindRoad(Junction)->Entries[1].Position == FVector(4000, 800, 0));
	TestTrue(TEXT("Looks into the junction"), Network.FindRoad(Junction)->Entries[1].Forward.Equals(FVector(0, -1, 0)));
	Network.DestroyRoad(Side);
	TestEqual(TEXT("The entry is gone"), Network.FindRoad(Junction)->Entries.Num(), 1);

	// A cut exactly on a point
	const FZoneRoadId Long = Network.CreateRoad(Street, FZoneRoadNetwork::MakeSmoothPoints({FVector(0, 9000, 0), FVector(1000, 9000, 0), FVector(2000, 9500, 0)}));
	const FZoneRoadId LongSecond = Network.SplitRoad(Long, 0, 1.0f, 0.0f);
	TestTrue(TEXT("Cut on a point"), LongSecond.IsValid() && Network.FindRoad(Long)->Points.Num() == 2 && Network.FindRoad(LongSecond)->Points.Num() == 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FZoneRoadSnappingTest, "ZoneGraphRegions.Snapping", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FZoneRoadSnappingTest::RunTest(const FString& Parameters)
{
	using namespace UE::ZoneGraphRegions::Tests;
	const FSettingsScope SettingsScope;

	const auto CountLinks = [](const FZoneRoadNetwork& Network)
	{
		int32 Count = 0;
		for (const TPair<FString, FLane>& Lane : BuildAll(Network, 0.0).GetLanes())
		{
			for (const FString& Link : Lane.Value.Links)
			{
				Count += Link.EndsWith(TEXT(" 1 0")) ? 1 : 0; // outgoing
			}
		}
		return Count;
	};

	{
		FZoneRoadNetwork Network;
		Network.CreateRoad(MakeStreet(), MakeLine(FVector(0, 0, 0), FVector(2000, 0, 0)));
		Network.CreateRoad(MakeStreet(), MakeLine(FVector(2010, 8, 0), FVector(4000, 100, 0)));
		TestEqual(TEXT("Ends that nearly meet are joined"), CountLinks(Network), 4);
	}
	{
		FZoneRoadNetwork Network;
		Network.CreateRoad(MakeStreet(), MakeLine(FVector(0, 0, 0), FVector(2000, 0, 0)));
		Network.CreateRoad(MakeStreet(), MakeLine(FVector(4000, 0, 0), FVector(2010, 0, 0)));
		TestEqual(TEXT("A symmetrical profile also joins end to end"), CountLinks(Network), 4);
	}
	{
		FZoneRoadNetwork Network;
		Network.CreateRoad(MakeOneWay(), MakeLine(FVector(0, 0, 0), FVector(2000, 0, 0)));
		Network.CreateRoad(MakeOneWay(), MakeLine(FVector(4000, 0, 0), FVector(2010, 0, 0)));
		TestEqual(TEXT("One way roads do not join head on"), CountLinks(Network), 0);
	}
	{
		FZoneRoadNetwork Network;
		Network.CreateRoad(MakeStreet(), MakeLine(FVector(0, 0, 0), FVector(2000, 0, 0)));
		Network.CreateRoad(MakeStreet(), MakeLine(FVector(2010, 0, 0), FVector(3000, 1500, 0)));
		TestEqual(TEXT("Too sharp an angle needs a junction"), CountLinks(Network), 0);
	}
	{
		// A side road from the middle of another road, like in the documentation
		FZoneRoadNetwork Network;
		const FZoneRoadId Main = Network.CreateRoad(MakeStreet(), FZoneRoadNetwork::MakeSmoothPoints({FVector(0, 0, 0), FVector(2000, 100, 0), FVector(5000, 0, 0)}));
		FZoneRoadId Hit;
		int32 Segment = 0;
		float Time = 0.0f;
		FVector Nearest;
		TestTrue(TEXT("Nearest road"), Network.FindNearestRoad(FVector(3000, 300, 0), 500.0, Hit, Segment, Time, Nearest) && Hit == Main && Segment == 1);
		const FZoneRoadId Second = Network.SplitRoad(Main, Segment, Time, 400.0f);
		const FZoneRoadId Side = Network.CreateRoad(MakeStreet(), MakeLine(Nearest + FVector(0, 400, 0), Nearest + FVector(0, 3000, 0)));
		const FZoneRoadId Junction = Network.CreateJunction({FZoneRoadEndRef(Main, EZoneRoadEnd::End), FZoneRoadEndRef(Second, EZoneRoadEnd::Start), FZoneRoadEndRef(Side, EZoneRoadEnd::Start)});
		TSet<int64> Before, After;
		for (const TPair<FString, FLane>& Lane : BuildAll(Network, 0.0).GetLanes())
		{
			if (FCString::Atoi64(*Lane.Key) == Junction.Value)
			{
				for (const FString& Link : Lane.Value.Links)
				{
					if (Link.EndsWith(TEXT(" 1 0")))
					{
						After.Add(FCString::Atoi64(*Link));
					}
					else if (Link.EndsWith(TEXT(" 2 0")))
					{
						Before.Add(FCString::Atoi64(*Link));
					}
				}
			}
		}
		TestTrue(TEXT("The junction joins all three roads both ways"), Before.Num() == 3 && After.Num() == 3 && Before.Contains(Side.Value) && After.Contains(Second.Value));
	}
	{
		// A ring of one road
		FZoneRoadNetwork Network;
		Network.CreateRoad(MakeStreet(), {FZoneRoadPoint(FVector::ZeroVector, FVector::ZeroVector, FVector(3000, 0, 0)), FZoneRoadPoint(FVector(0, 3000, 0), FVector(3000, 0, 0), FVector(-3000, 0, 0)),
			FZoneRoadPoint(FVector::ZeroVector, FVector(-3000, 0, 0), FVector::ZeroVector)});
		TestEqual(TEXT("A ring goes on into itself"), CountLinks(Network), 4);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FZoneGraphPartialBuildTest, "ZoneGraphRegions.PartialEqualsFull", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FZoneGraphPartialBuildTest::RunTest(const FString& Parameters)
{
	using namespace UE::ZoneGraphRegions::Tests;
	const FSettingsScope SettingsScope;

	FTown Town(6);
	FZoneRoadNetwork& Network = Town.Network;
	FZoneGraphRegionBuilder Builder;
	FGraph Graph;
	Graph.Apply(Builder.Build(TakeInput(Network)));
	if (!TestSameLanes(*this, TEXT("Several regions against one"), Graph, BuildAll(Network, 0.0)))
	{
		return false;
	}
	TestTrue(TEXT("There are several regions"), Graph.Regions.Num() > 4);

	constexpr int32 NumEdits = 400;
	FRandomStream Random(1234);
	int32 NumTessellated = 0;
	int32 NumRegions = 0;
	int32 NumLinks = 0;
	for (int32 Edit = 0; Edit < NumEdits; ++Edit)
	{
		// Sometimes several edits come together
		TStringBuilder<256> What;
		for (int32 Repeat = Random.RandRange(1, 3); Repeat > 0; --Repeat)
		{
			const TArray<FZoneRoadId> Roads = Town.GetIds(EZoneRoadType::Road);
			const FZoneRoadId Road = Roads[Random.RandHelper(Roads.Num())];
			const TArray<FZoneRoadId> Junctions = Town.GetIds(EZoneRoadType::Junction);
			const int32 Kind = Random.RandHelper(11);
			What.Appendf(TEXT("%d on %lld, "), Kind, Road.Value);
			switch (Kind)
			{
			case 0: // bend it
			{
				TArray<FZoneRoadPoint> Points = Network.FindRoad(Road)->Points;
				Points[0].OutControl += FVector(Random.FRandRange(-300.0f, 300.0f), Random.FRandRange(-300.0f, 300.0f), Random.FRandRange(-50.0f, 50.0f));
				Network.SetRoadPoints(Road, Points);
				break;
			}
			case 1: // move an end, near enough to snap or not
			{
				TArray<FZoneRoadPoint> Points = Network.FindRoad(Road)->Points;
				Points.Last().Position += FVector(Random.FRandRange(-30.0f, 30.0f), Random.FRandRange(-30.0f, 30.0f), 0.0f);
				Network.SetRoadPoints(Road, Points);
				break;
			}
			case 2:
				if (Roads.Num() > 20)
				{
					Network.DestroyRoad(Road);
				}
				break;
			case 3: // anywhere, also over several regions
			{
				const FVector Start(Random.FRandRange(0.0f, 15000.0f), Random.FRandRange(0.0f, 15000.0f), 0.0f);
				Network.CreateRoad(MakeStreet(), MakeLine(Start, Start + Random.VRand().GetSafeNormal2D() * Random.FRandRange(500.0f, 9000.0f), 300.0));
				break;
			}
			case 4:
				Network.SplitRoad(Road, 0, Random.FRand(), Random.RandHelper(2) * 5.0f);
				break;
			case 5: // continues where the road ends
			{
				const FZoneRoad Old = *Network.FindRoad(Road);
				const FVector End = Old.Points.Last().Position;
				const FVector Gap(Random.FRandRange(-20.0f, 20.0f), Random.FRandRange(-20.0f, 20.0f), 0.0f);
				Network.CreateRoad(Old.Profile, MakeLine(End + Gap, End + Gap + Old.GetForward(EZoneRoadEnd::End) * 2500.0));
				break;
			}
			case 6:
			{
				FZoneLaneKey Lane;
				Lane.Road = Road;
				Lane.EndEntry = static_cast<int32>(EZoneRoadEnd::End);
				FZoneLaneTagChange Change = Network.GetLaneTags(Lane);
				Change.Added = Change.Added == FZoneGraphTagMask::None ? FZoneGraphTagMask(TestClosedTag) : FZoneGraphTagMask::None;
				Network.SetLaneTags(Lane, Change);
				break;
			}
			case 7:
				Network.SetRoadProfile(Road, Network.FindRoad(Road)->Profile == FZoneLaneProfileRef(MakeStreet()) ? MakeOneWay() : MakeStreet());
				break;
			case 8:
				if (Network.FindProfile(Network.FindRoad(Road)->Profile)->Lanes.Num() < 12)
				{
					Network.AddLane(Road, 0, Random.RandHelper(2) == 0 ? EZoneRoadSide::Left : EZoneRoadSide::Right);
				}
				break;
			case 9:
				Network.RemoveLane(Road, Random.RandHelper(Network.FindProfile(Network.FindRoad(Road)->Profile)->Lanes.Num()));
				break;
			default: // to the region of another place, or back
				if (Network.FindRoad(Road)->bHasRegionAnchor)
				{
					Network.ClearRegionAnchor(Road);
				}
				else
				{
					Network.SetRegionAnchor(Road, FVector(Random.FRandRange(0.0f, 15000.0f), Random.FRandRange(0.0f, 15000.0f), 0.0f));
				}
				break;
			}
			if (Random.RandHelper(20) == 0 && !Junctions.IsEmpty())
			{
				Network.DestroyRoad(Junctions[Random.RandHelper(Junctions.Num())]);
			}
		}

		// Now and then the region size changes, which needs a full rebuild
		FZoneGraphRegionBuildInput Input = TakeInput(Network, TestRegionSize * (1 + (Edit + 50) / 100 % 3));
		Input.bRebuildAll = Edit % 100 == 50;
		FZoneGraphRegionBuildResult Result = Builder.Build(Input);
		NumTessellated += Result.Stats.TessellatedRoads;
		NumRegions += Result.Stats.BuiltRegions;
		Graph.Apply(MoveTemp(Result));

		const FGraph Full = BuildAll(Network, 0.0);
		if (!TestSameLanes(*this, *FString::Printf(TEXT("Edit %d (%s)"), Edit, What.ToString()), Graph, Full) || !Graph.CheckPortals(*this))
		{
			return false;
		}
		if (Edit == NumEdits - 1)
		{
			for (const TPair<FString, FLane>& Lane : Full.GetLanes())
			{
				NumLinks += Lane.Value.Links.Num();
			}
		}
	}
	AddInfo(FString::Printf(TEXT("%d edits: %.1f roads tessellated and %.1f regions built for each, %d roads, %d regions, %d links at the end"),
		NumEdits, static_cast<float>(NumTessellated) / NumEdits, static_cast<float>(NumRegions) / NumEdits, Network.GetRoads().Num(), Graph.Regions.Num(), NumLinks));

	// Nothing may be left behind
	for (const EZoneRoadType Type : {EZoneRoadType::Junction, EZoneRoadType::Road})
	{
		for (const FZoneRoadId Id : Town.GetIds(Type))
		{
			Network.DestroyRoad(Id);
		}
	}
	Graph.Apply(Builder.Build(TakeInput(Network)));
	TestEqual(TEXT("No regions without roads"), Graph.Regions.Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FZoneGraphLocalBuildTest, "ZoneGraphRegions.OnlyWhatChanged", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FZoneGraphLocalBuildTest::RunTest(const FString& Parameters)
{
	using namespace UE::ZoneGraphRegions::Tests;
	const FSettingsScope SettingsScope;

	FTown Town(40);
	FZoneGraphRegionBuilder Builder;
	FGraph Graph;
	FZoneGraphRegionBuildResult First = Builder.Build(TakeInput(Town.Network, 12800.0));
	int32 NumLanes = 0;
	for (const FZoneGraphBuiltRegion& Region : First.Regions)
	{
		NumLanes += Region.Table.LaneKeys.Num();
	}
	AddInfo(FString::Printf(TEXT("%d roads and junctions, %d lanes, %d regions: first build %.1f ms"), Town.Network.GetRoads().Num(), NumLanes, First.Regions.Num(), First.Stats.Milliseconds));

	const auto BuildAgain = [&](const TCHAR* What, const int32 MaxRoads, const int32 MaxRegions)
	{
		const FZoneGraphRegionBuildResult Result = Builder.Build(TakeInput(Town.Network, 12800.0));
		AddInfo(FString::Printf(TEXT("%s: %d roads tessellated, %d regions, %.2f ms"), What, Result.Stats.TessellatedRoads, Result.Stats.BuiltRegions, Result.Stats.Milliseconds));
		TestTrue(FString::Printf(TEXT("%s: roads"), What), Result.Stats.TessellatedRoads <= MaxRoads);
		TestTrue(FString::Printf(TEXT("%s: regions"), What), Result.Stats.BuiltRegions <= MaxRegions);
	};
	BuildAgain(TEXT("Nothing changed"), 0, 0);

	const FZoneRoadId Road = Town.GetIds(EZoneRoadType::Road)[1500];
	TArray<FZoneRoadPoint> Points = Town.Network.FindRoad(Road)->Points;
	const FVector End = Points.Last().Position;
	Points.Last().Position += FVector(0, 0, 40);
	Town.Network.SetRoadPoints(Road, Points);
	BuildAgain(TEXT("One road and its junction moved"), 2, 4);

	Town.Network.SetRoadPoints(Road, Town.Network.FindRoad(Road)->Points);
	BuildAgain(TEXT("Set to the same points"), 0, 0);

	FZoneLaneKey Lane;
	Lane.Road = Road;
	Lane.EndEntry = static_cast<int32>(EZoneRoadEnd::End);
	FZoneLaneTagChange Closed;
	Closed.Added = FZoneGraphTagMask(TestClosedTag);
	Town.Network.SetLaneTags(Lane, Closed);
	BuildAgain(TEXT("One lane closed"), 0, 4);

	Town.Network.CreateRoad(MakeStreet(), MakeLine(End + FVector(300, 300, 0), End + FVector(32300, 300, 0)));
	BuildAgain(TEXT("A road of 320 m"), 1, 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FZoneGraphPublishTest, "ZoneGraphRegions.Publish", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FZoneGraphPublishTest::RunTest(const FString& Parameters)
{
	using namespace UE::ZoneGraphRegions::Tests;
	const FSettingsScope SettingsScope;

	UZoneGraphRegionsSettings* Settings = GetMutableDefault<UZoneGraphRegionsSettings>();
	const TGuardValue<double> SizeGuard(Settings->RegionSize, TestRegionSize);
	const TGuardValue<FZoneGraphTag> PortalGuard(Settings->PortalTag, TestPortalTag);
	const TGuardValue<FZoneGraphTag> ClosedGuard(Settings->ClosedLaneTag, TestClosedTag);

	FTestWorldWrapper WorldWrapper;
	if (!TestTrue(TEXT("World"), WorldWrapper.CreateTestWorld(EWorldType::Game)))
	{
		return false;
	}
	WorldWrapper.BeginPlayInTestWorld();
	UWorld* World = WorldWrapper.GetTestWorld();
	UZoneGraphRegionSubsystem* Subsystem = World->GetSubsystem<UZoneGraphRegionSubsystem>();
	UZoneGraphSubsystem* ZoneGraph = World->GetSubsystem<UZoneGraphSubsystem>();
	if (!TestNotNull(TEXT("Region subsystem"), Subsystem) || !TestNotNull(TEXT("ZoneGraph subsystem"), ZoneGraph))
	{
		return false;
	}

	// Two roads in two regions
	const FZoneRoadId A = Subsystem->CreateRoad(MakeStreet(), MakeLine(FVector(1000, 1000, 0), FVector(5000, 1000, 0)), FZoneGraphTagMask::None);
	const FZoneRoadId B = Subsystem->CreateRoad(MakeStreet(), MakeLine(FVector(5000, 1000, 0), FVector(9000, 1000, 0)), FZoneGraphTagMask::None);
	int32 NumPublished = 0;
	EZoneLaneFate Fate = EZoneLaneFate::Untouched;
	FZoneGraphLaneHandle Watched;
	const FDelegateHandle Handle = Subsystem->OnPublished.AddLambda([&](const FZoneGraphRegionPublish& Publish)
	{
		++NumPublished;
		Fate = Publish.FindLane(Watched, Watched);
	});

	// In the background, while the world ticks
	for (int32 Frame = 0; Frame < 2000 && Subsystem->IsBuilding(); ++Frame)
	{
		WorldWrapper.TickTestWorld();
		FPlatformProcess::Sleep(0.001f);
	}
	TestEqual(TEXT("Published once"), NumPublished, 1);

	FZoneLaneKey LaneA;
	LaneA.Road = A;
	LaneA.EndEntry = static_cast<int32>(EZoneRoadEnd::End);
	FZoneLaneKey LaneB = LaneA;
	LaneB.Road = B;
	Watched = Subsystem->FindLane(LaneA);
	const FZoneGraphLaneHandle OtherLane = Subsystem->FindLane(LaneB);
	if (!TestTrue(TEXT("Lanes are found"), ZoneGraph->IsLaneValid(Watched) && ZoneGraph->IsLaneValid(OtherLane)))
	{
		return false;
	}
	TestTrue(TEXT("In different regions"), Watched.DataHandle != OtherLane.DataHandle);
	TestTrue(TEXT("Key of a handle"), Subsystem->GetLaneKey(Watched) == LaneA);

	// From one region to the next, with the queries of the engine
	const auto Continue = [&](const FZoneGraphLaneHandle From, FZoneGraphLaneHandle& OutTo, float& OutDistance, FZoneGraphTagMask& OutTags)
	{
		const FZoneGraphStorage* Storage = ZoneGraph->GetZoneGraphStorage(From.DataHandle);
		TArray<FZoneGraphLinkedLane> Links;
		UE::ZoneGraph::Query::GetLinkedLanes(*Storage, From, EZoneLaneLinkType::Outgoing, EZoneLaneLinkFlags::All, EZoneLaneLinkFlags::None, Links);
		if (Links.Num() != 1)
		{
			return false;
		}
		OutTo = Links[0].DestLane;
		UE::ZoneGraph::Query::GetLaneTags(*Storage, OutTo, OutTags);
		float Length = 0.0f;
		return Subsystem->ResolvePortal(OutTo, OutDistance, Length) && FMath::IsNearlyEqual(Length, 4000.0f, 1.0f);
	};
	FZoneGraphLaneHandle Next;
	float Distance = 25.0f;
	FZoneGraphTagMask Tags;
	TestTrue(TEXT("One link to a portal"), Continue(Watched, Next, Distance, Tags));
	TestTrue(TEXT("The portal leads to the other road"), Next == OtherLane);
	TestEqual(TEXT("The distance counts from the start of the lane"), Distance, 25.0f);
	TestTrue(TEXT("The portal is marked"), Tags.Contains(TestPortalTag) && Tags.Contains(WalkTag));

	// Portals are not found if the filter leaves them out
	FZoneGraphTagFilter Filter;
	Filter.NotTags = FZoneGraphTagMask(TestPortalTag);
	FZoneGraphLaneLocation Location;
	float DistanceSquared = 0.0f;
	TestTrue(TEXT("Nearest lane"), ZoneGraph->FindNearestLane(FBox::BuildAABB(FVector(5050, 1000, 0), FVector(300)), Filter, Location, DistanceSquared));
	TestTrue(TEXT("Nearest lane is a real one"), Subsystem->GetLaneKey(Location.LaneHandle).Road == B && !Subsystem->FindPortal(Location.LaneHandle));

	// A lane closed in the next region is closed for agents that come from this one
	Subsystem->SetLaneClosed(LaneB, true);
	Subsystem->Flush();
	TestTrue(TEXT("The lane was only given a new handle"), Fate == EZoneLaneFate::Kept && Watched == Subsystem->FindLane(LaneA));
	TestTrue(TEXT("Still linked"), Continue(Watched, Next, Distance, Tags));
	TestTrue(TEXT("The portal is closed too"), Tags.Contains(TestClosedTag));

	Subsystem->SetRoadPoints(A, MakeLine(FVector(1000, 1000, 0), FVector(5000, 1000, 0), 300.0));
	Subsystem->Flush();
	TestTrue(TEXT("The lane changed"), Fate == EZoneLaneFate::Changed && Watched == Subsystem->FindLane(LaneA));

	// Save and load
	const FZoneRoadNetwork Saved = Subsystem->GetNetworkCopy();
	const FZoneGraphLaneHandle BeforeLoad = Watched;
	Subsystem->SetNetwork(Saved);
	Subsystem->Flush();
	TestTrue(TEXT("Loading the same roads changes nothing"), Subsystem->FindLane(LaneA) == BeforeLoad);

	Subsystem->DestroyRoad(A);
	Subsystem->Flush();
	TestTrue(TEXT("The lane is gone"), Fate == EZoneLaneFate::Removed && !Watched.IsValid() && !Subsystem->FindLane(LaneA).IsValid());
	Subsystem->SetNetwork(Saved);
	Subsystem->Flush();
	TestTrue(TEXT("Loading brings it back"), ZoneGraph->IsLaneValid(Subsystem->FindLane(LaneA)));

	// More publishes than a slot of the ZoneGraph subsystem allows: it would stop the game
	const FZoneGraphLaneHandle Old = Subsystem->FindLane(LaneA);
	AZoneGraphData* Data = const_cast<AZoneGraphData*>(ZoneGraph->GetZoneGraphData(Old.DataHandle));
	Subsystem->OnPublished.Remove(Handle);
	const FZoneRoadId Spare = Subsystem->CreateRoad(MakeStreet(), MakeLine(FVector(1000, 3000, 0), FVector(4000, 3000, 0)), FZoneGraphTagMask::None);
	Subsystem->CreateRoad(MakeStreet(), MakeLine(FVector(-9000, -9000, 0), FVector(-7000, -9000, 0)), FZoneGraphTagMask::None);
	Subsystem->Flush();
	for (const FZoneLaneKey& Lane : {LaneA, LaneB})
	{
		TestTrue(TEXT("Lanes are still found after a region was added"), Subsystem->GetLaneKey(Subsystem->FindLane(Lane)) == Lane);
	}

	constexpr int32 NumPublishes = 66000;
	int32 NumFailed = 0;
	for (int32 Index = 0; Index < NumPublishes; ++Index)
	{
		Subsystem->SetRoadPoints(Spare, MakeLine(FVector(1000, 3000, 0), FVector(4000, 3000 + Index % 2, 0)));
		Subsystem->Flush();
		NumFailed += ZoneGraph->IsLaneValid(Subsystem->FindLane(LaneA)) ? 0 : 1;
	}
	TestEqual(TEXT("Every publish worked"), NumFailed, 0);
	TestTrue(TEXT("The worn out slot was given up"), Subsystem->FindLane(LaneA).DataHandle.Index != Old.DataHandle.Index);
	TestTrue(TEXT("With the same actor"), ZoneGraph->GetZoneGraphData(Subsystem->FindLane(LaneA).DataHandle) == Data);

	// Leave while something is being built
	Subsystem->DestroyRoad(Spare);
	WorldWrapper.TickTestWorld();
	WorldWrapper.DestroyTestWorld(true);
	return true;
}

namespace UE::ZoneGraphRegions::Tests
{
/** A crossing with four openings around a place, as a designer makes it. Openings: 0 east, 1 north, 2 west, 3 south. */
static FZoneRoad MakeLevelCrossing(const FVector& Center, const double Radius = 600.0)
{
	FZoneRoad Crossing;
	Crossing.Type = EZoneRoadType::Junction;
	Crossing.Source = FGuid::NewGuid();
	for (const FVector& Direction : {FVector(1, 0, 0), FVector(0, 1, 0), FVector(-1, 0, 0), FVector(0, -1, 0)})
	{
		FZoneRoadJunctionEntry& Entry = Crossing.Entries.AddDefaulted_GetRef();
		Entry.Id = Crossing.NextEntryId++;
		Entry.bOpening = true;
		Entry.Position = Center + Direction * Radius;
		Entry.Forward = -Direction;
		Entry.Profile = MakeStreet();
	}
	return Crossing;
}

static FZoneRoad MakeLevelRoad(const FVector& Start, const FVector& End)
{
	FZoneRoad Road;
	Road.Source = FGuid::NewGuid();
	Road.Profile = MakeStreet();
	Road.Points = MakeLine(Start, End);
	return Road;
}

/** @return true if an agent can walk from one road to another, following only links in its direction of travel. */
static bool CanWalk(const FZoneRoadNetwork& Network, const FZoneRoadId From, const FZoneRoadId To)
{
	const TMap<FString, FLane> Lanes = BuildAll(Network, TestRegionSize).GetLanes();
	const FString FromPrefix = FString::Printf(TEXT("%lld:"), From.Value);
	const FString ToPrefix = FString::Printf(TEXT("%lld:"), To.Value);
	TArray<FString> Open;
	TSet<FString> Seen;
	for (const TPair<FString, FLane>& Lane : Lanes)
	{
		if (Lane.Key.StartsWith(FromPrefix))
		{
			Open.Add(Lane.Key);
		}
	}
	while (!Open.IsEmpty())
	{
		const FString Key = Open.Pop();
		if (Key.StartsWith(ToPrefix))
		{
			return true;
		}
		if (Seen.Contains(Key))
		{
			continue;
		}
		Seen.Add(Key);
		for (const FString& Link : Lanes[Key].Links)
		{
			FString Dest, Rest;
			if (Link.Split(TEXT(" "), &Dest, &Rest) && Rest.StartsWith(FString::FromInt(static_cast<int32>(EZoneLaneLinkType::Outgoing)) + TEXT(" ")))
			{
				Open.Add(Dest);
			}
		}
	}
	return false;
}

static int32 CountLanes(const FZoneRoadNetwork& Network, const FZoneRoadId Road)
{
	int32 Count = 0;
	for (const TPair<FString, FLane>& Lane : BuildAll(Network, TestRegionSize).GetLanes())
	{
		Count += Lane.Key.StartsWith(FString::Printf(TEXT("%lld:"), Road.Value)) ? 1 : 0;
	}
	return Count;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FZoneRoadConnectTest, "ZoneGraphRegions.Connect", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FZoneRoadConnectTest::RunTest(const FString& Parameters)
{
	using namespace UE::ZoneGraphRegions::Tests;
	const FSettingsScope SettingsScope;
	const FZoneLaneProfileRef Street(MakeStreet());
	const FZoneRoadConnectOptions Options;
	bool bStart = false;
	bool bEnd = false;

	// An unfinished level: a crossing with one road to the west and three openings
	FZoneRoadNetwork Level;
	const FZoneRoadId LevelWest = Level.AddRoad(MakeLevelRoad(FVector(-5000, 0, 0), FVector(-600, 0, 0)));
	FZoneRoad LevelCrossing = MakeLevelCrossing(FVector::ZeroVector);
	LevelCrossing.Entries[2].Road = FZoneRoadEndRef(LevelWest, EZoneRoadEnd::End);
	LevelCrossing.Entries[2].Position.Y += 30.0; // shapes only have to be near each other
	const FGuid CrossingSource = LevelCrossing.Source;
	Level.AddRoad(LevelCrossing);

	FZoneRoadNetwork Network;
	Network.CreateRoad(Street, MakeLine(FVector(0, 20000, 0), FVector(3000, 20000, 0))); // so that the ids differ from those in the level
	const FGuid LevelId = FGuid::NewGuid();
	TestEqual(TEXT("Roads of the level"), Network.AddLevelRoads(Level, FTransform::Identity, LevelId), 2);
	TestEqual(TEXT("Only once"), Network.AddLevelRoads(Level, FTransform::Identity, LevelId), 0);
	const FZoneRoadId West = Network.FindRoadsOfSource(Level.FindRoad(LevelWest)->Source)[0];
	const FZoneRoadId Crossing = Network.FindRoadsOfSource(CrossingSource)[0];
	TestTrue(TEXT("The crossing knows its road"), Network.FindRoad(Crossing)->Entries[2].Road == FZoneRoadEndRef(West, EZoneRoadEnd::End));
	TestTrue(TEXT("Exactly at its end"), Network.FindRoad(Crossing)->Entries[2].Position == Network.FindRoad(West)->Points.Last().Position);
	TestEqual(TEXT("One road alone has no way through"), CountLanes(Network, Crossing), 0);

	// Into an opening, from a bit off
	const FZoneRoadId East = Network.CreateConnectedRoad(Street, MakeLine(FVector(5000, 300, 0), FVector(900, 200, 0)), FZoneGraphTagMask::None, Options, bStart, bEnd);
	TestTrue(TEXT("Only the end is connected"), !bStart && bEnd);
	TestTrue(TEXT("The opening is used"), Network.FindRoad(Crossing)->Entries[0].Road == FZoneRoadEndRef(East, EZoneRoadEnd::End));
	TestTrue(TEXT("The road was moved to it"), Network.FindRoad(East)->Points.Last().Position.Equals(FVector(600, 0, 0)));
	TestTrue(TEXT("There and back"), CanWalk(Network, West, East) && CanWalk(Network, East, West));

	// Aimed at the middle of the crossing: takes the opening on its side
	const FZoneRoadId North = Network.CreateConnectedRoad(Street, MakeLine(FVector(200, 5000, 0), FVector(0, 0, 0)), FZoneGraphTagMask::None, Options, bStart, bEnd);
	TestTrue(TEXT("The north opening"), bEnd && Network.FindRoad(Crossing)->Entries[1].Road == FZoneRoadEndRef(North, EZoneRoadEnd::End));

	// The player removes a road the designer made and builds another there
	const FZoneRoadNetwork BeforeRemoval = Network;
	TestTrue(TEXT("Remove a level road"), Network.DestroyRoad(West));
	TestTrue(TEXT("Its opening is free again"), Network.FindRoad(Crossing)->Entries.Num() == 4 && Network.FindRoad(Crossing)->Entries[2].IsOpen());
	TestTrue(TEXT("The others still go through"), CanWalk(Network, East, North));
	TestEqual(TEXT("It does not come back with the level"), Network.AddLevelRoads(Level, FTransform::Identity, LevelId), 0);
	const FZoneRoadId NewWest = Network.CreateConnectedRoad(Street, MakeLine(FVector(-700, 0, 0), FVector(-5000, -900, 0)), FZoneGraphTagMask::None, Options, bStart, bEnd);
	TestTrue(TEXT("A new road in its place"), bStart && CanWalk(Network, NewWest, East) && CanWalk(Network, East, NewWest));

	// The same level at another place is another set of roads
	TestEqual(TEXT("Second instance"), Network.AddLevelRoads(Level, FTransform(FRotator(0, 90, 0), FVector(0, -30000, 0)), FGuid::NewGuid()), 2);
	const TArray<FZoneRoadId> Moved = Network.FindRoadsOfSource(FZoneRoadNetwork::GetPlacedSource(CrossingSource, FTransform(FVector(0, -30000, 0))));
	TestTrue(TEXT("It is turned and moved"), Moved.Num() == 1 && Network.FindRoad(Moved[0])->Entries[0].Position.Equals(FVector(0, -29400, 0), 0.1));

	// The middle of a level road
	Network = BeforeRemoval;
	const FZoneRoadId Side = Network.CreateConnectedRoad(Street, MakeLine(FVector(-3000, 4000, 0), FVector(-3000, 300, 0)), FZoneGraphTagMask::None, Options, bStart, bEnd);
	TestTrue(TEXT("Connected to the middle"), bEnd);
	const TArray<FZoneRoadId> Parts = Network.FindRoadsOfSource(Level.FindRoad(LevelWest)->Source);
	if (TestEqual(TEXT("The level road was split"), Parts.Num(), 2))
	{
		TestTrue(TEXT("From the side road both ways"), CanWalk(Network, Side, East) && CanWalk(Network, East, Side) && CanWalk(Network, Side, Parts[0]) && CanWalk(Network, Parts[0], Side));
		TestTrue(TEXT("Still straight on"), CanWalk(Network, Parts[0], Parts[1]) && CanWalk(Network, Parts[1], Parts[0]));
	}
	const FZoneRoadId Fourth = Network.CreateConnectedRoad(Street, MakeLine(FVector(-3000, -4000, 0), FVector(-3000, -200, 0)), FZoneGraphTagMask::None, Options, bStart, bEnd);
	TestTrue(TEXT("A fourth road in that junction"), bEnd && Network.FindJunctionOf(FZoneRoadEndRef(Fourth, EZoneRoadEnd::End)) == Network.FindJunctionOf(FZoneRoadEndRef(Side, EZoneRoadEnd::End)));
	TestTrue(TEXT("Across"), CanWalk(Network, Side, Fourth) && CanWalk(Network, Fourth, Side));

	// A loose end: straight on without a junction, round a corner with one
	const FZoneRoadId Ahead = Network.CreateConnectedRoad(Street, MakeLine(FVector(-5100, 50, 0), FVector(-9000, 0, 0)), FZoneGraphTagMask::None, Options, bStart, bEnd);
	TestTrue(TEXT("Goes on"), bStart && !Network.FindJunctionOf(FZoneRoadEndRef(Ahead, EZoneRoadEnd::Start)).IsValid() && CanWalk(Network, Ahead, East) && CanWalk(Network, East, Ahead));
	const FZoneRoadId Corner = Network.CreateConnectedRoad(Street, MakeLine(FVector(-9000, 100, 0), FVector(-9000, 4000, 0)), FZoneGraphTagMask::None, Options, bStart, bEnd);
	TestTrue(TEXT("Round the corner"), bStart && Network.FindJunctionOf(FZoneRoadEndRef(Corner, EZoneRoadEnd::Start)).IsValid() && CanWalk(Network, Corner, East) && CanWalk(Network, East, Corner));

	// Where two roads continue each other, a third makes a junction of all
	const FZoneRoadId Third = Network.CreateConnectedRoad(Street, MakeLine(FVector(-5000, -4000, 0), FVector(-5000, -100, 0)), FZoneGraphTagMask::None, Options, bStart, bEnd);
	TestTrue(TEXT("Third road at a joint"), bEnd && CanWalk(Network, Third, Ahead) && CanWalk(Network, Third, East) && CanWalk(Network, Ahead, East));

	// What does not fit leaves everything as it was
	const FZoneRoadNetwork Finished = Network;
	const auto IsUnchanged = [&](const FZoneRoadNetwork& Before)
	{
		return FZoneRoadNetwork::StaticStruct()->CompareScriptStruct(&Before, &Network, PPF_None);
	};
	FZoneRoadConnectOptions Far;
	Far.MaxDistance = 1500.0;
	FZoneRoadPlan Plan;
	const auto Draw = [&](const FVector& Start, const EZoneRoadConnectionType StartType, const FVector& End, const EZoneRoadConnectionType EndType, const FZoneRoadConnectOptions& DrawOptions = FZoneRoadConnectOptions())
	{
		FZoneRoadDrawing Drawing;
		Drawing.Points = MakeLine(Start, End);
		Drawing.Profile = Street;
		const FZoneRoadPlanner Planner(Network, {Start, End}, DrawOptions);
		for (const EZoneRoadEnd DrawnEnd : {EZoneRoadEnd::Start, EZoneRoadEnd::End})
		{
			const bool bAtStart = DrawnEnd == EZoneRoadEnd::Start;
			const EZoneRoadConnectionType Type = bAtStart ? StartType : EndType;
			const TArray<FZoneRoadConnection> Found = Planner.FindConnections(Drawing, DrawnEnd);
			const FZoneRoadConnection* Option = Found.FindByPredicate([Type](const FZoneRoadConnection& Other) { return Other.Type == Type; });
			if (!Option)
			{
				AddError(FString::Printf(TEXT("No option %s from %s to %s"), *UEnum::GetValueAsString(Type), *Start.ToString(), *End.ToString()));
				continue;
			}
			(bAtStart ? Drawing.Start : Drawing.End) = *Option;
		}
		Plan = Planner.MakePlan(Drawing);
		FZoneRoadPlanner::BuildPreview(Plan);
		return Plan.Problem;
	};
	const auto GetPart = [&Plan](const int32 Part) { return Plan.NewRoads.IsValidIndex(Part) ? Plan.NewRoads[Part] : FZoneRoadId(); };
	const auto Build = [&] { return Plan.IsPossible() && Network.ApplyChanges(Plan.Before, Plan.After); };
	constexpr EZoneRoadConnectionType Loose = EZoneRoadConnectionType::None;
	const auto TestProblem = [&](const TCHAR* What, const EZoneRoadProblem Problem, const EZoneRoadProblem Expected)
	{
		if (Problem != Expected)
		{
			AddError(FString::Printf(TEXT("%s: %s instead of %s"), What, *UEnum::GetValueAsString(Problem), *UEnum::GetValueAsString(Expected)));
		}
	};
	const FVector Middle(3000, 0, 0);
	TestProblem(TEXT("Too flat"), Draw(FVector(9000, 900, 0), Loose, Middle, EZoneRoadConnectionType::RoadMiddle), EZoneRoadProblem::AngleTooSmall);
	TestProblem(TEXT("Too short"), Draw(FVector(3000, 300, 0), Loose, FVector(3000, 180, 0), EZoneRoadConnectionType::RoadMiddle), EZoneRoadProblem::TooShort);
	TestTrue(TEXT("Nothing changed"), !Build() && IsUnchanged(Finished));

	// A plan is worth nothing once its roads have changed
	TestProblem(TEXT("Into the middle"), Draw(FVector(3000, 4000, 0), Loose, Middle, EZoneRoadConnectionType::RoadMiddle), EZoneRoadProblem::None);
	FZoneRoadPlan Outdated = Plan;
	Network.SetRoadPoints(East, MakeLine(FVector(5000, 100, 0), FVector(600, 0, 0)));
	const FZoneRoadNetwork BeforeOutdated = Network;
	TestTrue(TEXT("Outdated plans are refused"), !Network.ApplyChanges(Outdated.Before, Outdated.After) && IsUnchanged(BeforeOutdated));

	// A loose road that lies at an opening without the crossing knowing it
	const auto MakeLoose = [&](const FVector& Start, const FVector& End)
	{
		Network = FZoneRoadNetwork();
		Network.AddRoad(MakeLevelCrossing(FVector::ZeroVector));
		return Network.CreateRoad(Street, MakeLine(Start, End));
	};
	const auto GetOpening = [&](const int32 Id)
	{
		for (const TPair<FZoneRoadId, FZoneRoad>& Road : Network.GetRoads())
		{
			if (Road.Value.Type == EZoneRoadType::Junction && Road.Value.Source.IsValid())
			{
				return *Road.Value.Entries.FindByPredicate([Id](const FZoneRoadJunctionEntry& Entry) { return Entry.Id == Id; });
			}
		}
		return FZoneRoadJunctionEntry();
	};
	const FVector AtOpening(600, 0, 0);
	FZoneRoadId Other = MakeLoose(FVector(6000, 0, 0), AtOpening);
	FZoneRoadNetwork Before = Network;
	TestTrue(TEXT("Beside a loose road at an opening"), Draw(FVector(6000, 500, 0), Loose, AtOpening, EZoneRoadConnectionType::Junction) != EZoneRoadProblem::None && !Build() && IsUnchanged(Before));
	TestProblem(TEXT("Into the crossing behind a loose road"), Draw(FVector(2000, 5000, 0), Loose, AtOpening, EZoneRoadConnectionType::Junction), EZoneRoadProblem::None);
	TestTrue(TEXT("Built"), Build() && GetOpening(1).Road == FZoneRoadEndRef(GetPart(0), EZoneRoadEnd::End));
	TestTrue(TEXT("The crossing knows the loose road now"), GetOpening(0).Road == FZoneRoadEndRef(Other, EZoneRoadEnd::End));
	TestTrue(TEXT("Between the two"), CanWalk(Network, GetPart(0), Other) && CanWalk(Network, Other, GetPart(0)));

	// A road that only ends near an opening has nothing to do with it
	const FVector NearOpening(620, 0, 0);
	Other = MakeLoose(FVector(3000, 4000, 0), NearOpening);
	TestProblem(TEXT("Over the corner of the crossing"), Draw(FVector(4000, -3000, 0), Loose, NearOpening, EZoneRoadConnectionType::RoadEnd), EZoneRoadProblem::ThroughJunction);
	FZoneRoadConnectOptions Narrow;
	Narrow.OverlapTolerance = 300.0;
	TestProblem(TEXT("To a road near an opening"), Draw(FVector(4000, -3000, 0), Loose, NearOpening, EZoneRoadConnectionType::RoadEnd, Narrow), EZoneRoadProblem::None);
	TestTrue(TEXT("The opening stays as it was"), Build() && GetOpening(0).IsOpen() && GetOpening(0).Position == AtOpening && GetOpening(0).Forward == FVector(-1, 0, 0));
	TestTrue(TEXT("Between those two"), CanWalk(Network, GetPart(0), Other) && CanWalk(Network, Other, GetPart(0)));
	MakeLoose(FVector(3000, 4000, 400), FVector(620, 0, 400));
	TestProblem(TEXT("The opening can still be used"), Draw(FVector(6000, 0, 0), Loose, AtOpening, EZoneRoadConnectionType::Opening), EZoneRoadProblem::None);

	// A road that turns back comes by twice
	Network = FZoneRoadNetwork();
	TArray<FZoneRoadPoint> Hairpin;
	const FVector Corners[] = {FVector(-6000, 0, 0), FVector(4500, 0, 0), FVector(4500, 900, 0), FVector(-6000, 900, 0)};
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(Corners); ++Index)
	{
		const FVector In = Index > 0 ? (Corners[Index - 1] - Corners[Index]) / 3.0 : FVector::ZeroVector;
		const FVector Out = Index + 1 < UE_ARRAY_COUNT(Corners) ? (Corners[Index + 1] - Corners[Index]) / 3.0 : FVector::ZeroVector;
		Hairpin.Emplace(Corners[Index], In, Out);
	}
	Network.CreateRoad(Street, Hairpin);
	const auto FindMiddles = [&](const FVector& Place)
	{
		return FZoneRoadPlanner(Network, {Place}, Options).FindConnections(Place, EZoneRoadEnd::Start, Street).FilterByPredicate([](const FZoneRoadConnection& Option) { return Option.Type == EZoneRoadConnectionType::RoadMiddle; });
	};
	TestEqual(TEXT("Both passes are options"), FindMiddles(FVector(-1000, 430, 0)).Num(), 2);
	Before = Network;
	TestTrue(TEXT("Too short beside the hairpin"), Draw(FVector(2900, -120, 0), Loose, FVector(2900, -60, 0), EZoneRoadConnectionType::RoadMiddle) != EZoneRoadProblem::None && !Build() && IsUnchanged(Before));

	// Crossings
	const auto MakeCross = [&]
	{
		Network = FZoneRoadNetwork();
		Network.CreateRoad(Street, MakeLine(FVector(-2000, -5000, 0), FVector(-2000, 5000, 0)));
		Network.CreateRoad(Street, MakeLine(FVector(2000, -5000, 0), FVector(2000, 5000, 0)));
	};
	MakeCross();
	TestProblem(TEXT("Across two roads"), Draw(FVector(-6000, 0, 0), Loose, FVector(6000, 0, 0), Loose), EZoneRoadProblem::None);
	TestEqual(TEXT("Two crossings"), Plan.NumCrossings, 2);
	TestTrue(TEXT("3 + 2 + 2 parts and 2 junctions"), Build() && Network.GetRoads().Num() == 9 && Plan.NewRoads.Num() == 3);
	TestTrue(TEXT("All the way"), CanWalk(Network, GetPart(0), GetPart(2)) && CanWalk(Network, GetPart(2), GetPart(0)));
	TestProblem(TEXT("Through a junction"), Draw(FVector(-5000, -3000, 0), Loose, FVector(1000, 3000, 0), Loose), EZoneRoadProblem::ThroughJunction);
	MakeCross();
	FZoneRoadConnectOptions Over;
	Over.bConnectCrossings = false;
	TestProblem(TEXT("Over two roads"), Draw(FVector(-6000, 0, 0), Loose, FVector(6000, 0, 0), Loose, Over), EZoneRoadProblem::None);
	TestTrue(TEXT("Only one more road"), Plan.NumCrossings == 0 && Build() && Network.GetRoads().Num() == 3);
	MakeCross();
	TestProblem(TEXT("High above"), Draw(FVector(-6000, 0, 1000), Loose, FVector(6000, 0, 1000), Loose), EZoneRoadProblem::None);
	TestEqual(TEXT("No crossing"), Plan.NumCrossings, 0);
	FZoneRoadNetwork Bent;
	Bent.CreateRoad(Street, FZoneRoadNetwork::MakeSmoothPoints({FVector(-4000, -4000, 0), FVector(0, 4000, 0), FVector(4000, -4000, 0)}));
	Network = Bent;
	TestProblem(TEXT("The same road twice"), Draw(FVector(-7000, 0, 0), Loose, FVector(7000, 0, 0), Loose), EZoneRoadProblem::None);
	TestTrue(TEXT("Three parts of both"), Plan.NumCrossings == 2 && Build() && Network.GetRoads().Num() == 8);

	// By their width
	MakeCross();
	TestProblem(TEXT("Beside a road"), Draw(FVector(-2600, -4000, 0), Loose, FVector(-2600, 4000, 0), Loose), EZoneRoadProblem::None);
	TestProblem(TEXT("Partly on it"), Draw(FVector(-2300, -4000, 0), Loose, FVector(-2300, 4000, 0), Loose), EZoneRoadProblem::Overlap);
	TestProblem(TEXT("Ends on it"), Draw(FVector(-6000, 0, 0), Loose, FVector(-2100, 0, 0), Loose), EZoneRoadProblem::Overlap);

	// The new road and itself
	const auto DrawCurve = [&](const TArray<FVector>& Places)
	{
		FZoneRoadDrawing Drawing;
		Drawing.Points = FZoneRoadNetwork::MakeSmoothPoints(Places);
		Drawing.Profile = Street;
		return FZoneRoadPlanner(Network, Places, Options).MakePlan(Drawing).Problem;
	};
	Network = FZoneRoadNetwork();
	TestProblem(TEXT("A loop"), DrawCurve({FVector(0, 0, 0), FVector(5000, 0, 0), FVector(5000, 3000, 0), FVector(2000, 3000, 0), FVector(2000, -3000, 0)}), EZoneRoadProblem::Overlap);
	TestProblem(TEXT("Back on itself"), DrawCurve({FVector(0, 0, 0), FVector(5000, 0, 0), FVector(5200, 200, 0), FVector(5000, 400, 0), FVector(0, 400, 0)}), EZoneRoadProblem::Overlap);
	TestProblem(TEXT("Back beside itself"), DrawCurve({FVector(0, 0, 0), FVector(5000, 0, 0), FVector(6000, 1000, 0), FVector(5000, 2000, 0), FVector(0, 2000, 0)}), EZoneRoadProblem::None);
	TestProblem(TEXT("An ordinary corner"), DrawCurve({FVector(0, 0, 0), FVector(3000, 0, 0), FVector(3000, 3000, 0)}), EZoneRoadProblem::None);

	// Both ends into one opening
	Network.AddRoad(MakeLevelCrossing(FVector::ZeroVector));
	Before = Network;
	{
		FZoneRoadDrawing Drawing;
		const TArray<FVector> Places = {FVector(600, 0, 0), FVector(4000, -200, 0), FVector(6000, 1500, 0), FVector(4000, 3000, 0), FVector(1200, 300, 0)};
		Drawing.Points = FZoneRoadNetwork::MakeSmoothPoints(Places);
		Drawing.Profile = Street;
		const FZoneRoadPlanner Planner(Network, Places, Far);
		const auto FindOpening = [&](const FVector& Place, const EZoneRoadEnd DrawnEnd)
		{
			const TArray<FZoneRoadConnection> Found = Planner.FindConnections(Place, DrawnEnd, Street);
			const FZoneRoadConnection* Opening = Found.FindByPredicate([](const FZoneRoadConnection& Option) { return Option.Type == EZoneRoadConnectionType::Opening && Option.Entry == 0; });
			TestNotNull(TEXT("The opening is an option for both ends"), Opening);
			return Opening ? *Opening : FZoneRoadConnection();
		};
		Drawing.Start = FindOpening(Places[0], EZoneRoadEnd::Start);
		Drawing.End = FindOpening(Places.Last(), EZoneRoadEnd::End);
		Plan = Planner.MakePlan(Drawing);
		TestTrue(TEXT("Not both ends into one opening"), !Plan.IsPossible() && !Build() && IsUnchanged(Before));
	}

	// Beside a road at a junction, at a small angle: far enough out that they do not overlap
	Network = FZoneRoadNetwork();
	const FZoneRoadId Joined = Network.CreateRoad(Street, MakeLine(FVector(-6000, 0, 0), FVector(6000, 0, 0)));
	Network.CreateConnectedRoad(Street, MakeLine(FVector(0, -5000, 0), FVector::ZeroVector), FZoneGraphTagMask::None, Options, bStart, bEnd);
	const FVector Skewed = FRotator(0, 145, 0).RotateVector(FVector(5500, 0, 0));
	TestProblem(TEXT("Junctions are nearly square"), Draw(Skewed, Loose, FVector::ZeroVector, EZoneRoadConnectionType::Junction), EZoneRoadProblem::NotSquare);
	FZoneRoadConnectOptions AnyAngle;
	AnyAngle.MaxSkew = 70.0f;
	TestProblem(TEXT("Into the junction at 35 degrees"), Draw(Skewed, Loose, FVector::ZeroVector, EZoneRoadConnectionType::Junction, AnyAngle), EZoneRoadProblem::None);
	TestEqual(TEXT("Built"), Build() ? Network.GetRoads().Num() : 0, 5);
	int32 NumReached = 0;
	for (const TPair<FZoneRoadId, FZoneRoad>& Road : Network.GetRoads())
	{
		NumReached += Road.Value.Type == EZoneRoadType::Road && Road.Key != GetPart(0) && CanWalk(Network, GetPart(0), Road.Key) && CanWalk(Network, Road.Key, GetPart(0));
	}
	TestEqual(TEXT("To all but the one it would have to turn back to"), NumReached, 2);
	TestFalse(TEXT("Not that one"), CanWalk(Network, GetPart(0), Joined));

	// Lanes that lead nowhere
	Network = FZoneRoadNetwork();
	Network.CreateRoad(MakeOneWay(), MakeLine(FVector(0, 0, 0), FVector(4000, 0, 0)));
	{
		FZoneRoadDrawing Drawing;
		Drawing.Points = MakeLine(FVector(8000, 0, 0), FVector(4000, 0, 0));
		Drawing.Profile = FZoneLaneProfileRef(MakeOneWay());
		const FZoneRoadPlanner Planner(Network, {FVector(8000, 0, 0), FVector(4000, 0, 0)}, Options);
		const TArray<FZoneRoadConnection> Found = Planner.FindConnections(Drawing, EZoneRoadEnd::End);
		TestTrue(TEXT("Drawn against a one way road it takes over its direction"), Found[0].Type == EZoneRoadConnectionType::Continue && Found[0].Problem == EZoneRoadProblem::None);
		Drawing.bKeepLanes = true;
		TestFalse(TEXT("Not if it has to keep its own"), Planner.FindConnections(Drawing, EZoneRoadEnd::End).ContainsByPredicate([](const FZoneRoadConnection& Option) { return Option.Type == EZoneRoadConnectionType::Continue; }));
		Drawing.End = Found[0];
		Plan = Planner.MakePlan(Drawing);
		FZoneRoadPlanner::BuildPreview(Plan);
		TestProblem(TEXT("Head on"), Plan.Problem, EZoneRoadProblem::LanesDoNotFit);
	}

	// Removing
	const auto Remove = [&](const FZoneRoadId Road, const double From, const double To)
	{
		Plan = FZoneRoadPlanner(Network, {FVector(-9000, -9000, 0), FVector(9000, 9000, 0)}, Options).MakeRemoval(Road, From, To);
		return Build();
	};
	Network = FZoneRoadNetwork();
	const FZoneRoadId Long = Network.CreateRoad(Street, MakeLine(FVector(0, 0, 0), FVector(9000, 0, 0)));
	const FZoneRoadNetwork BeforeRemoving = Network;
	TestTrue(TEXT("From the middle"), Remove(Long, 5000, 3000) && Network.GetRoads().Num() == 2 && FMath::IsNearlyEqual(Network.FindRoad(Long)->Points.Last().Position.X, 3000.0, 1.0));
	TestEqual(TEXT("The preview shows the gap"), Plan.Preview.Num(), 4);
	Network = BeforeRemoving;
	TestTrue(TEXT("Short leftovers go too"), Remove(Long, 50, 6000) && Network.GetRoads().Num() == 1 && FMath::IsNearlyEqual(Network.GetRoads().CreateConstIterator()->Value.Points[0].Position.X, 6000.0, 1.0));
	Network = BeforeRemoving;
	TestTrue(TEXT("Everything"), Remove(Long, 0, 9000) && Network.GetRoads().IsEmpty());
	Network = BeforeRemoving;
	const FZoneRoadId Branch = Network.CreateConnectedRoad(Street, MakeLine(FVector(9000, 5000, 0), FVector(9000, 100, 0)), FZoneGraphTagMask::None, Options, bStart, bEnd);
	TestTrue(TEXT("A corner"), bEnd && Network.GetRoads().Num() == 3);
	TestTrue(TEXT("The junction of the player goes with it"), Remove(Branch, 0, 99999) && Network.GetRoads().Num() == 1);
	Network = Finished;
	TestTrue(TEXT("The crossing of the designer stays"), Remove(East, 0, 99999) && Network.FindRoad(Crossing) && Network.FindRoad(Crossing)->Entries.Num() == 4 && Network.FindRoad(Crossing)->Entries[0].IsOpen());

	// Anything a player may draw: the plan names a problem, or it is built as shown and agents get across every connection
	FRandomStream Random(7);
	int32 NumBuilt = 0;
	int32 NumConnections = 0;
	int32 NumCrossings = 0;
	TMap<EZoneRoadProblem, int32> Problems;
	for (int32 Index = 0; Index < 300; ++Index)
	{
		if (Index % 10 == 0)
		{
			Network = BeforeRemoval;
		}
		const FVector End(Random.FRandRange(-5500.0, 5500.0), Random.FRandRange(-4000.0, 4000.0), 0.0);
		const FVector Start = End + FRotator(0, Random.FRandRange(-180.0, 180.0), 0).Vector() * Random.FRandRange(1000.0, 8000.0);
		FZoneRoadDrawing Drawing;
		Drawing.Points = MakeLine(Start, End, Random.FRandRange(-600.0, 600.0));
		Drawing.Profile = Street;
		const FZoneRoadPlanner Planner(Network, {Start, End}, Far);
		for (const EZoneRoadEnd DrawnEnd : {EZoneRoadEnd::Start, EZoneRoadEnd::End})
		{
			FZoneRoadConnectionChoice Choice;
			Choice.Update(Planner.FindConnections(Drawing, DrawnEnd), Far.MaxDistance);
			for (int32 Next = Random.RandHelper(3); Next > 0; --Next)
			{
				Choice.SelectNext();
			}
			(DrawnEnd == EZoneRoadEnd::Start ? Drawing.Start : Drawing.End) = Choice.GetSelected();
		}
		Plan = Planner.MakePlan(Drawing);
		FZoneRoadPlanner::BuildPreview(Plan);
		Before = Network;
		if (!Build())
		{
			TestTrue(TEXT("A plan that is not possible changes nothing"), !Plan.IsPossible() && IsUnchanged(Before));
			++Problems.FindOrAdd(Plan.Problem);
			continue;
		}
		++NumBuilt;
		NumConnections += Plan.bStartConnected + Plan.bEndConnected;
		NumCrossings += Plan.NumCrossings;

		// The same lanes as in the preview
		int32 NumLanes = 0;
		TSet<FZoneRoadId> Shown;
		for (const FZoneRoadPreviewLane& Lane : Plan.Preview)
		{
			Shown.Add(Lane.Road);
		}
		for (const FZoneRoadId Road : Shown)
		{
			NumLanes += CountLanes(Network, Road);
		}
		TestEqual(TEXT("Lanes shown and built"), NumLanes, Plan.Preview.Num());
		for (int32 Part = 1; Part < Plan.NewRoads.Num(); ++Part)
		{
			TestTrue(TEXT("Across every crossing"), CanWalk(Network, Plan.NewRoads[Part - 1], Plan.NewRoads[Part]) && CanWalk(Network, Plan.NewRoads[Part], Plan.NewRoads[Part - 1]));
		}
		if (Plan.bStartConnected || Plan.bEndConnected)
		{
			bool bAcross = false;
			for (const TPair<FZoneRoadId, FZoneRoad>& Neighbour : Network.GetRoads())
			{
				bAcross = bAcross || (!Plan.NewRoads.Contains(Neighbour.Key) && Neighbour.Value.Type == EZoneRoadType::Road
					&& CanWalk(Network, Plan.NewRoads[0], Neighbour.Key) && CanWalk(Network, Neighbour.Key, Plan.NewRoads[0]));
			}
			if (!bAcross)
			{
				AddError(FString::Printf(TEXT("Road %d from %s to %s was connected (%s, %s), but agents cannot get across"), Index, *Start.ToString(), *End.ToString(),
					*UEnum::GetValueAsString(Drawing.Start.Type), *UEnum::GetValueAsString(Drawing.End.Type)));
			}
		}
	}
	FString Refused;
	for (const TPair<EZoneRoadProblem, int32>& Problem : Problems)
	{
		Refused += FString::Printf(TEXT(" %s %d"), *UEnum::GetDisplayValueAsText(Problem.Key).ToString(), Problem.Value);
	}
	AddInfo(FString::Printf(TEXT("Random roads: %d of 300 built, %d ends connected, %d crossings; refused:%s"), NumBuilt, NumConnections, NumCrossings, *Refused));
	TestTrue(TEXT("Many fit"), NumBuilt > 75 && NumConnections > 50 && NumCrossings > 10);

	// While a player draws in a large town
	FTown Town(40);
	const FVector TownPlace(60000, 60000, 0);
	constexpr int32 NumFrames = 50;
	double Seconds[4] = {};
	int32 NumPossible = 0;
	for (int32 Index = 0; Index < NumFrames; ++Index)
	{
		FZoneRoadDrawing Drawing;
		Drawing.Points = MakeLine(TownPlace + FVector(1500, 1500, 0), TownPlace + FVector(1500 + Index * 4, 7500, 0));
		Drawing.Profile = Street;
		double Last = FPlatformTime::Seconds();
		const auto Measure = [&](const int32 Part)
		{
			const double Now = FPlatformTime::Seconds();
			Seconds[Part] += Now - Last;
			Last = Now;
		};
		const FZoneRoadPlanner Planner(Town.Network, {Drawing.Points[0].Position, Drawing.Points[1].Position}, Options);
		Measure(0);
		Planner.FindConnections(Drawing, EZoneRoadEnd::Start);
		Planner.FindConnections(Drawing, EZoneRoadEnd::End);
		Measure(1);
		Plan = Planner.MakePlan(Drawing);
		Measure(2);
		FZoneRoadPlanner::BuildPreview(Plan);
		Measure(3);
		NumPossible += Plan.IsPossible();
	}
	const double ToFrame = 1000.0 / NumFrames;
	AddInfo(FString::Printf(TEXT("Drawing among %d roads and junctions, per frame: copy %.2f ms, options %.2f ms, plan %.2f ms, preview %.2f ms (%d of %d possible, %d crossings)"),
		Town.Network.GetRoads().Num(), Seconds[0] * ToFrame, Seconds[1] * ToFrame, Seconds[2] * ToFrame, Seconds[3] * ToFrame, NumPossible, NumFrames, Plan.NumCrossings));
	return true;
}

namespace UE::ZoneGraphRegions::Tests
{
/** Lines of the lanes of one road, by lane id. */
static TMap<int32, TArray<FVector>> GetLaneLines(const FZoneRoadNetwork& Network, const FZoneRoadId Road)
{
	TMap<int32, TArray<FVector>> Lines;
	const FGraph Graph = BuildAll(Network, 0.0);
	for (const TPair<int32, FZoneGraphBuiltRegion>& Region : Graph.Regions)
	{
		for (int32 Index = 0; Index < Region.Value.Table.LaneKeys.Num(); ++Index)
		{
			if (Region.Value.Table.LaneKeys[Index].Road == Road)
			{
				const FZoneLaneData& Lane = Region.Value.Storage.Lanes[Index];
				Lines.Add(Region.Value.Table.LaneKeys[Index].Lane).Append(&Region.Value.Storage.LanePoints[Lane.PointsBegin], Lane.PointsEnd - Lane.PointsBegin);
			}
		}
	}
	return Lines;
}

/** @return how far the points of one line are from another one at most. */
static double GetLargestDistance(const TArray<FVector>& Line, const TArray<FVector>& Other)
{
	double Largest = 0.0;
	for (const FVector& Point : Line)
	{
		double Nearest = UE_DOUBLE_BIG_NUMBER;
		for (int32 Index = 0; Index + 1 < Other.Num(); ++Index)
		{
			Nearest = FMath::Min(Nearest, FMath::PointDistToSegment(Point, Other[Index], Other[Index + 1]));
		}
		Largest = FMath::Max(Largest, Nearest);
	}
	return Largest;
}

/** Counts the lanes of a road that end at a junction without a way on, and those that begin at one without a way in. */
static void CountDeadEnds(const FZoneRoadNetwork& Network, const FZoneRoadId Road, int32& OutNoWayOn, int32& OutNoWayIn)
{
	OutNoWayOn = OutNoWayIn = 0;
	for (const TPair<FString, FLane>& Lane : BuildAll(Network, 0.0).GetLanes())
	{
		if (!Lane.Key.StartsWith(FString::Printf(TEXT("%lld:"), Road.Value)))
		{
			continue;
		}
		const bool bForward = Lane.Key.Contains(TEXT(":0-1:"));
		const auto HasLink = [&Lane](const EZoneLaneLinkType Type)
			{ return Lane.Value.Links.ContainsByPredicate([Type](const FString& Link) { return Link.Contains(FString::Printf(TEXT(" %d "), static_cast<int32>(Type))); }); };
		const bool bEndsAtJunction = Network.FindJunctionOf(FZoneRoadEndRef(Road, bForward ? EZoneRoadEnd::End : EZoneRoadEnd::Start)).IsValid();
		const bool bBeginsAtJunction = Network.FindJunctionOf(FZoneRoadEndRef(Road, bForward ? EZoneRoadEnd::Start : EZoneRoadEnd::End)).IsValid();
		OutNoWayOn += bEndsAtJunction && !HasLink(EZoneLaneLinkType::Outgoing) ? 1 : 0;
		OutNoWayIn += bBeginsAtJunction && !HasLink(EZoneLaneLinkType::Incoming) ? 1 : 0;
	}
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FZoneRoadLanesTest, "ZoneGraphRegions.Lanes", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FZoneRoadLanesTest::RunTest(const FString& Parameters)
{
	using namespace UE::ZoneGraphRegions::Tests;
	const FSettingsScope SettingsScope;
	const FZoneLaneProfileRef Street(MakeStreet()); // pavement 80, street lane 150, gap 50, street lane 150, pavement 80
	const FZoneRoadConnectOptions Options;
	const auto GetNumLanes = [](const FZoneRoadNetwork& Network, const FZoneRoadId Road) { return Network.FindProfile(Network.FindRoad(Road)->Profile)->Lanes.Num(); };
	const auto TestProblem = [&](const TCHAR* What, const EZoneRoadProblem Problem, const EZoneRoadProblem Expected)
	{
		if (Problem != Expected)
		{
			AddError(FString::Printf(TEXT("%s: %s instead of %s"), What, *UEnum::GetValueAsString(Problem), *UEnum::GetValueAsString(Expected)));
		}
	};

	// The lanes that are there keep their place, id and tags, on a straight road, a curve and a corner, on both sides, again and again
	const TArray<FZoneRoadPoint> Corner = {FZoneRoadPoint(FVector(0, 0, 0), FVector::ZeroVector, FVector::ZeroVector), FZoneRoadPoint(FVector(4000, 0, 0), FVector::ZeroVector, FVector::ZeroVector),
		FZoneRoadPoint(FVector(4000, 4000, 0), FVector::ZeroVector, FVector::ZeroVector)};
	const TArray<FZoneRoadPoint> Shapes[] = {MakeLine(FVector(0, 0, 0), FVector(8000, 0, 500)),
		FZoneRoadNetwork::MakeSmoothPoints({FVector(0, 0, 0), FVector(4000, 0, 0), FVector(6000, 3000, 0), FVector(10000, 3000, 0)}), Corner};
	double LargestStep = 0.0;
	for (const TArray<FZoneRoadPoint>& Shape : Shapes)
	{
		FZoneRoadNetwork Network;
		const FZoneRoadId Road = Network.CreateRoad(Street, Shape);
		FZoneLaneKey Closed;
		Closed.Road = Road;
		Closed.EndEntry = 1;
		Closed.Lane = 1;
		FZoneLaneTagChange Change;
		Change.Added = FZoneGraphTagMask(TestClosedTag);
		Network.SetLaneTags(Closed, Change);
		for (int32 Count = 0; Count < 6; ++Count)
		{
			const TMap<int32, TArray<FVector>> Old = GetLaneLines(Network, Road);
			const EZoneRoadSide Side = Count % 2 == 0 ? EZoneRoadSide::Right : EZoneRoadSide::Left;
			TestTrue(TEXT("Widen"), Network.AddLane(Road, 1, Side));
			const TMap<int32, TArray<FVector>> New = GetLaneLines(Network, Road);
			TestEqual(TEXT("One lane more"), New.Num(), Old.Num() + 1);
			for (const TPair<int32, TArray<FVector>>& Line : New)
			{
				if (const TArray<FVector>* OldLine = Old.Find(Line.Key))
				{
					// The pavement beside the new lane makes room for it
					const FZoneRoadProfile& Made = Network.GetMadeProfiles()[Network.FindRoad(Road)->Profile.ID];
					const int32 Index = Made.LaneIds.Find(Line.Key);
					const int32 NewIndex = Made.LaneIds.Find(FMath::Max(Made.LaneIds));
					const bool bMoves = Side == EZoneRoadSide::Right ? Index < NewIndex : Index > NewIndex;
					const double Distance = GetLargestDistance(Line.Value, *OldLine);
					if (!bMoves || &Shape != &Shapes[2]) // at a sharp corner the distance of the corner points is larger
					{
						LargestStep = FMath::Max(LargestStep, FMath::Abs(Distance - (bMoves ? 150.0 : 0.0)));
					}
				}
			}
			TestTrue(TEXT("Its tag is still on the same lane"), Network.GetLaneTags(Closed) == Change);
		}
		TestEqual(TEXT("Wider than any profile of the project"), GetNumLanes(Network, Road), 11);
	}
	AddInfo(FString::Printf(TEXT("Lanes that stay or move aside are at most %.1f cm from their place"), LargestStep));
	TestTrue(TEXT("Lanes stay where they are"), LargestStep < 10.0);

	// The same lanes get the same profile everywhere, and a save brings them back
	FZoneRoadNetwork Network;
	const FZoneRoadId First = Network.CreateRoad(Street, MakeLine(FVector(0, 0, 0), FVector(5000, 0, 0)));
	const FZoneRoadId Second = Network.CreateRoad(Street, MakeLine(FVector(5000, 0, 0), FVector(10000, 0, 0)));
	TestTrue(TEXT("They go on into each other"), CanWalk(Network, First, Second));
	Network.AddLane(First, 1, EZoneRoadSide::Right);
	Network.AddLane(Second, 1, EZoneRoadSide::Right);
	TestTrue(TEXT("Again with the same lanes"), CanWalk(Network, First, Second) && Network.FindRoad(First)->Profile == Network.FindRoad(Second)->Profile);
	TArray<uint8> Bytes;
	FMemoryWriter Writer(Bytes);
	FObjectAndNameAsStringProxyArchive Save(Writer, false);
	Save.ArIsSaveGame = true;
	Network.Serialize(Save);
	FZoneRoadNetwork Loaded;
	FMemoryReader Reader(Bytes);
	FObjectAndNameAsStringProxyArchive Load(Reader, true);
	Load.ArIsSaveGame = true;
	Loaded.Serialize(Load);
	TestSameLanes(*this, TEXT("Saved and loaded"), BuildAll(Loaded, 0.0), BuildAll(Network, 0.0));
	TestTrue(TEXT("Joined"), Network.MergeRoads(First, Second) && GetNumLanes(Network, First) == 6);

	// Drawn alongside
	FZoneRoadPlan Plan;
	const auto DrawPoints = [&](const TArray<FZoneRoadPoint>& Points)
	{
		FZoneRoadDrawing Drawing;
		Drawing.Points = Points;
		Drawing.Profile = Street;
		TArray<FVector> Places;
		for (const FZoneRoadPoint& Point : Points)
		{
			Places.Add(Point.Position);
		}
		const FZoneRoadPlanner Planner(Network, Places, Options);
		Drawing.Start = Planner.FindConnections(Drawing, EZoneRoadEnd::Start)[0];
		const TArray<FZoneRoadConnection> Found = Planner.FindConnections(Drawing, EZoneRoadEnd::End);
		Drawing.End = Found[0];
		Plan = Planner.MakePlan(Drawing);
		FZoneRoadPlanner::BuildPreview(Plan);
		return Drawing.End.Type == EZoneRoadConnectionType::AddLane;
	};
	const auto Draw = [&](const FVector& Start, const FVector& End) { return DrawPoints(MakeLine(Start, End)); };
	const auto Build = [&] { return Plan.IsPossible() && Network.ApplyChanges(Plan.Before, Plan.After); };
	const auto TestWider = [&](const TCHAR* What, const int32 NumWider)
	{
		TestProblem(What, Plan.Problem, EZoneRoadProblem::None);
		if (!TestTrue(What, Build() && Plan.NewRoads.Num() == NumWider))
		{
			return;
		}
		for (const FZoneRoadId Road : Plan.NewRoads)
		{
			int32 NoWayOn, NoWayIn;
			CountDeadEnds(Network, Road, NoWayOn, NoWayIn);
			TestEqual(FString::Printf(TEXT("%s: every lane goes on"), What), NoWayOn, 0);
			TestEqual(FString::Printf(TEXT("%s: every lane is used"), What), NoWayIn, 0);
		}
	};
	const auto MakeOneRoad = [&]
	{
		Network = FZoneRoadNetwork();
		return Network.CreateRoad(Street, MakeLine(FVector(-6000, 0, 0), FVector(6000, 0, 0)));
	};
	FZoneRoadId Road = MakeOneRoad();
	TestTrue(TEXT("Along the middle"), Draw(FVector(-2000, 250, 0), FVector(2000, 250, 0)));
	TestTrue(TEXT("Three parts and two junctions"), Plan.After.GetRoads().Num() == 5);
	TestWider(TEXT("The middle"), 1);
	const FZoneRoadId Wide = Plan.NewRoads.IsEmpty() ? FZoneRoadId() : Plan.NewRoads[0];
	TestTrue(TEXT("The rest is as it was"), GetNumLanes(Network, Road) == 5 && GetNumLanes(Network, Wide) == 6);
	FZoneRoadId Rest;
	for (const TPair<FZoneRoadId, FZoneRoad>& Other : Network.GetRoads())
	{
		Rest = Other.Value.Type == EZoneRoadType::Road && Other.Value.Points.Last().Position.X > 5000.0 ? Other.Key : Rest;
	}
	TestTrue(TEXT("All the way both ways"), CanWalk(Network, Road, Rest) && CanWalk(Network, Rest, Road));
	const FBox WideBox = [&]
	{
		FBox Box(ForceInit);
		for (const TPair<int32, TArray<FVector>>& Line : GetLaneLines(Network, Wide))
		{
			Box += FBox(Line.Value);
		}
		return Box;
	}();
	TestTrue(TEXT("On the side of the drawing"), WideBox.Max.Y > 300.0 && WideBox.Min.Y > -220.0);
	const int32 NumBefore = GetNumLanes(Network, Wide);
	for (int32 Count = 0; Count < 5; ++Count)
	{
		TestTrue(TEXT("Along the wide part"), Draw(FVector(1200, -300 - Count * 150, 0), FVector(-1200, -300 - Count * 150, 0)));
		TestWider(TEXT("Again"), 1);
	}
	int32 Most = 0;
	for (const TPair<FZoneRoadId, FZoneRoad>& Other : Network.GetRoads())
	{
		Most = Other.Value.Type == EZoneRoadType::Road ? FMath::Max(Most, GetNumLanes(Network, Other.Key)) : Most;
	}
	TestEqual(TEXT("Five more"), Most, NumBefore + 5);

	Road = MakeOneRoad();
	TestTrue(TEXT("Along all of it, against its direction"), Draw(FVector(6000, -250, 0), FVector(-6000, -250, 0)));
	TestTrue(TEXT("No junctions"), Plan.After.GetRoads().Num() == 1 && Build() && GetNumLanes(Network, Road) == 6);
	TestFalse(TEXT("Beside it is a road"), Draw(FVector(6000, -900, 0), FVector(-6000, -900, 0)));
	TestFalse(TEXT("Across it is a road"), Draw(FVector(0, -4000, 0), FVector(0, 4000, 0)));
	TestFalse(TEXT("Out of its end is a road"), Draw(FVector(5900, 0, 0), FVector(12000, 0, 0)));

	// And away again, by the lane under the cursor
	const auto RemoveLane = [&](const FZoneRoadId From, const FVector& Place, const double Begin, const double End)
	{
		TArray<FVector> Places;
		for (const FZoneRoadPoint& Point : Network.FindRoad(From)->Points)
		{
			Places.Add(Point.Position);
		}
		const FZoneRoadPlanner Planner(Network, Places, Options);
		Plan = Planner.MakeLaneRemoval(From, Planner.FindLaneAt(From, Place), Begin, End);
		return Build();
	};
	constexpr double WholeRoad = 99999.0;
	const FZoneRoadNetwork Original = [&] { MakeOneRoad(); return Network; }();
	Road = MakeOneRoad();
	TestTrue(TEXT("Widen the middle"), Draw(FVector(-2000, 250, 0), FVector(2000, 250, 0)) && Build() && Network.GetRoads().Num() == 5);
	TestTrue(TEXT("Remove the new lane"), RemoveLane(Plan.NewRoads[0], FVector(0, 250, 0), 0, WholeRoad));
	TestEqual(TEXT("It is what will be gone"), Plan.Preview.Num(), 1);
	TestTrue(TEXT("One road again, with the profile of the designer"), Network.GetRoads().Num() == 1 && Network.FindRoad(Road) && Network.FindRoad(Road)->Profile.ID == Street.ID);
	const TMap<int32, TArray<FVector>> OldLines = GetLaneLines(Original, Road);
	for (const TPair<int32, TArray<FVector>>& Line : GetLaneLines(Network, Road))
	{
		TestTrue(TEXT("Where it was"), OldLines.Contains(Line.Key) && GetLargestDistance(Line.Value, OldLines[Line.Key]) < 1.0 && FMath::Abs(FVector::Dist(Line.Value[0], Line.Value.Last()) - 12000.0) < 1.0);
	}

	// A lane of the designer: the pavement on the right, which is outermost, then the street lane beside it, which lets the pavement on that side move in
	for (const EZoneRoadSide Side : {EZoneRoadSide::Right, EZoneRoadSide::Left})
	{
		const double Sign = Side == EZoneRoadSide::Right ? 1.0 : -1.0;
		const int32 Pavement = Side == EZoneRoadSide::Right ? 0 : 4;
		const int32 Lane = Side == EZoneRoadSide::Right ? 1 : 3;
		Network = Original;
		TestTrue(TEXT("Remove a pavement"), RemoveLane(Road, FVector(0, 215 * Sign, 0), 0, WholeRoad));
		TMap<int32, TArray<FVector>> Lines = GetLaneLines(Network, Road);
		TestTrue(TEXT("The others stay"), Lines.Num() == 3 && !Lines.Contains(Pavement) && Lines.Contains(Lane) && GetLargestDistance(Lines[Lane], OldLines[Lane]) < 1.0);
		Network = Original;
		FZoneLaneKey Tagged;
		Tagged.Road = Road;
		Tagged.StartEntry = Side == EZoneRoadSide::Right ? 0 : 1;
		Tagged.EndEntry = 1 - Tagged.StartEntry;
		FZoneLaneTagChange Change;
		Change.Added = FZoneGraphTagMask(TestClosedTag);
		for (const int32 LaneId : {Lane, Pavement})
		{
			Tagged.Lane = LaneId;
			Network.SetLaneTags(Tagged, Change);
		}
		TestTrue(TEXT("Remove a street lane"), RemoveLane(Road, FVector(0, 100 * Sign, 0), 0, WholeRoad));
		Lines = GetLaneLines(Network, Road);
		TestTrue(TEXT("The pavement moves in"), Lines.Num() == 3 && Lines.Contains(Pavement) && FMath::Abs(GetLargestDistance(Lines[Pavement], OldLines[Pavement]) - 150.0) < 1.0);
		TestTrue(TEXT("Tags of the lanes that are left"), Network.GetLaneTags(Tagged) == Change);
		Tagged.Lane = Lane;
		TestTrue(TEXT("Tags of the lane go with it"), Network.GetLaneTags(Tagged).IsEmpty());
	}

	// Only a part. The street lane in the other direction would end where the part begins.
	Network = Original;
	Network.AddLane(Road, 1, EZoneRoadSide::Right);
	TestTrue(TEXT("Remove a part"), RemoveLane(Road, FVector(0, 250, 0), 4000, 8000));
	TestTrue(TEXT("Three parts and two junctions again"), Network.GetRoads().Num() == 5 && Plan.NewRoads.Num() == 1 && GetNumLanes(Network, Plan.NewRoads[0]) == 5 && GetNumLanes(Network, Road) == 6);
	Network = Original;
	const FZoneRoadNetwork BeforePart = Network;
	TestFalse(TEXT("The only lane in its direction, in the middle"), RemoveLane(Road, FVector(0, 100, 0), 4000, 8000));
	TestProblem(TEXT("The only lane in its direction, in the middle"), Plan.Problem, EZoneRoadProblem::NoWayOn);
	TestTrue(TEXT("Nothing changed"), FZoneRoadNetwork::StaticStruct()->CompareScriptStruct(&BeforePart, &Network, PPF_None));
	Network = FTown(4).Network;
	FZoneRoadId Between;
	for (const TPair<FZoneRoadId, FZoneRoad>& Other : Network.GetRoads())
	{
		const bool bInner = Other.Value.Type == EZoneRoadType::Road && Other.Value.Points[0].Position.Equals(FVector(3400, 3000, 0), 1.0);
		Between = bInner ? Other.Key : Between;
	}
	const FVector BesideMiddle = FZoneRoadPlanner(Network, {FVector(3400, 3000, 0)}, Options).GetRoadLength(Between) > 0.0
		? FVector(3400, 3000, 0) + FVector::CrossProduct(FVector::UpVector, Network.FindRoad(Between)->GetForward(EZoneRoadEnd::Start)) * 100.0 : FVector::ZeroVector;
	TestTrue(TEXT("One way between two crossings"), RemoveLane(Between, BesideMiddle, 0, WholeRoad) && GetLaneLines(Network, Between).Num() == 3);
	Network = FZoneRoadNetwork();
	Road = Network.CreateRoad(MakeOneWay(), MakeLine(FVector(-3000, 0, 0), FVector(3000, 0, 0)));
	TestFalse(TEXT("The only lane"), RemoveLane(Road, FVector(0, 0, 0), 0, WholeRoad));
	TestProblem(TEXT("The only lane"), Plan.Problem, EZoneRoadProblem::OnlyLane);

	// Something in the way
	Road = MakeOneRoad();
	Network.CreateRoad(Street, MakeLine(FVector(-6000, 560, 0), FVector(6000, 560, 0)));
	const FZoneRoadNetwork Crowded = Network;
	TestTrue(TEXT("Between two roads"), Draw(FVector(-2000, 200, 0), FVector(2000, 200, 0)));
	TestProblem(TEXT("No room"), Plan.Problem, EZoneRoadProblem::Overlap);
	TestTrue(TEXT("Nothing changed"), !Build() && FZoneRoadNetwork::StaticStruct()->CompareScriptStruct(&Crowded, &Network, PPF_None));

	// Roads that go on into each other
	const auto MakeTwoRoads = [&]
	{
		Network = FZoneRoadNetwork();
		Network.CreateRoad(Street, MakeLine(FVector(-6000, 0, 0), FVector(0, 0, 0)));
		return Network.CreateRoad(Street, MakeLine(FVector(0, 0, 0), FVector(6000, 0, 0)));
	};
	Road = MakeTwoRoads();
	TestTrue(TEXT("One of two"), Draw(FVector(100, 250, 0), FVector(5900, 250, 0)));
	TestWider(TEXT("One of two"), 1);
	TestTrue(TEXT("Joined by a junction"), Network.GetRoads().Num() == 3 && Network.FindJunctionOf(FZoneRoadEndRef(Road, EZoneRoadEnd::Start)).IsValid());
	MakeTwoRoads();
	TestTrue(TEXT("Both"), Draw(FVector(-5900, 250, 0), FVector(5900, 250, 0)));
	TestWider(TEXT("Both"), 2);

	// Up to a crossing of the designer
	Network = FZoneRoadNetwork();
	const FZoneRoadId Crossing = Network.AddRoad(MakeLevelCrossing(FVector::ZeroVector));
	FZoneRoadId Arms[4];
	const FVector Directions[] = {FVector(1, 0, 0), FVector(0, 1, 0), FVector(-1, 0, 0), FVector(0, -1, 0)};
	for (int32 Index = 0; Index < 4; ++Index)
	{
		Arms[Index] = Network.AddRoad(MakeLevelRoad(Directions[Index] * 6000.0, Directions[Index] * 600.0));
	}
	const FZoneRoadNetwork Level = Network;
	TestTrue(TEXT("Up to the crossing"), Draw(FVector(6000, 250, 0), FVector(700, 250, 0)));
	TestWider(TEXT("Up to the crossing"), 1);
	TestEqual(TEXT("Without a junction before it"), Network.GetRoads().Num(), 5);
	for (const FZoneRoadId Arm : Arms)
	{
		TestTrue(TEXT("Across"), Arm == Arms[0] || (CanWalk(Network, Arms[0], Arm) && CanWalk(Network, Arm, Arms[0])));
	}
	TestTrue(TEXT("The road beside it made room"), Network.FindRoad(Arms[1])->Points.Last().Position.Equals(FVector(0, 750, 0), 1.0) && Network.FindRoad(Arms[3])->Points.Last().Position.Equals(FVector(0, -600, 0), 1.0));
	TestTrue(TEXT("Straight through, both roads"), Draw(FVector(-6000, 250, 0), FVector(6000, 400, 0)));
	TestWider(TEXT("Straight through, both roads"), 2);
	Network.DestroyRoad(Arms[0]);
	TestEqual(TEXT("The wide opening goes with its road"), Network.FindRoad(Crossing)->Entries.Num(), 3);
	bool bStart, bEnd;
	const FZoneRoadId Again = Network.CreateConnectedRoad(Street, MakeLine(FVector(6000, 0, 0), FVector(300, 0, 0)), FZoneGraphTagMask::None, Options, bStart, bEnd);
	TestTrue(TEXT("A new road can join"), bEnd && CanWalk(Network, Again, Arms[1]) && CanWalk(Network, Arms[1], Again));

	// Anything a player may draw alongside: the plan names a problem, or every lane goes on and the game gets what was shown
	FRandomStream Random(11);
	FTown Town(4);
	int32 NumUnused = 0;
	int32 NumUnusedBefore = 0;
	int32 NumOptions = 0;
	int32 NumBuilt = 0;
	TMap<EZoneRoadProblem, int32> Problems;
	for (int32 Index = 0; Index < 200; ++Index)
	{
		if (Index % 10 == 0)
		{
			Network = Index % 20 == 0 ? Town.Network : Level;
		}
		TArray<FZoneRoadId> Roads;
		for (const TPair<FZoneRoadId, FZoneRoad>& Other : Network.GetRoads())
		{
			if (Other.Value.Type == EZoneRoadType::Road)
			{
				Roads.Add(Other.Key);
			}
		}
		const FZoneRoad Along = *Network.FindRoad(Roads[Random.RandHelper(Roads.Num())]);
		const FVector Side = FVector::CrossProduct(FVector::UpVector, Along.GetForward(EZoneRoadEnd::Start)) * Random.FRandRange(-350.0, 350.0);
		TArray<FZoneRoadPoint> Points = Along.Points;
		for (FZoneRoadPoint& Point : Points)
		{
			Point.Position += Side + FVector(Random.FRandRange(-60.0, 60.0), Random.FRandRange(-60.0, 60.0), 0.0);
		}
		if (!DrawPoints(Points))
		{
			continue;
		}
		++NumOptions;
		const FZoneRoadNetwork Before = Network;
		if (!Build())
		{
			TestTrue(TEXT("A plan that is not possible changes nothing"), !Plan.IsPossible() && FZoneRoadNetwork::StaticStruct()->CompareScriptStruct(&Before, &Network, PPF_None));
			++Problems.FindOrAdd(Plan.Problem);
			continue;
		}
		++NumBuilt;
		const TMap<FString, FLane> Lanes = BuildAll(Network, 0.0).GetLanes();
		TSet<FZoneRoadId> Shown;
		for (const FZoneRoadPreviewLane& Lane : Plan.Preview)
		{
			Shown.Add(Lane.Road);
		}
		int32 NumLanes = 0;
		for (const FZoneRoadId Other : Shown)
		{
			for (const TPair<FString, FLane>& Lane : Lanes)
			{
				NumLanes += Lane.Key.StartsWith(FString::Printf(TEXT("%lld:"), Other.Value)) ? 1 : 0;
			}
		}
		TestEqual(TEXT("Lanes shown and built"), NumLanes, Plan.Preview.Num());
		for (const FZoneRoadId Wider : Plan.NewRoads)
		{
			// Nobody may get stuck. That nothing leads into a lane also happens at junctions of roads as the designer made them: the engine leaves out links.
			int32 NoWayOn, NoWayIn;
			CountDeadEnds(Network, Wider, NoWayOn, NoWayIn);
			NumUnused += NoWayIn;
			CountDeadEnds(Before, Wider, NoWayOn, NoWayIn);
			NumUnusedBefore += NoWayIn;
			CountDeadEnds(Network, Wider, NoWayOn, NoWayIn);
			if (NoWayOn > 0)
			{
				AddError(FString::Printf(TEXT("Drawing %d: %d lanes of road %lld lead nowhere"), Index, NoWayOn, Wider.Value));
			}
		}
	}
	FString Refused;
	for (const TPair<EZoneRoadProblem, int32>& Problem : Problems)
	{
		Refused += FString::Printf(TEXT(" %s %d"), *UEnum::GetDisplayValueAsText(Problem.Key).ToString(), Problem.Value);
	}
	AddInfo(FString::Printf(TEXT("Random drawings alongside: %d of 200 can add a lane, %d built, lanes that nothing leads into %d (before %d); refused:%s"), NumOptions, NumBuilt, NumUnused, NumUnusedBefore, *Refused));
	TestTrue(TEXT("Many fit"), NumBuilt > 60);

	// Any lane anywhere: refused with a problem, or no lane that had a way on loses it
	int32 NumRemoved = 0;
	Problems.Reset();
	for (int32 Index = 0; Index < 200; ++Index)
	{
		if (Index % 10 == 0)
		{
			Network = Index % 20 == 0 ? Town.Network : Level;
		}
		TArray<FZoneRoadId> Roads;
		for (const TPair<FZoneRoadId, FZoneRoad>& Other : Network.GetRoads())
		{
			if (Other.Value.Type == EZoneRoadType::Road)
			{
				Roads.Add(Other.Key);
			}
		}
		const FZoneRoadId Any = Roads[Random.RandHelper(Roads.Num())];
		if (Random.RandHelper(3) == 0)
		{
			Network.AddLane(Any, 1, Random.RandHelper(2) == 0 ? EZoneRoadSide::Left : EZoneRoadSide::Right);
		}
		const FZoneRoad& Found = *Network.FindRoad(Any);
		const FVector Place = Found.Points[0].Position + FVector::CrossProduct(FVector::UpVector, Found.GetForward(EZoneRoadEnd::Start)) * Random.FRandRange(-300.0, 300.0);
		const auto CountStuck = [](const FZoneRoadNetwork& Roads)
		{
			int32 Count = 0;
			const TMap<FString, FLane> Lanes = BuildAll(Roads, 0.0).GetLanes();
			for (const TPair<FZoneRoadId, FZoneRoad>& Other : Roads.GetRoads())
			{
				for (const TPair<FString, FLane>& Lane : Lanes)
				{
					if (Other.Value.Type == EZoneRoadType::Road && Lane.Key.StartsWith(FString::Printf(TEXT("%lld:"), Other.Key.Value)))
					{
						const EZoneRoadEnd LaneEnd = Lane.Key.Contains(TEXT(":0-1:")) ? EZoneRoadEnd::End : EZoneRoadEnd::Start;
						const bool bGoesOn = Lane.Value.Links.ContainsByPredicate([](const FString& Link) { return Link.Contains(FString::Printf(TEXT(" %d "), static_cast<int32>(EZoneLaneLinkType::Outgoing))); });
						Count += !bGoesOn && Roads.FindJunctionOf(FZoneRoadEndRef(Other.Key, LaneEnd)).IsValid() ? 1 : 0;
					}
				}
			}
			return Count;
		};
		const FZoneRoadNetwork Before = Network;
		if (RemoveLane(Any, Place, Random.RandHelper(2) * Random.FRandRange(0.0, 3000.0), Random.RandHelper(2) == 0 ? WholeRoad : Random.FRandRange(1000.0, 5000.0)))
		{
			++NumRemoved;
			const int32 NumStuck = CountStuck(Network);
			const int32 NumStuckBefore = CountStuck(Before);
			if (NumStuck > NumStuckBefore)
			{
				AddError(FString::Printf(TEXT("Removal %d: %d lanes lead nowhere, before %d"), Index, NumStuck, NumStuckBefore));
			}
		}
		else
		{
			++Problems.FindOrAdd(Plan.Problem);
			TestTrue(TEXT("A refused removal changes nothing"), !Plan.IsPossible() && FZoneRoadNetwork::StaticStruct()->CompareScriptStruct(&Before, &Network, PPF_None));
		}
	}
	Refused.Reset();
	for (const TPair<EZoneRoadProblem, int32>& Problem : Problems)
	{
		Refused += FString::Printf(TEXT(" %s %d"), *UEnum::GetDisplayValueAsText(Problem.Key).ToString(), Problem.Value);
	}
	AddInfo(FString::Printf(TEXT("Random lanes: %d of 200 removed; refused:%s"), NumRemoved, *Refused));
	TestTrue(TEXT("Many can be removed"), NumRemoved > 60);

	// While a player draws in a large town
	const FTown Large(40);
	Network = Large.Network;
	constexpr int32 NumFrames = 50;
	const double Begin = FPlatformTime::Seconds();
	int32 NumPossible = 0;
	for (int32 Index = 0; Index < NumFrames; ++Index)
	{
		NumPossible += Draw(FVector(60500, 60000 + 250 + Index, 0), FVector(62500, 60000 + 250, 0)) && Plan.IsPossible() ? 1 : 0;
	}
	AddInfo(FString::Printf(TEXT("Drawing alongside among %d roads and junctions: %.2f ms per frame, %d of %d possible"),
		Network.GetRoads().Num(), (FPlatformTime::Seconds() - Begin) * 1000.0 / NumFrames, NumPossible, NumFrames));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FZoneRoadLaneForLaneTest, "ZoneGraphRegions.LaneForLane", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

/** The lanes a player chooses, and roads that go on in some lanes of another one. */
bool FZoneRoadLaneForLaneTest::RunTest(const FString& Parameters)
{
	using namespace UE::ZoneGraphRegions::Tests;
	const FSettingsScope SettingsScope;
	constexpr EZoneRoadLaneChoice O = EZoneRoadLaneChoice::None;
	constexpr EZoneRoadLaneChoice F = EZoneRoadLaneChoice::Forward;
	constexpr EZoneRoadLaneChoice B = EZoneRoadLaneChoice::Backward;
	using FColumns = TArray<EZoneRoadLaneChoice>;

	// Columns
	FZoneRoadLaneSelection Selection;
	TestTrue(TEXT("One free column at first"), Selection.GetColumns() == FColumns{O} && Selection.GetNumLanes() == 0);
	Selection.Click(0, F);
	TestTrue(TEXT("More on both sides"), Selection.GetColumns() == FColumns{O, F, O});
	Selection.Click(1, B);
	TestTrue(TEXT("The other direction"), Selection.GetColumns() == FColumns{O, B, O});
	Selection.Click(1, F);
	Selection.Click(2, B);
	TestTrue(TEXT("A second lane"), Selection.GetColumns() == FColumns{O, F, B, O});
	Selection.Click(3, B);
	TestTrue(TEXT("A third lane"), Selection.GetColumns() == FColumns{O, F, B, B, O});
	const FZoneLaneProfile Stamped = Selection.MakeProfile(MakeOneWay());
	TestTrue(TEXT("One forward and two back, from the right edge"), Stamped.Lanes.Num() == 3 && Stamped.Lanes[0].Direction == EZoneLaneDirection::Backward
		&& Stamped.Lanes[1].Direction == EZoneLaneDirection::Backward && Stamped.Lanes[2].Direction == EZoneLaneDirection::Forward && Stamped.Lanes[0].Tags == FZoneGraphTagMask(DriveTag));
	Selection.Click(2, B);
	TestTrue(TEXT("A free one between two lanes"), Selection.GetColumns() == FColumns{O, F, O, B, O} && Selection.MakeProfile(MakeOneWay()).Lanes.Num() == 2);
	Selection.Click(1, F);
	TestTrue(TEXT("Never two free ones side by side"), Selection.GetColumns() == FColumns{O, B, O});
	Selection.Click(1, B);
	TestTrue(TEXT("Back to the start"), Selection.GetColumns() == FColumns{O});
	Selection.Click(7, B);
	Selection.Click(0, O);
	TestTrue(TEXT("Nothing"), Selection.GetColumns() == FColumns{O});

	// A road with two lanes each way that ends at the origin. Across it, from one edge to the other: 1 and 2 lead towards the end, 3 and 4 come back.
	const auto MakeLanes = [](const TArray<EZoneLaneDirection>& FromRight)
	{
		FZoneLaneProfile Profile = MakeOneWay();
		const FZoneLaneDesc Lane = Profile.Lanes[0];
		Profile.Lanes.Reset();
		for (const EZoneLaneDirection Direction : FromRight)
		{
			Profile.Lanes.Add_GetRef(Lane).Direction = Direction;
		}
		return Profile;
	};
	constexpr EZoneLaneDirection Go = EZoneLaneDirection::Forward;
	constexpr EZoneLaneDirection Come = EZoneLaneDirection::Backward;
	const FZoneLaneProfile Wide = MakeLanes({Come, Come, Go, Go});
	const FZoneLaneProfile Two = MakeLanes({Go, Come});
	const double LaneWidth = Wide.Lanes[0].Width;
	FZoneRoadConnectOptions Options;
	FZoneRoadNetwork Network;
	FZoneRoadPlan Plan;
	FZoneRoadConnection Used;
	const auto Reset = [&]
	{
		Network = FZoneRoadNetwork();
		return Network.CreateRoad(Network.AddProfile(Wide), MakeLine(FVector(-6000, 0, 0), FVector::ZeroVector));
	};
	/** Draws a road and takes the best options, like the tool. */
	const auto Draw = [&](const FVector& Start, const FVector& End, const FZoneLaneProfile& Lanes)
	{
		FZoneRoadPlanner Planner(Network, {Start, End}, Options);
		FZoneRoadDrawing Drawing;
		Drawing.Points = MakeLine(Start, End);
		Drawing.Profile = Planner.AddProfile(Lanes);
		FZoneRoadConnectionChoice Choice;
		Choice.Update(Planner.FindConnections(Drawing, EZoneRoadEnd::Start), Options.MaxDistance);
		Drawing.Start = Choice.GetSelected();
		Planner.InheritLanes(Drawing, Drawing.Start, EZoneRoadEnd::Start);
		Choice.Reset();
		Choice.Update(Planner.FindConnections(Drawing, EZoneRoadEnd::End), Options.MaxDistance);
		Drawing.End = Choice.GetSelected();
		Used = Drawing.Start.Type != EZoneRoadConnectionType::None ? Drawing.Start : Drawing.End;
		Plan = Planner.MakePlan(Drawing);
		FZoneRoadPlanner::BuildPreview(Plan);
		return Plan.IsPossible();
	};
	const auto Build = [&] { return Plan.IsPossible() && Network.ApplyChanges(Plan.Before, Plan.After); };
	/** @return lanes of one road that are linked with exactly one lane of the other, and with nothing else outside of their road. -1 if one has more links. */
	const auto CountPairs = [&](const FZoneRoadId Road, const FZoneRoadId Other)
	{
		int32 Count = 0;
		const FString Prefix = FString::Printf(TEXT("%lld:"), Road.Value);
		const FString OtherPrefix = FString::Printf(TEXT("%lld:"), Other.Value);
		for (const TPair<FString, FLane>& Lane : BuildAll(Network, 0.0).GetLanes())
		{
			int32 NumLinks = 0;
			for (const FString& Link : Lane.Value.Links)
			{
				NumLinks += Lane.Key.StartsWith(Prefix) && Link.StartsWith(OtherPrefix) ? 1 : 0;
			}
			if (NumLinks > 1)
			{
				return -1;
			}
			Count += NumLinks;
		}
		return Count;
	};

	// Aimed between the middle of one lane and that of the next: these two lanes
	struct FAim
	{
		double Side;
		int32 FirstLane;
	};
	for (const FAim& Aim : {FAim{1.9, 0}, FAim{0.6, 0}, FAim{0.4, 1}, FAim{-0.4, 1}, FAim{-0.6, 2}, FAim{-2.5, 2}})
	{
		for (const bool bFromEnd : {true, false})
		{
			const FZoneRoadId Main = Reset();
			const FVector At(50, Aim.Side * LaneWidth, 0);
			const FVector Away(5000, Aim.Side * LaneWidth, 0);
			const FString What = FString::Printf(TEXT("Aimed %.1f lanes to the side, drawn %s"), Aim.Side, bFromEnd ? TEXT("away") : TEXT("towards it"));
			TestTrue(What, (bFromEnd ? Draw(At, Away, Two) : Draw(Away, At, Two)) && Used.Type == EZoneRoadConnectionType::Continue && Used.FirstLane == Aim.FirstLane && Used.NumLanes == 2 && !Used.bAllLanes);
			TestTrue(What + TEXT(": no junction"), Build() && Network.GetRoads().Num() == 2);
			TestEqual(What + TEXT(": lane for lane"), CountPairs(Plan.NewRoads[0], Main), 2);
			const TArray<FZoneLaneDesc>& Lanes = Network.FindProfile(Network.FindRoad(Plan.NewRoads[0])->Profile)->Lanes;
			for (int32 Index = 0; Index < 2; ++Index)
			{
				const bool bSame = Lanes[bFromEnd ? Index : 1 - Index].Direction == Wide.Lanes[Aim.FirstLane + Index].Direction;
				TestTrue(What + TEXT(": the directions of the other road"), Lanes.Num() == 2 && bSame == bFromEnd);
			}
		}
	}

	// The rest of the lanes are for another road, and then none are left
	FZoneRoadId Main = Reset();
	TestTrue(TEXT("Two of four"), Draw(FVector(50, 1.0 * LaneWidth, 0), FVector(5000, 2500, 0), Two) && Build());
	const FZoneRoadId First = Plan.NewRoads[0];
	TestTrue(TEXT("Not in lanes that are taken"), Draw(FVector(50, 0.5 * LaneWidth, 0), FVector(5000, -2500, 0), Two) && Used.FirstLane == 2 && Build());
	const FZoneRoadId Second = Plan.NewRoads[0];
	TestTrue(TEXT("A fork without a junction"), Network.GetRoads().Num() == 3 && CountPairs(First, Main) == 2 && CountPairs(Second, Main) == 2 && CountPairs(First, Second) == 0);
	{
		const FZoneRoadPlanner Planner(Network, {FVector::ZeroVector}, Options);
		for (const FZoneRoadConnection& Option : Planner.FindConnections(FVector(50, 0, 0), EZoneRoadEnd::Start, Network.FindRoad(First)->Profile))
		{
			TestTrue(TEXT("Nothing more at this end"), Option.Type != EZoneRoadConnectionType::Continue && Option.Type != EZoneRoadConnectionType::RoadEnd);
		}
	}

	// Lanes that roads go on in cannot be taken away behind them. More lanes are no problem.
	const auto ChangeLane = [&](const double Side)
	{
		const FZoneRoadPlanner Planner(Network, {FVector(-6000, 0, 0), FVector::ZeroVector}, Options);
		Plan = Planner.MakeLaneRemoval(Main, Planner.FindLaneAt(Main, FVector(-3000, Side * LaneWidth, 0)), 0, 99999);
		return Plan.Problem;
	};
	TestTrue(TEXT("Lanes in use stay"), ChangeLane(1.5) == EZoneRoadProblem::NoWayOn && ChangeLane(-0.5) == EZoneRoadProblem::NoWayOn);
	{
		FZoneRoadStretch Stretch;
		Stretch.Road = Main;
		Stretch.To = 99999.0;
		Stretch.Side = EZoneRoadSide::Right; // comes from the end
		Plan = FZoneRoadPlanner(Network, {FVector(-6000, 0, 0), FVector::ZeroVector}, Options).MakeLanePlan({Stretch}, Network.FindRoad(First)->Profile);
		TestTrue(TEXT("One more that comes back"), Build() && CountPairs(First, Main) == 2 && CountPairs(Second, Main) == 2);
		Stretch.Side = EZoneRoadSide::Left; // leads to the end, where nothing goes on
		Plan = FZoneRoadPlanner(Network, {FVector(-6000, 0, 0), FVector::ZeroVector}, Options).MakeLanePlan({Stretch}, Network.FindRoad(First)->Profile);
		TestTrue(TEXT("Not one that leads nowhere"), Plan.Problem == EZoneRoadProblem::NoWayOn);
	}

	// More lanes than there are: always as many as were drawn, with their directions if they fit
	struct FMore
	{
		const TCHAR* What;
		TArray<EZoneLaneDirection> Other;
		TArray<EZoneLaneDirection> Drawn;
		TArray<EZoneLaneDirection> Expected;
	};
	const FMore Mores[] =
	{
		{TEXT("Two away on the wrong side"), {Go, Come}, {Come, Go, Go}, {Go, Go, Come}},
		{TEXT("Two away on the right side"), {Go, Come}, {Go, Go, Come}, {Go, Go, Come}},
		{TEXT("Two back"), {Go, Come}, {Come, Come, Go}, {Go, Come, Come}},
		{TEXT("One more each way"), {Go, Come}, {Come, Come, Go, Go}, {Go, Go, Come, Come}},
		{TEXT("Only away"), {Go, Come}, {Go, Go, Go}, {Go, Go, Come}},
		{TEXT("Both ways out of a one way road"), {Go}, {Go, Come}, {Go, Go}},
		{TEXT("Three each way out of two"), {Come, Come, Go, Go}, {Go, Go, Go, Come, Come, Come}, {Come, Come, Come, Go, Go, Go}},
	};
	for (const FMore& More : Mores)
	{
		for (const bool bFromEnd : {true, false})
		{
			for (const double Bend : {0.0, 2500.0})
			{
				const FString What = FString::Printf(TEXT("%s, drawn %s, %.0f to the side"), More.What, bFromEnd ? TEXT("away") : TEXT("towards it"), Bend);
				const auto Turned = [&](TArray<EZoneLaneDirection> Lanes)
				{
					if (!bFromEnd)
					{
						Algo::Reverse(Lanes);
						for (EZoneLaneDirection& Lane : Lanes)
						{
							Lane = Lane == Go ? Come : Go;
						}
					}
					return Lanes;
				};
				Network = FZoneRoadNetwork();
				Main = Network.CreateRoad(Network.AddProfile(MakeLanes(More.Other)), MakeLine(FVector(-6000, 0, 0), FVector::ZeroVector));
				const FVector At(50, 0, 0);
				const FVector Away(5000, Bend, 0);
				const FZoneLaneProfile Lanes = MakeLanes(Turned(More.Drawn));
				if (!TestTrue(What, (bFromEnd ? Draw(At, Away, Lanes) : Draw(Away, At, Lanes)) && Used.Type == EZoneRoadConnectionType::Continue
					&& Used.NumExtraLanes == More.Drawn.Num() - More.Other.Num() && Build() && Network.GetRoads().Num() == 3))
				{
					continue;
				}
				const FZoneRoadId New = Plan.NewRoads[0];
				const TArray<FZoneLaneDesc>& Built = Network.FindProfile(Network.FindRoad(New)->Profile)->Lanes;
				const TArray<EZoneLaneDirection> Expected = Turned(More.Expected);
				bool bSame = Built.Num() == Expected.Num();
				for (int32 Index = 0; bSame && Index < Built.Num(); ++Index)
				{
					bSame = Built[Index].Direction == Expected[Index];
				}
				TestTrue(What + TEXT(": lanes"), bSame);
				for (const FZoneRoadId Road : {Main, New})
				{
					int32 NoWayOn, NoWayIn;
					CountDeadEnds(Network, Road, NoWayOn, NoWayIn);
					TestTrue(What + TEXT(": every lane is connected"), NoWayOn == 0 && NoWayIn == 0);
				}

				// The lanes that both roads have lie in one line
				const auto GetPlaces = [&](const FZoneRoadId Road, const EZoneRoadEnd End)
				{
					TArray<double> Places;
					const FZoneLaneProfile& Profile = *Network.FindProfile(Network.FindRoad(Road)->Profile);
					for (int32 Index = 0; Index < Profile.Lanes.Num(); ++Index)
					{
						Places.Add(UE::ZoneGraphRegions::GetLanePlace(*Network.FindRoad(Road), End, Profile, Index, 1).Y);
					}
					return Places;
				};
				const TArray<double> NewPlaces = GetPlaces(New, bFromEnd ? EZoneRoadEnd::Start : EZoneRoadEnd::End);
				for (const double Place : GetPlaces(Main, EZoneRoadEnd::End))
				{
					TestTrue(What + TEXT(": straight on"), NewPlaces.ContainsByPredicate([Place](const double Other) { return FMath::Abs(Other - Place) < 1.0; }));
				}
			}
		}
	}
	Network = FZoneRoadNetwork();
	Main = Network.CreateRoad(Network.AddProfile(Two), MakeLine(FVector(-6000, 0, 0), FVector::ZeroVector));
	Network.CreateRoad(Network.AddProfile(Two), MakeLine(FVector(500, -3000, 0), FVector(500, 3000, 0)));
	TestTrue(TEXT("Not wider where another road lies"), !Draw(FVector(50, 0, 0), FVector(6000, 0, 0), MakeLanes({Go, Go, Come})) || Used.Type != EZoneRoadConnectionType::Continue);

	// A road between two others
	Main = Reset();
	const FZoneRoadId Far = Network.CreateRoad(Network.AddProfile(Wide), MakeLine(FVector(6000, 0, 0), FVector(12000, 0, 0)));
	TestTrue(TEXT("The far end takes the lanes that fit the start"), Draw(FVector(50, 0, 0), FVector(5950, 1.0 * LaneWidth, 0), Two) && Build()
		&& CountPairs(Plan.NewRoads[0], Main) == 2 && CountPairs(Plan.NewRoads[0], Far) == 2);

	// Anything else needs a junction, and nearly a right angle
	Main = Reset();
	TestTrue(TEXT("Not at 45 degrees"), !Draw(FVector(-3000, 100, 0), FVector(0, 3100, 0), Two) || Plan.Junctions.IsEmpty());
	TestTrue(TEXT("Across"), Draw(FVector(-3000, 100, 0), FVector(-3000, 5000, 0), Two) && Used.Type == EZoneRoadConnectionType::RoadMiddle && Build() && Network.GetRoads().Num() == 4);
	Main = Reset();
	TestTrue(TEXT("Round a corner"), Draw(FVector(50, 0, 0), FVector(50, 5000, 0), Two) && Used.Type == EZoneRoadConnectionType::RoadEnd && Build() && Network.GetRoads().Num() == 3);

	// Anywhere near an end, with any lanes: if the road goes on, every one of its lanes does, and nothing that was linked before is cut off
	FRandomStream Random(5);
	int32 NumContinued = 0;
	int32 NumWidened = 0;
	for (int32 Index = 0; Index < 200; ++Index)
	{
		if (Index % 4 == 0)
		{
			Main = Reset();
		}
		TArray<EZoneLaneDirection> Lanes;
		for (int32 Count = Random.RandRange(1, 6); Count > 0; --Count)
		{
			Lanes.Add(Random.RandHelper(2) == 0 ? Go : Come);
		}
		const FVector At(Random.FRandRange(0.0, 200.0), Random.FRandRange(-2.5, 2.5) * LaneWidth, 0);
		const FVector Away = At + FRotator(0, Random.FRandRange(-80.0, 80.0), 0).Vector() * Random.FRandRange(2000.0, 6000.0);
		const int32 PairsBefore = [&]
		{
			int32 Count = 0;
			for (const FZoneRoadId User : Network.FindRoadsOfLanes(FZoneRoadEndRef(Main, EZoneRoadEnd::End)))
			{
				Count += User.IsValid() ? 1 : 0;
			}
			return Count;
		}();
		const bool bDrawn = Random.RandHelper(2) == 0 ? Draw(At, Away, MakeLanes(Lanes)) : Draw(Away, At, MakeLanes(Lanes));
		if (!bDrawn || Used.Type != EZoneRoadConnectionType::Continue || Used.Road != Main || !Build())
		{
			continue;
		}
		++NumContinued;
		const int32 NumLanes = Network.FindProfile(Network.FindRoad(Plan.NewRoads[0])->Profile)->Lanes.Num();
		TestEqual(TEXT("As many lanes as were drawn"), NumLanes, Lanes.Num());
		if (Used.NumExtraLanes > 0)
		{
			++NumWidened;
			for (const FZoneRoadId Road : {Main, Plan.NewRoads[0]})
			{
				int32 NoWayOn, NoWayIn;
				CountDeadEnds(Network, Road, NoWayOn, NoWayIn);
				TestTrue(TEXT("Every lane of a wider road is connected"), NoWayOn == 0 && NoWayIn == 0);
			}
			continue;
		}
		int32 Pairs = 0;
		for (const FZoneRoadId User : Network.FindRoadsOfLanes(FZoneRoadEndRef(Main, EZoneRoadEnd::End)))
		{
			Pairs += User.IsValid() ? 1 : 0;
		}
		TestEqual(TEXT("Every lane goes on"), CountPairs(Plan.NewRoads[0], Main), NumLanes);
		TestEqual(TEXT("So do those that did before"), Pairs, PairsBefore + NumLanes);
	}
	AddInfo(FString::Printf(TEXT("Random ends: %d of 200 go on, %d of them with more lanes"), NumContinued, NumWidened));
	TestTrue(TEXT("Many fit"), NumContinued > 40 && NumWidened > 5);

	// The tool
	FTestWorldWrapper WorldWrapper;
	if (!TestTrue(TEXT("World"), WorldWrapper.CreateTestWorld(EWorldType::Game)))
	{
		return false;
	}
	WorldWrapper.BeginPlayInTestWorld();
	UZoneGraphRegionSubsystem* Subsystem = WorldWrapper.GetTestWorld()->GetSubsystem<UZoneGraphRegionSubsystem>();
	const TStrongObjectPtr<UZoneRoadTool> Tool(NewObject<UZoneRoadTool>(WorldWrapper.GetTestWorld()));
	Tool->Profile = FZoneLaneProfileRef(MakeOneWay());
	Tool->bPlayerChoosesLanes = true;
	Tool->Refresh(FVector::ZeroVector);
	TestTrue(TEXT("First a lane, then a road"), !Tool->HasLanes() && !Tool->PlaceStartOrBuild() && Tool->Start.Options.IsEmpty());
	Tool->ClickLane(0, F);
	Tool->ClickLane(2, B);
	Tool->ClickLane(3, B);
	Tool->Refresh(FVector::ZeroVector);
	TestTrue(TEXT("Start"), Tool->PlaceStartOrBuild());
	Tool->Refresh(FVector(5000, 0, 0));
	TestEqual(TEXT("Three lanes"), Tool->Plan.Preview.Num(), 3);
	Tool->ClickLane(1, F);
	Tool->ClickLane(1, B);
	Tool->ClickLane(1, B);
	Tool->Refresh(FVector(5000, 0, 0));
	TestTrue(TEXT("Lanes can change while drawing"), Tool->HasStart());
	while (Tool->Lanes.GetNumLanes() > 0)
	{
		const int32 Column = Tool->Lanes.GetColumns().IndexOfByPredicate([](const EZoneRoadLaneChoice Choice) { return Choice != EZoneRoadLaneChoice::None; });
		Tool->ClickLane(Column, Tool->Lanes.GetColumns()[Column]);
	}
	Tool->Refresh(FVector(5000, 0, 0));
	TestTrue(TEXT("No lanes, no road"), !Tool->CanBuild() && !Tool->PlaceStartOrBuild() && Tool->Plan.Preview.IsEmpty());
	Tool->ClickLane(0, F);
	Tool->ClickLane(2, B);
	Tool->Refresh(FVector(5000, 0, 0));
	TestTrue(TEXT("Built with the lanes that were chosen"), Tool->PlaceStartOrBuild() && Subsystem->GetNetwork().GetRoads().Num() == 1
		&& Subsystem->GetNetwork().FindProfile(Subsystem->GetNetwork().GetRoads().CreateConstIterator()->Value.Profile)->Lanes.Num() == 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FZoneRoadAnyDrawingTest, "ZoneGraphRegions.AnyDrawing", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

/** The tool as a player uses it, for thousands of frames: any lanes, the cursor in small steps, near ends, openings and other roads. Whatever is possible must hold together. */
bool FZoneRoadAnyDrawingTest::RunTest(const FString& Parameters)
{
	using namespace UE::ZoneGraphRegions::Tests;
	const FSettingsScope SettingsScope;
	FTestWorldWrapper WorldWrapper;
	if (!TestTrue(TEXT("World"), WorldWrapper.CreateTestWorld(EWorldType::Game)))
	{
		return false;
	}
	WorldWrapper.BeginPlayInTestWorld();
	UZoneGraphRegionSubsystem* Subsystem = WorldWrapper.GetTestWorld()->GetSubsystem<UZoneGraphRegionSubsystem>();
	TStrongObjectPtr<UZoneRoadTool> Tool(NewObject<UZoneRoadTool>(WorldWrapper.GetTestWorld()));
	Tool->Profile = FZoneLaneProfileRef(MakeOneWay());
	Tool->bPlayerChoosesLanes = true;

	FZoneLaneProfile TwoWay = MakeOneWay();
	TwoWay.Lanes[0].Width = 300.0f;
	TwoWay.Lanes.Add_GetRef(FZoneLaneDesc(TwoWay.Lanes[0])).Direction = EZoneLaneDirection::Backward;
	const auto MakeLevel = [&TwoWay]
	{
		FZoneRoadNetwork Network;
		const FZoneLaneProfileRef Lanes = Network.AddProfile(TwoWay);
		FZoneRoad Crossing = MakeLevelCrossing(FVector::ZeroVector);
		for (FZoneRoadJunctionEntry& Entry : Crossing.Entries)
		{
			Entry.Profile = Lanes;
		}
		Crossing.Entries[2].Road = FZoneRoadEndRef(Network.CreateRoad(Lanes, MakeLine(FVector(-5000, 0, 0), FVector(-600, 0, 0))), EZoneRoadEnd::End);
		Network.AddRoad(Crossing);
		Network.CreateRoad(Lanes, MakeLine(FVector(2500, 0, 0), FVector(5000, 1500, 0)));
		Network.CreateRoad(Lanes, MakeLine(FVector(-3000, 2500, 0), FVector(0, 3500, 0)));
		return Network;
	};

	const auto ChooseLanes = [&Tool](const int32 Count, TFunctionRef<EZoneRoadLaneChoice()> GetDirection)
	{
		Tool->Lanes = FZoneRoadLaneSelection();
		for (int32 Index = 0; Index < Count; ++Index)
		{
			Tool->ClickLane(Tool->Lanes.GetColumns().Num() - 1, GetDirection());
		}
	};

	// Started where a road ends or at an opening, with the cursor still near it: the other end must not go to the same place
	Subsystem->SetNetwork(MakeLevel());
	const FVector EndOfRoad(5000, 1500, 0);
	const FVector Opening(600, 0, 0);
	int32 NumAway = 0;
	for (const FVector& Place : {EndOfRoad, Opening})
	{
		for (const int32 NumLanes : {1, 2, 3})
		{
			ChooseLanes(NumLanes, [] { return EZoneRoadLaneChoice::Forward; });
			for (const FVector& Offset : {FVector(0, 0, 0), FVector(70, 0, 0), FVector(-60, 40, 0), FVector(200, -300, 0)})
			{
				Tool->Cancel();
				Tool->Refresh(Place + Offset);
				Tool->PlaceStartOrBuild();
				for (int32 X = -10; X <= 10; ++X)
				{
					for (int32 Y = -10; Y <= 10; ++Y)
					{
						Tool->Refresh(Place + FVector(X, Y, 0) * 70.0);
						const FZoneRoadConnection Start = Tool->Start.GetSelected();
						const FZoneRoadConnection End = Tool->End.GetSelected();
						if (Start.Type != EZoneRoadConnectionType::None && Start.Type == End.Type && Start.Type != EZoneRoadConnectionType::Junction && Start.Type != EZoneRoadConnectionType::RoadMiddle)
						{
							TestFalse(TEXT("Not both ends at one place"), Start.Road == End.Road && Start.End == End.End && Start.Entry == End.Entry);
						}
						NumAway += Tool->CanBuild() && Start.Type != EZoneRoadConnectionType::None ? 1 : 0;
					}
				}
			}
		}
	}
	AddInfo(FString::Printf(TEXT("%d short roads away from their start"), NumAway));
	TestTrue(TEXT("A short road can lead away from its start"), NumAway > 500);

	FRandomStream Random(11);
	int32 NumFrames = 0;
	int32 NumPossible = 0;
	int32 NumBuilt = 0;
	for (int32 Index = 0; Index < 400; ++Index)
	{
		if (Index % 8 == 0)
		{
			Subsystem->SetNetwork(MakeLevel());
		}
		Tool->Cancel();
		ChooseLanes(Random.RandRange(1, 5), [&Random] { return Random.RandHelper(2) == 0 ? EZoneRoadLaneChoice::Forward : EZoneRoadLaneChoice::Backward; });

		// Near the end of a road or an opening, or anywhere
		TArray<FVector> Places;
		for (const TPair<FZoneRoadId, FZoneRoad>& Road : Subsystem->GetNetwork().GetRoads())
		{
			for (const FZoneRoadPoint& Point : Road.Value.Points)
			{
				Places.Add(Point.Position);
			}
			for (const FZoneRoadJunctionEntry& Entry : Road.Value.Entries)
			{
				Places.Add(Entry.Position);
			}
		}
		const auto PickPlace = [&]
		{
			const FVector Near = Random.RandHelper(5) > 0 ? Places[Random.RandHelper(Places.Num())] : FVector(Random.FRandRange(-6000.0, 6000.0), Random.FRandRange(-5000.0, 5000.0), 0.0);
			return Near + FVector(Random.FRandRange(-400.0, 400.0), Random.FRandRange(-400.0, 400.0), 0.0);
		};
		FVector Cursor = PickPlace();
		Tool->Refresh(Cursor);
		Tool->PlaceStartOrBuild();
		for (int32 Leg = Random.RandRange(1, 3); Leg > 0; --Leg)
		{
			const FVector From = Cursor;
			const FVector To = PickPlace();
			const int32 Steps = Random.RandRange(4, 25);
			for (int32 Step = 0; Step <= Steps; ++Step)
			{
				Cursor = FMath::Lerp(From, To, FMath::Square(static_cast<double>(Step) / Steps)); // slowly away from the start
				Tool->Refresh(Cursor);
				++NumFrames;
				if (Tool->CanBuild())
				{
					++NumPossible;
					for (const FZoneRoadId Id : Tool->Plan.NewRoads)
					{
						TestTrue(TEXT("Every new road is in the plan"), Tool->Plan.After.FindRoad(Id) != nullptr);
					}
				}
				if (Random.RandHelper(12) == 0)
				{
					Tool->SelectNext();
				}
				if (Random.RandHelper(20) == 0)
				{
					Tool->SelectNextStart();
				}
			}
			if (Leg > 1)
			{
				Tool->AddBend();
			}
		}
		NumBuilt += Tool->CanBuild() && Tool->PlaceStartOrBuild() ? 1 : 0;
	}
	AddInfo(FString::Printf(TEXT("%d frames, %d possible, %d roads built"), NumFrames, NumPossible, NumBuilt));
	TestTrue(TEXT("Many were built"), NumBuilt > 40);
	Tool.Reset(); // it is in the world
	WorldWrapper.DestroyTestWorld(true);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FZoneRoadToolTest, "ZoneGraphRegions.Tool", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FZoneRoadToolTest::RunTest(const FString& Parameters)
{
	using namespace UE::ZoneGraphRegions::Tests;
	const FSettingsScope SettingsScope;

	// The choice at one end
	const auto MakeOption = [](const EZoneRoadConnectionType Type, const int32 Road, const double Distance, const EZoneRoadProblem Problem = EZoneRoadProblem::None)
	{
		FZoneRoadConnection Option;
		Option.Type = Type;
		Option.Road.Value = Road;
		Option.Distance = Distance;
		Option.Problem = Problem;
		return Option;
	};
	const FZoneRoadConnection Blocked = MakeOption(EZoneRoadConnectionType::Continue, 1, 10, EZoneRoadProblem::TurnTooSharp);
	const FZoneRoadConnection A = MakeOption(EZoneRoadConnectionType::RoadEnd, 1, 100);
	const FZoneRoadConnection B = MakeOption(EZoneRoadConnectionType::RoadEnd, 2, 200);
	const FZoneRoadConnection None = MakeOption(EZoneRoadConnectionType::None, 0, 0);
	FZoneRoadConnectionChoice Choice;
	Choice.Update({Blocked, A, B, None}, 500);
	TestTrue(TEXT("The best that is possible"), Choice.GetSelected().IsSameAs(A));
	Choice.Update({Blocked, B, A, None}, 500);
	TestTrue(TEXT("Follows the best one"), Choice.GetSelected().IsSameAs(B));
	Choice.SelectNext();
	TestTrue(TEXT("The next one"), Choice.GetSelected().IsSameAs(A));
	Choice.Update({B, A, Blocked, None}, 500);
	TestTrue(TEXT("Stays, and so does the order"), Choice.GetSelected().IsSameAs(A) && Choice.Options[0].IsSameAs(Blocked) && Choice.Options[1].IsSameAs(B));
	Choice.Update({B, MakeOption(EZoneRoadConnectionType::RoadEnd, 1, 550), None}, 500);
	TestTrue(TEXT("Stays a little beyond the limit"), Choice.GetSelected().IsSameAs(A) && Choice.Options.Num() == 3);
	Choice.Update({B, None}, 500);
	TestTrue(TEXT("Gone: back to the best one"), Choice.GetSelected().IsSameAs(B) && !Choice.bSelectedByPlayer);
	Choice.SelectNext();
	Choice.SelectNext();
	TestTrue(TEXT("All the way round"), Choice.GetSelected().IsSameAs(B));
	Choice.Update({Blocked}, 500);
	Choice.SelectNext();
	TestTrue(TEXT("Only blocked ones: the first is shown with its reason"), Choice.GetSelected().Problem == EZoneRoadProblem::TurnTooSharp);

	// A player at work
	FTestWorldWrapper WorldWrapper;
	if (!TestTrue(TEXT("World"), WorldWrapper.CreateTestWorld(EWorldType::Game)))
	{
		return false;
	}
	WorldWrapper.BeginPlayInTestWorld();
	UWorld* World = WorldWrapper.GetTestWorld();
	UZoneGraphRegionSubsystem* Subsystem = World->GetSubsystem<UZoneGraphRegionSubsystem>();
	const auto NumRoads = [Subsystem] { return Subsystem->GetNetwork().GetRoads().Num(); };
	Subsystem->CreateRoad(MakeStreet(), MakeLine(FVector(-5000, 0, 0), FVector(5000, 0, 0)), FZoneGraphTagMask::None);
	const TStrongObjectPtr<UZoneRoadTool> Tool(NewObject<UZoneRoadTool>(World));
	Tool->Profile = FZoneLaneProfileRef(MakeStreet());
	Tool->Refresh(FVector(0, 6000, 0));
	TestTrue(TEXT("Nothing to connect to"), Tool->Start.Options.Num() == 1 && !Tool->CanBuild());
	TestFalse(TEXT("No bend before the start"), Tool->AddBend());
	TestTrue(TEXT("Start"), Tool->PlaceStartOrBuild() && Tool->HasStart());
	Tool->Refresh(FVector(50, 5990, 0));
	TestFalse(TEXT("Too short to be built"), Tool->PlaceStartOrBuild());
	Tool->Refresh(FVector(1000, 3000, 0));
	TestTrue(TEXT("A bend"), Tool->AddBend());
	Tool->Refresh(FVector(1000, 300, 0));
	TestTrue(TEXT("Into the middle"), Tool->CanBuild() && Tool->End.GetSelected().Type == EZoneRoadConnectionType::RoadMiddle && !Tool->Plan.Preview.IsEmpty());
	TestEqual(TEXT("Nothing changed yet"), NumRoads(), 1);
	TestTrue(TEXT("Build"), Tool->PlaceStartOrBuild() && !Tool->HasStart());
	TestEqual(TEXT("Two halves, the new road and a junction"), NumRoads(), 4);

	Tool->Refresh(FVector(-4500, -250, 0));
	TestTrue(TEXT("Start alongside"), Tool->PlaceStartOrBuild());
	Tool->Refresh(FVector(400, -250, 0));
	TestTrue(TEXT("Another lane"), Tool->CanBuild() && Tool->Plan.bAddsLane && Tool->End.GetSelected().Type == EZoneRoadConnectionType::AddLane && !Tool->Plan.Preview.IsEmpty());
	TestTrue(TEXT("Add it"), Tool->PlaceStartOrBuild() && !Tool->HasStart());
	TestEqual(TEXT("The same roads, one wider"), NumRoads(), 4);
	TestEqual(TEXT("One profile was made"), Subsystem->GetNetwork().GetMadeProfiles().Num(), 1);

	Tool->SetMode(EZoneRoadToolMode::Remove);
	Tool->SelectNext();
	Tool->Refresh(FVector(-4000, -250, 0));
	TestTrue(TEXT("A lane under the cursor"), Tool->RemovalTarget == EZoneRoadRemovalTarget::Lane && Tool->Plan.Preview.Num() == 1 && Tool->BeginRemoval() && Tool->EndRemoval());
	TestTrue(TEXT("As wide as before"), NumRoads() == 4 && !Subsystem->GetNetwork().GetRoads().FilterByPredicate([](const TPair<FZoneRoadId, FZoneRoad>& Road)
		{ return Road.Value.Type == EZoneRoadType::Road && Road.Value.Profile.ID != MakeStreet().ID; }).Num());
	Tool->SelectNext();
	Tool->Refresh(FVector(-4000, 100, 0));
	TestTrue(TEXT("A road under the cursor"), Tool->HasRoadToRemove() && Tool->bRemovesWholeRoad && Tool->BeginRemoval());
	Tool->Refresh(FVector(-2000, 100, 0));
	TestTrue(TEXT("A part of it"), !Tool->bRemovesWholeRoad && Tool->EndRemoval());
	TestEqual(TEXT("One part more"), NumRoads(), 5);
	Tool->Refresh(FVector(1000, 3000, 0));
	TestTrue(TEXT("A whole road"), Tool->BeginRemoval() && Tool->EndRemoval());
	TestEqual(TEXT("The others stay connected"), NumRoads(), 4);
	Tool->Refresh(FVector(3000, 0, 0));
	Tool->BeginRemoval();
	Subsystem->SetNetwork(FZoneRoadNetwork());
	Tool->Refresh(FVector(3000, 0, 0));
	TestFalse(TEXT("A road that is gone meanwhile"), Tool->EndRemoval());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FZoneRoadLevelTest, "ZoneGraphRegions.LevelRoads", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FZoneRoadLevelTest::RunTest(const FString& Parameters)
{
	using namespace UE::ZoneGraphRegions::Tests;
	const FSettingsScope SettingsScope;
	UZoneGraphRegionsSettings* Settings = GetMutableDefault<UZoneGraphRegionsSettings>();
	const TGuardValue<double> SizeGuard(Settings->RegionSize, TestRegionSize);
	const TGuardValue<FZoneGraphTag> PortalGuard(Settings->PortalTag, TestPortalTag);
	const TGuardValue<FZoneGraphTag> ClosedGuard(Settings->ClosedLaneTag, TestClosedTag);
	const TGuardValue<bool> LevelGuard(Settings->bUseLevelRoads, true);

	FTestWorldWrapper WorldWrapper;
	if (!TestTrue(TEXT("World"), WorldWrapper.CreateTestWorld(EWorldType::Game)))
	{
		return false;
	}
	UWorld* World = WorldWrapper.GetTestWorld();
	UZoneGraphRegionSubsystem* Subsystem = World->GetSubsystem<UZoneGraphRegionSubsystem>();
	UZoneGraphSubsystem* ZoneGraph = World->GetSubsystem<UZoneGraphSubsystem>();

	// The level: one road with an actor and the graph from the editor
	FZoneRoadNetwork Level;
	const FZoneRoad LevelRoad = MakeLevelRoad(FVector(1000, 1000, 0), FVector(9000, 1000, 0));
	Level.AddRoad(LevelRoad);
	AActor* RoadActor = World->SpawnActor<AActor>();
	AZoneRoadLevelData* LevelData = World->SpawnActor<AZoneRoadLevelData>();
	LevelData->SetRoads(Level, {{LevelRoad.Source, RoadActor}});

	FZoneRoadNetwork Baked = Level;
	Baked.MarkAllChanged();
	FZoneGraphRegionBuilder Builder;
	AZoneGraphData* Graph = World->SpawnActor<AZoneGraphData>();
	ZoneGraph->UnregisterZoneGraphData(*Graph);
	Graph->GetStorageMutable() = MoveTemp(Builder.Build(TakeInput(Baked, 0.0)).Regions[0].Storage);
	const FZoneGraphDataHandle BakedHandle = ZoneGraph->RegisterZoneGraphData(*Graph);

	int32 NumRemoved = 0;
	const FDelegateHandle Handle = Subsystem->OnPublished.AddLambda([&](const FZoneGraphRegionPublish& Publish)
	{
		FZoneGraphLaneHandle Lane(0, BakedHandle);
		NumRemoved += Publish.FindLane(Lane, Lane) == EZoneLaneFate::Removed && !Lane.IsValid() ? 1 : 0;
	});

	WorldWrapper.BeginPlayInTestWorld();
	const auto CountGraphs = [ZoneGraph]
	{
		int32 Count = 0;
		for (const FRegisteredZoneGraphData& Registered : ZoneGraph->GetRegisteredZoneGraphData())
		{
			Count += Registered.bInUse && Registered.ZoneGraphData && !Registered.ZoneGraphData->GetStorage().Lanes.IsEmpty() ? 1 : 0;
		}
		return Count;
	};
	const TArray<FZoneRoadId> Roads = Subsystem->FindRoadsOfActor(RoadActor);
	if (!TestEqual(TEXT("The road is there when play begins"), Roads.Num(), 1))
	{
		return false;
	}
	FZoneLaneKey Lane;
	Lane.Road = Roads[0];
	Lane.EndEntry = static_cast<int32>(EZoneRoadEnd::End);
	TestTrue(TEXT("With lanes"), ZoneGraph->IsLaneValid(Subsystem->FindLane(Lane)));
	TestTrue(TEXT("The graph from the editor is gone"), !Graph->IsRegistered() && CountGraphs() == 1);
	TestEqual(TEXT("Its lanes were announced as removed"), NumRemoved, 1);
	TestTrue(TEXT("Known as a level road"), Subsystem->IsLevelRoad(Roads[0]) && Subsystem->GetRoadActor(Roads[0]) == RoadActor);

	// The player builds onto it and removes a part
	bool bStart = false;
	bool bEnd = false;
	const FZoneRoadId Side = Subsystem->CreateConnectedRoad(MakeStreet(), MakeLine(FVector(5000, 6000, 0), FVector(5000, 1200, 0)), FZoneGraphTagMask::None, FZoneRoadConnectOptions(), bStart, bEnd);
	Subsystem->Flush();
	TestTrue(TEXT("Connected"), bEnd && Subsystem->FindRoadsOfActor(RoadActor).Num() == 2 && !Subsystem->IsLevelRoad(Side));
	for (const FZoneRoadId Part : Subsystem->FindRoadsOfActor(RoadActor))
	{
		Subsystem->DestroyRoad(Part);
	}
	Subsystem->Flush();
	TestTrue(TEXT("Removed"), Subsystem->FindRoadsOfActor(RoadActor).IsEmpty() && !Subsystem->FindLane(Lane).IsValid());

	// Loading keeps what the player did, a new game does not
	const FZoneRoadNetwork Saved = Subsystem->GetNetworkCopy();
	Subsystem->SetNetwork(FZoneRoadNetwork());
	Subsystem->Flush();
	TestTrue(TEXT("New game: as the designer made it"), Subsystem->FindRoadsOfActor(RoadActor).Num() == 1 && Subsystem->GetNetwork().GetRoads().Num() == 1);
	Subsystem->SetNetwork(Saved);
	Subsystem->Flush();
	TestTrue(TEXT("Loaded: the level road stays removed"), Subsystem->FindRoadsOfActor(RoadActor).IsEmpty() && Subsystem->GetNetwork().FindRoad(Side));

	// The designer changes the level after the game was saved: moves the road and adds another
	FZoneRoad MovedRoad = LevelRoad;
	MovedRoad.Points = MakeLine(FVector(1000, 3000, 0), FVector(9000, 3000, 0));
	FZoneRoadNetwork NewLevel;
	NewLevel.AddRoad(MovedRoad);
	NewLevel.AddRoad(MakeLevelRoad(FVector(1000, -3000, 0), FVector(9000, -3000, 0)));
	LevelData->SetRoads(NewLevel, {{LevelRoad.Source, RoadActor}});
	const auto IsSaved = [&]
	{
		const FZoneRoadNetwork Now = Subsystem->GetNetworkCopy();
		return FZoneRoadNetwork::StaticStruct()->CompareScriptStruct(&Saved, &Now, PPF_None);
	};
	Subsystem->SetNetwork(Saved);
	Subsystem->Flush();
	TestTrue(TEXT("A saved game sees nothing of it"), IsSaved());
	Subsystem->SetNetwork(FZoneRoadNetwork());
	Subsystem->Flush();
	TestTrue(TEXT("A new game does"), Subsystem->GetNetwork().GetRoads().Num() == 2 && Subsystem->GetNetwork().FindRoad(Subsystem->FindRoadsOfActor(RoadActor)[0])->Points[0].Position.Y == 3000.0);

	// The first road of a level that had none when the game was saved
	LevelData->Destroy();
	Subsystem->SetNetwork(FZoneRoadNetwork());
	const FZoneRoadNetwork SavedEmpty = Subsystem->GetNetworkCopy();
	TestTrue(TEXT("No roads"), SavedEmpty.GetRoads().IsEmpty());
	World->SpawnActor<AZoneRoadLevelData>()->SetRoads(NewLevel, {});
	Subsystem->SetNetwork(SavedEmpty);
	Subsystem->Flush();
	TestTrue(TEXT("A game saved without roads stays without"), Subsystem->GetNetwork().GetRoads().IsEmpty());

	// Through the archive of save games
	TArray<uint8> Bytes;
	{
		FMemoryWriter Writer(Bytes, true);
		FObjectAndNameAsStringProxyArchive Archive(Writer, false);
		Archive.ArIsSaveGame = true;
		FZoneRoadNetwork Copy = Saved;
		FZoneRoadNetwork::StaticStruct()->SerializeItem(Archive, &Copy, nullptr);
	}
	FZoneRoadNetwork Loaded;
	{
		FMemoryReader Reader(Bytes, true);
		FObjectAndNameAsStringProxyArchive Archive(Reader, true);
		Archive.ArIsSaveGame = true;
		FZoneRoadNetwork::StaticStruct()->SerializeItem(Archive, &Loaded, nullptr);
	}
	TestTrue(TEXT("Nothing is lost in a save game"), FZoneRoadNetwork::StaticStruct()->CompareScriptStruct(&Saved, &Loaded, PPF_None));

	Subsystem->OnPublished.Remove(Handle);
	WorldWrapper.DestroyTestWorld(true);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
