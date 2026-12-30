#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Tests/AutomationCommon.h"
#include "ZoneGraphQuery.h"
#include "ZoneGraphRegionBuilder.h"
#include "ZoneGraphRegionData.h"
#include "ZoneGraphRegionSubsystem.h"
#include "ZoneGraphRegionsSettings.h"
#include "ZoneGraphSettings.h"
#include "ZoneGraphSubsystem.h"
#include "ZoneRoadNetwork.h"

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
			const int32 Kind = Random.RandHelper(9);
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

#endif // WITH_DEV_AUTOMATION_TESTS
