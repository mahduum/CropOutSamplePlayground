#include "Misc/AutomationTest.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Mutants/CropoutDayClock.h"
#include "Mutants/CropoutEchoMap.h"
#include "Mutants/CropoutLandMap.h"
#include "Mutants/CropoutHearing.h"
#include "Mutants/CropoutRaidPlanner.h"
#include "Mutants/CropoutSonar.h"
#include "Mutants/CropoutTunnelField.h"
#include "Mutants/CropoutTunnelNetwork.h"

namespace
{
	constexpr EAutomationTestFlags TestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;

	void AddRectangle(FCropoutLandMap& Land, const FVector2D& Min, const FVector2D& Max, const double Z = 0.0)
	{
		const FVector A(Min.X, Min.Y, Z), B(Max.X, Min.Y, Z), C(Max, Z), D(Min.X, Max.Y, Z);
		Land.AddTriangle(A, B, C);
		Land.AddTriangle(A, C, D);
	}

	/** Land in the shape of a U: 200 m wide, water in the middle. A second island lies to the east. */
	FCropoutLandMap MakeLand()
	{
		FCropoutLandMap Land;
		Land.Initialize(FBox2D(FVector2D(-10000.0), FVector2D(25000.0, 10000.0)), 200.0);
		AddRectangle(Land, FVector2D(-10000.0, -10000.0), FVector2D(-4000.0, 10000.0));
		AddRectangle(Land, FVector2D(4000.0, -10000.0), FVector2D(10000.0, 10000.0));
		AddRectangle(Land, FVector2D(-4000.0, -10000.0), FVector2D(4000.0, -4000.0));
		AddRectangle(Land, FVector2D(-4000.0, -4000.0), FVector2D(4000.0, 10000.0), -300.0); // sea floor
		AddRectangle(Land, FVector2D(15000.0, -10000.0), FVector2D(25000.0, 10000.0));
		Land.Finish(-30.0);
		return Land;
	}

	/** Digs until nothing is left to dig, in steps of a frame. */
	void DigAll(FCropoutTunnelNetwork& Network, const FCropoutLandMap& Land, const FCropoutTunnelSettings& Settings, const float Step = 30.f)
	{
		for (int32 Frame = 0; Frame < 100000 && Network.IsDigging(); ++Frame)
		{
			FCropoutDigChanges Changes;
			Network.Advance(Step, Settings, Changes);
			for (const FVector& Target : Changes.UnreachedTargets)
			{
				Network.DigTowards(Target, Land, Settings);
			}
			if (Changes.bGrown || !Changes.Finished.IsEmpty())
			{
				Network.StartWaiting(Land, Settings);
			}
		}
	}

	bool IsUnderLand(const FCropoutTunnelNetwork& Network, const FCropoutLandMap& Land)
	{
		for (const FCropoutTunnelNode& Node : Network.GetRecord().Nodes)
		{
			const FVector To = Node.Parent == INDEX_NONE ? Node.Location : Network.GetRecord().Nodes[Node.Parent].Location;
			if (Node.Location.Z > -300.0 || !Land.IsLineInland(Node.Location, To, 0.0))
			{
				return false;
			}
		}
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCropoutDayClockTest, "Cropout.Mutants.DayClock", TestFlags)

bool FCropoutDayClockTest::RunTest(const FString& Parameters)
{
	FCropoutDayClock Clock;
	Clock.Settings.DayStartHour = 6.f;
	Clock.Settings.NightStartHour = 20.f;
	Clock.Settings.DayMinutes = 10.f;
	Clock.Settings.NightMinutes = 4.f;

	Clock.SetHour(13.f);
	TestEqual(TEXT("Middle of the day"), Clock.GetPhaseProgress(), 0.5f, 0.001f);
	TestEqual(TEXT("Sun at noon stands as placed"), Clock.GetLight(70.f).Elevation, 70.f, 0.01f);
	TestEqual(TEXT("Sun at noon is not turned"), Clock.GetLight(70.f).YawOffset, 0.f, 0.01f);
	TestEqual(TEXT("Noon has no night light"), Clock.GetLight(70.f).NightAmount, 0.f, 0.001f);
	Clock.Advance(5.f * 60.f - 1.f);
	TestTrue(TEXT("Still day"), Clock.GetPhase() == ECropoutDayPhase::Day);
	Clock.Advance(2.f);
	TestTrue(TEXT("Night after half a day"), Clock.GetPhase() == ECropoutDayPhase::Night);
	Clock.SetHour(1.f);
	TestTrue(TEXT("Night after midnight"), Clock.GetPhase() == ECropoutDayPhase::Night);
	TestEqual(TEXT("Middle of the night"), Clock.GetPhaseProgress(), 0.5f, 0.001f);
	Clock.Advance(14.f * 60.f);
	TestEqual(TEXT("One whole day in one step"), Clock.GetHour(), 1.f, 0.01f);

	// The changes come once each, and the light does not jump at them.
	int32 Changes = 0;
	float BiggestJump = 0.f;
	Clock.SetHour(12.f);
	ECropoutDayPhase Phase = Clock.GetPhase();
	FCropoutSkyLightState Light = Clock.GetLight(70.f);
	for (int32 Frame = 0; Frame < 14 * 60 * 30; ++Frame)
	{
		Clock.Advance(1.f / 30.f);
		Changes += Clock.GetPhase() != Phase ? 1 : 0;
		Phase = Clock.GetPhase();
		const FCropoutSkyLightState Next = Clock.GetLight(70.f);
		BiggestJump = FMath::Max3(BiggestJump, FMath::Abs(Next.Elevation - Light.Elevation), FMath::Abs(Next.NightAmount - Light.NightAmount));
		BiggestJump = FMath::Max(BiggestJump, FMath::Abs(Next.YawOffset - Light.YawOffset));
		Light = Next;
	}
	TestEqual(TEXT("Changes in one day"), Changes, 2);
	TestTrue(TEXT("Light changes smoothly"), BiggestJump < 0.1f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCropoutLandMapTest, "Cropout.Mutants.LandMap", TestFlags)

bool FCropoutLandMapTest::RunTest(const FString& Parameters)
{
	const FCropoutLandMap Land = MakeLand();
	TestTrue(TEXT("West is land"), Land.IsLand(Land.GetCell(FVector(-7000.0, 0.0, 0.0))));
	TestFalse(TEXT("Sea floor is no land"), Land.IsLand(Land.GetCell(FVector(0.0, 0.0, 0.0))));
	TestFalse(TEXT("Gap between the islands is no land"), Land.IsLand(Land.GetCell(FVector(12500.0, 0.0, 0.0))));
	TestFalse(TEXT("Outside is no land"), Land.IsLand(Land.GetCell(FVector(90000.0, 0.0, 0.0))));
	TestFalse(TEXT("Shore is not inland"), Land.IsInland(Land.GetCell(FVector(-4100.0, 0.0, 0.0)), 400.0));
	TestTrue(TEXT("Middle is inland"), Land.IsInland(Land.GetCell(FVector(-7000.0, 0.0, 0.0)), 400.0));

	const int32 West = Land.GetCell(FVector(-7000.0, 5000.0, 0.0));
	const int32 East = Land.GetCell(FVector(7000.0, 5000.0, 0.0));
	TArray<float> Distances;
	Land.GetDistances(West, 400.0, Distances);
	TestTrue(TEXT("The way goes around the water"), Distances[East] > 20000.f);
	TestTrue(TEXT("The other island cannot be reached"), Distances[Land.GetCell(FVector(20000.0, 0.0, 0.0))] < 0.f);

	TArray<int32> Path;
	TestTrue(TEXT("Path found"), Land.FindPath({West}, FVector(7000.0, 5000.0, 0.0), 400.0, Path));
	TestTrue(TEXT("Path ends at the target"), Path.Num() > 0 && Path.Last() == East);
	bool bInland = true;
	for (const int32 Cell : Path)
	{
		bInland &= Land.IsInland(Cell, 400.0);
	}
	TestTrue(TEXT("Path is inland"), bInland);
	TestTrue(TEXT("Path towards the other island"), Land.FindPath({West}, FVector(20000.0, 0.0, 0.0), 400.0, Path));
	TestTrue(TEXT("ends at the shore nearest to it"), Path.Num() > 0 && Land.GetLocation(Path.Last()).X > 9000.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCropoutTunnelTest, "Cropout.Mutants.Tunnels", TestFlags)

bool FCropoutTunnelTest::RunTest(const FString& Parameters)
{
	const FCropoutLandMap Land = MakeLand();
	FCropoutTunnelSettings Settings;
	Settings.MaxDigs = 2;
	const FVector Target(7000.0, 5000.0, 0.0);

	for (int32 Seed = 0; Seed < 20; ++Seed)
	{
		FCropoutTunnelNetwork Network;
		TestTrue(TEXT("No nest, no digging"), Network.DigTowards(Target, Land, Settings) == ECropoutDigResult::NoWay);
		Network.PlaceNest(FVector(-7000.0, 5000.0, -Settings.NestDepth), Seed);
		TestTrue(TEXT("Digging starts"), Network.DigTowards(Target, Land, Settings) == ECropoutDigResult::Started);
		TestTrue(TEXT("Same target again"), Network.DigTowards(Target, Land, Settings) == ECropoutDigResult::AlreadyThere);
		DigAll(Network, Land, Settings);
		TestTrue(TEXT("Target reached"), Network.GetDistance2D(Target) <= Settings.SegmentLength);
		TestTrue(TEXT("Tunnel stays under land"), IsUnderLand(Network, Land));
		TestEqual(TEXT("A single tunnel does not join itself"), Network.GetRecord().Links.Num(), 0);

		bool bGentle = true;
		for (const FCropoutTunnelNode& Node : Network.GetRecord().Nodes)
		{
			if (Node.Parent != INDEX_NONE)
			{
				const FVector Step = Node.Location - Network.GetRecord().Nodes[Node.Parent].Location;
				bGentle &= FMath::Abs(Step.Z) <= Step.Size2D() * Settings.MaxSlope + 1.0;
			}
		}
		TestTrue(TEXT("Never too steep"), bGentle);

		// A second target beside the tunnel branches off from it instead of starting at the nest.
		TestTrue(TEXT("Branch starts"), Network.DigTowards(FVector(0.0, -8500.0, 0.0), Land, Settings) != ECropoutDigResult::NoWay);
		DigAll(Network, Land, Settings);
		TArray<TArray<int32>> Runs;
		Network.GetFinishedRuns(Runs);
		int32 Segments = 0;
		for (const TArray<int32>& Run : Runs)
		{
			Segments += Run.Num() - 1;
		}
		TestEqual(TEXT("Every segment is in one run"), Segments, Network.GetRecord().Nodes.Num() - 1);

		TestTrue(TEXT("Other island: as close as possible"), Network.DigTowards(FVector(20000.0, 0.0, 0.0), Land, Settings) == ECropoutDigResult::Started);
		DigAll(Network, Land, Settings);
		TestTrue(TEXT("Still under land"), IsUnderLand(Network, Land));
	}

	// Two neighbouring targets at the same time: one tunnel that branches near them, not two side by side.
	FCropoutTunnelNetwork Network;
	Network.PlaceNest(FVector(-7000.0, 5000.0, -Settings.NestDepth), 1);
	Network.DigTowards(FVector(6500.0, 5000.0, 0.0), Land, Settings);
	TestTrue(TEXT("Second waits for the first"), Network.DigTowards(FVector(7500.0, 5600.0, 0.0), Land, Settings) == ECropoutDigResult::Waits);
	TestTrue(TEXT("Third at a time is refused"), Network.DigTowards(FVector(0.0, -7000.0, 0.0), Land, Settings) == ECropoutDigResult::TooManyDigs);
	DigAll(Network, Land, Settings);
	TestFalse(TEXT("Both come to an end"), Network.IsDigging());
	TestTrue(TEXT("First reached"), Network.GetDistance2D(FVector(6500.0, 5000.0, 0.0)) <= Settings.JoinDistance);
	TestTrue(TEXT("Second reached"), Network.GetDistance2D(FVector(7500.0, 5600.0, 0.0)) <= Settings.JoinDistance);
	TestEqual(TEXT("Nobody waits any more"), Network.GetRecord().Waiting.Num(), 0);
	double Length = 0.0;
	double Longest = 0.0;
	for (const FCropoutTunnelNode& Node : Network.GetRecord().Nodes)
	{
		Longest = FMath::Max<double>(Longest, Node.Distance);
		Length += Node.Parent == INDEX_NONE ? 0.0 : FVector::Dist2D(Node.Location, Network.GetRecord().Nodes[Node.Parent].Location);
	}
	TestTrue(TEXT("No tunnel beside another one"), Length < Longest * 1.2);

	// A tunnel that runs into the far end of another one is linked to it and ends there.
	FCropoutTunnelRecord Crossing;
	const double Z = -Settings.Depth;
	const FVector Course[] = {{-3000.0, 5000.0, Z}, {-3000.0, 6000.0, Z}, {-2000.0, 6000.0, Z}, {-1000.0, 6000.0, Z}};
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(Course); ++Index)
	{
		FCropoutTunnelNode& Node = Crossing.Nodes.AddDefaulted_GetRef();
		Node.Location = Course[Index];
		Node.Parent = Index - 1;
	}
	FCropoutTunnelDig& Dig = Crossing.Digs.AddDefaulted_GetRef();
	Dig.StartNode = 0;
	Dig.EndNode = 0;
	Dig.Path = {{-2000.0, 5000.0, Z}, {-1000.0, 5800.0, Z}, {0.0, 6500.0, Z}};
	Dig.Target = Dig.Path.Last();
	FCropoutTunnelNetwork Joined;
	TestTrue(TEXT("Crossing tunnels loaded"), Joined.Load(Crossing));
	FCropoutDigChanges Changes;
	Joined.Advance(5000.f, Settings, Changes);
	TestEqual(TEXT("They joined"), Joined.GetRecord().Links.Num(), 1);
	TestEqual(TEXT("and the target is not reached yet"), Changes.UnreachedTargets.Num(), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCropoutSonarTest, "Cropout.Mutants.Sonar", TestFlags)

bool FCropoutSonarTest::RunTest(const FString& Parameters)
{
	// Six tunnels from the nest. Two of them are joined at their ends: a loop.
	constexpr int32 NumTunnels = 6;
	constexpr double Length = 1000.0;
	FCropoutTunnelRecord Record;
	Record.Nodes.AddDefaulted_GetRef().Location = FVector(0.0, 0.0, -1000.0);
	for (int32 Index = 0; Index < NumTunnels; ++Index)
	{
		FCropoutTunnelNode& Node = Record.Nodes.AddDefaulted_GetRef();
		Node.Location = Record.Nodes[0].Location + FRotator(0.0, 360.0 * Index / NumTunnels, 0.0).RotateVector(FVector(Length, 0.0, 0.0));
		Node.Parent = 0;
	}
	FCropoutTunnelLink& Link = Record.Links.AddDefaulted_GetRef();
	Link.From = 1;
	Link.To = 2;
	FCropoutTunnelNetwork Network;
	TestTrue(TEXT("The tunnels are valid"), Network.Load(Record));

	FCropoutSonarSettings Settings;
	Settings.Interval = 10.f;
	Settings.Speed = 500.f;
	Settings.Range = 3000.f;
	const FCropoutTunnelHole NoHole;
	const FMassEntityHandle Mutant(1, 1);
	constexpr int32 MaxRings = 1000;
	TArray<FCropoutSonarRing> Rings;
	const auto CountAt = [&](const FCropoutSonar& Sonar, const double Time) { Sonar.GetRings(Time, Settings, MaxRings, Rings); return Rings.Num(); };

	// From the side of the nest into every tunnel at once.
	FCropoutSonar Nest;
	Nest.Advance(Network, NoHole, {{Mutant, Record.Nodes[0].Location + FVector(0.0, 0.0, 400.0)}}, 0.0, Settings);
	TestEqual(TEXT("A ring in every tunnel of the nest"), CountAt(Nest, 1.0), NumTunnels);
	for (const FCropoutSonarRing& Ring : Rings)
	{
		TestEqual(TEXT("As far as it has travelled"), FVector::Dist(Ring.Center, Record.Nodes[0].Location), 500.0, 1.0);
		TestTrue(TEXT("Away from the mutant"), Ring.Forward.Dot(Ring.Center - Record.Nodes[0].Location) > 0.0);
	}
	TestEqual(TEXT("In the loop from both sides, until they meet"), CountAt(Nest, 2.9), 2);
	TestEqual(TEXT("Not after that"), CountAt(Nest, 3.1), 0);

	// In the middle of a tunnel: both ways from the start, and they stay on their way while the mutant walks on.
	FCropoutSonar Walking;
	const FVector Start = FMath::Lerp(Record.Nodes[0].Location, Record.Nodes[4].Location, 0.6);
	Walking.Advance(Network, NoHole, {{Mutant, Start}}, 0.0, Settings);
	TestEqual(TEXT("Both ways"), CountAt(Walking, 0.02), 2);
	Walking.Advance(Network, NoHole, {{Mutant, Record.Nodes[4].Location}}, 0.5, Settings);
	TestEqual(TEXT("Still both"), CountAt(Walking, 0.5), 2);
	for (const FCropoutSonarRing& Ring : Rings)
	{
		TestEqual(TEXT("Measured from where it was sent"), FVector::Dist(Ring.Center, Start), 250.0, 1.0);
	}

	// After-images stay where the leading ring was, and fade.
	Settings.AfterImageInterval = 0.1f;
	Settings.AfterImageLifetime = 0.35f;
	const auto GetImages = [&](const double Time)
	{
		CountAt(Walking, Time);
		return Rings.FilterByPredicate([](const FCropoutSonarRing& Ring) { return Ring.Age != FCropoutSonarRing::Leading; });
	};
	const TArray<FCropoutSonarRing> Before = GetImages(0.52);
	const TArray<FCropoutSonarRing> After = GetImages(0.54);
	TestEqual(TEXT("Three or four steps back, both ways"), Before.Num(), 2 * 4);
	TestEqual(TEXT("Nothing new in between"), After.Num(), Before.Num());
	for (int32 Index = 0; Index < FMath::Min(Before.Num(), After.Num()); ++Index)
	{
		TestTrue(TEXT("It stays"), Before[Index].Center.Equals(After[Index].Center, 0.1));
		TestEqual(TEXT("It gets older"), After[Index].Age, Before[Index].Age + 0.02f, 0.001f);
	}

	// Everything ends, and the next burst comes in time.
	Walking.Advance(Network, NoHole, {}, 7.0, Settings);
	TestEqual(TEXT("Run out"), CountAt(Walking, 7.0), 0);
	Nest.Advance(Network, NoHole, {{Mutant, Record.Nodes[0].Location}}, 10.1, Settings);
	TestTrue(TEXT("The next burst"), CountAt(Nest, 10.5) > 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCropoutEchoMapTest, "Cropout.Mutants.EchoMap", TestFlags)

bool FCropoutEchoMapTest::RunTest(const FString& Parameters)
{
	// Nest (0) - 1 - 2, there a right angle to 3. From 1 a branch to 4.
	FCropoutTunnelRecord Record;
	const auto AddNode = [&Record](const FVector& Location, const int32 Parent)
	{
		FCropoutTunnelNode& Node = Record.Nodes.AddDefaulted_GetRef();
		Node.Location = Location;
		Node.Parent = Parent;
	};
	AddNode(FVector(0.0, 0.0, -1000.0), INDEX_NONE);
	AddNode(FVector(1000.0, 0.0, -1000.0), 0);
	AddNode(FVector(2000.0, 0.0, -1000.0), 1);
	AddNode(FVector(2000.0, 1000.0, -1000.0), 2);
	AddNode(FVector(1000.0, -1000.0, -1000.0), 1);
	FCropoutTunnelNetwork Network;
	TestTrue(TEXT("The tunnels are valid"), Network.Load(Record));

	const float Radius = 130.f;
	const float NestRadius = 450.f;
	const float Range = 3000.f;
	FCropoutEchoMap Map;
	Map.Build(Network, FCropoutTunnelHole(), {FVector(1500.0, 50.0, -1050.0)}, Radius, NestRadius, Range);
	TestEqual(TEXT("The segment with the mutant is split"), Map.Segments.Num(), 5);
	TestEqual(TEXT("Way to the nest"), Map.NestDistance[0], 1500.f, 1.f);
	TestEqual(TEXT("No second mutant"), Map.NestDistance[1], CropoutEcho::OutOfReach);
	for (const FCropoutEchoSegment& Segment : Map.Segments)
	{
		const float Length = static_cast<float>(FVector::Dist(Segment.From, Segment.To));
		TestEqual(TEXT("The way changes by the length of the segment"), FMath::Abs(Segment.FromDistance[0] - Segment.ToDistance[0]), Length, 1.f);
		TestTrue(TEXT("Normals point along the segment"), Segment.FromNormal.Dot(Segment.To - Segment.From) > 0.0 && Segment.ToNormal.Dot(Segment.To - Segment.From) > 0.0);
		if (Segment.To.Equals(Record.Nodes[2].Location))
		{
			TestTrue(TEXT("In the bend the cross section is halfway"), Segment.ToNormal.Equals(FVector(1.0, 1.0, 0.0).GetSafeNormal(), 0.01));
		}
		if (Segment.To.Equals(Record.Nodes[1].Location))
		{
			TestTrue(TEXT("At the fork it is straight across"), Segment.ToNormal.Equals(FVector::ForwardVector, 0.01));
		}
	}

	// Two at different places, a short range, and one far away from every tunnel.
	Map.Build(Network, FCropoutTunnelHole(), {FVector(0.0, 0.0, -1000.0), FVector(2000.0, 1000.0, -1000.0), FVector(50000.0, 0.0, 0.0)}, Radius, NestRadius, 500.f);
	TestEqual(TEXT("Only what they reach"), Map.Segments.Num(), 2);
	TestEqual(TEXT("The third reaches nothing"), Map.NestDistance[2], CropoutEcho::OutOfReach);

	// Through the hole, from above the ground.
	FCropoutTunnelHole Hole;
	Hole.Node = 3;
	Hole.Location = FVector(2000.0, 1000.0, 0.0);
	Map.Build(Network, Hole, {Hole.Location + FVector(0.0, 430.0, 0.0)}, Radius, NestRadius, Range);
	const FCropoutEchoSegment* Shaft = Map.Segments.FindByPredicate([&Hole](const FCropoutEchoSegment& Segment) { return Segment.To.Equals(Hole.Location); });
	TestNotNull(TEXT("The hole is part of the tunnels"), Shaft);
	if (Shaft)
	{
		TestEqual(TEXT("The way to the hole counts"), Shaft->ToDistance[0], 300.f, 1.f);
		TestEqual(TEXT("And the way down"), Shaft->FromDistance[0], 1300.f, 1.f);
	}

	// More than fits.
	FCropoutTunnelRecord Long;
	Swap(Record, Long);
	Record = FCropoutTunnelRecord();
	AddNode(FVector::ZeroVector, INDEX_NONE);
	for (int32 Node = 0; Node < CropoutEcho::MaxSegments + 10; ++Node)
	{
		AddNode(FVector((Node + 1) * 10.0, 0.0, 0.0), Node);
	}
	TestTrue(TEXT("The long tunnel is valid"), Network.Load(Record));
	Map.Build(Network, FCropoutTunnelHole(), {FVector::ZeroVector}, Radius, NestRadius, Range);
	TestTrue(TEXT("Too many are noticed"), Map.bTooMany);
	TestEqual(TEXT("And left out"), Map.Segments.Num(), CropoutEcho::MaxSegments);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCropoutTunnelSaveTest, "Cropout.Mutants.TunnelSave", TestFlags)

bool FCropoutTunnelSaveTest::RunTest(const FString& Parameters)
{
	const FCropoutLandMap Land = MakeLand();
	const FCropoutTunnelSettings Settings;
	FCropoutTunnelNetwork Original;
	Original.PlaceNest(FVector(-7000.0, 5000.0, -Settings.NestDepth), 7);
	Original.DigTowards(FVector(7000.0, 5000.0, 0.0), Land, Settings);
	FCropoutDigChanges Changes;
	Original.Advance(5050.f, Settings, Changes); // in the middle of a segment

	FCropoutTunnelNetwork Loaded;
	TestTrue(TEXT("Loaded"), Loaded.Load(Original.GetRecord()));
	DigAll(Original, Land, Settings);
	DigAll(Loaded, Land, Settings);
	TestEqual(TEXT("The loaded one digs on in the same way"), Loaded.GetRecord().Nodes.Num(), Original.GetRecord().Nodes.Num());
	TestTrue(TEXT("and ends at the same place"), Loaded.GetRecord().Nodes.Last().Location.Equals(Original.GetRecord().Nodes.Last().Location, 1.0));

	TestFalse(TEXT("Save without a nest"), Loaded.Load(FCropoutTunnelRecord()));
	TestFalse(TEXT("leaves no nest"), Loaded.HasNest());
	FCropoutTunnelRecord Damaged = Original.GetRecord();
	Damaged.Nodes[3].Parent = 5000;
	TestFalse(TEXT("Damaged save is refused"), Loaded.Load(Damaged));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCropoutHearingTest, "Cropout.Mutants.Hearing", TestFlags)

bool FCropoutHearingTest::RunTest(const FString& Parameters)
{
	const FCropoutHearingSettings Settings;
	const float Stone = FCropoutHearing::GetWorkRange(Settings, TEXT("Stone"));
	const float Wood = FCropoutHearing::GetWorkRange(Settings, TEXT("Wood"));
	const float Harvest = FCropoutHearing::GetWorkRange(Settings, TEXT("Harvest"));
	TestEqual(TEXT("Stone is heard at 60 m"), Stone, 6000.f);
	TestEqual(TEXT("Wood at 45 m"), Wood, 4500.f);
	TestEqual(TEXT("A harvest at 15 m"), Harvest, 1500.f);
	TestEqual(TEXT("What is not listed is silent"), FCropoutHearing::GetWorkRange(Settings, TEXT("Seedling")), 0.f);

	FCropoutHearing Hearing;
	const FVector Quarry(1000.0, 0.0, 0.0);
	const FVector Forest(8000.0, 0.0, 0.0);
	const float Group = FCropoutHearing::GetGroupRange(Settings);
	TestFalse(TEXT("A sleeping nest does not hear steps"), Hearing.Hear(Quarry, Group, 100.0, ECropoutNoiseSource::Group, Settings));
	TestFalse(TEXT("Too far away"), Hearing.Hear(Quarry, Stone, 6100.0, ECropoutNoiseSource::Work, Settings));
	TestFalse(TEXT("Still asleep"), Hearing.IsAwake());
	TestTrue(TEXT("Heard"), Hearing.Hear(Quarry, Stone, 5000.0, ECropoutNoiseSource::Work, Settings));
	TestTrue(TEXT("Awake"), Hearing.IsAwake());
	TestTrue(TEXT("Now it hears steps"), Hearing.Hear(Quarry, Group, 100.0, ECropoutNoiseSource::Group, Settings));

	for (int32 Index = 0; Index < 5; ++Index)
	{
		Hearing.Hear(Forest, Wood, 500.0, ECropoutNoiseSource::Work, Settings);
	}
	TestEqual(TEXT("One place each"), Hearing.GetInterests().Num(), 2);
	TestTrue(TEXT("The forest is loudest"), Hearing.GetLoudest() && Hearing.GetLoudest()->Location.Equals(Forest));

	const float Before = Hearing.GetLoudest()->Strength;
	Hearing.Fade(Settings.HalfLife, Settings);
	TestTrue(TEXT("Half is forgotten"), FMath::IsNearlyEqual(Hearing.GetLoudest()->Strength, Before * 0.5f, 0.001f));

	FCropoutNestRecord Record;
	Hearing.Save(Record);
	FCropoutHearing Loaded;
	Loaded.Load(Record);
	TestTrue(TEXT("Awake after loading"), Loaded.IsAwake());
	TestTrue(TEXT("The same place after loading"), Loaded.GetLoudest() && Loaded.GetLoudest()->Location.Equals(Forest));

	Hearing.Forget(Forest, 1.0);
	TestTrue(TEXT("Then the quarry"), Hearing.GetLoudest() && Hearing.GetLoudest()->Location.Equals(Quarry));
	Hearing.Fade(Settings.HalfLife * 20.f, Settings);
	TestNull(TEXT("Everything is forgotten"), Hearing.GetLoudest());
	TestTrue(TEXT("but the nest stays awake"), Hearing.IsAwake());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCropoutRaidPlannerTest, "Cropout.Mutants.RaidPlanner", TestFlags)

bool FCropoutRaidPlannerTest::RunTest(const FString& Parameters)
{
	// The nest, a tunnel to the east with four points, and a longer way round to its end.
	FCropoutTunnelRecord Record;
	const FVector Points[] = {{0.0, 0.0, -400.0}, {2000.0, 0.0, -400.0}, {4000.0, 0.0, -400.0}, {6000.0, 0.0, -400.0}, {0.0, 5000.0, -400.0}, {6000.0, 5000.0, -400.0}};
	const int32 Parents[] = {INDEX_NONE, 0, 1, 2, 0, 4};
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(Points); ++Index)
	{
		FCropoutTunnelNode& Node = Record.Nodes.AddDefaulted_GetRef();
		Node.Location = Points[Index];
		Node.Parent = Parents[Index];
	}
	FCropoutTunnelLink& Link = Record.Links.AddDefaulted_GetRef();
	Link.From = 5;
	Link.To = 3;
	FCropoutTunnelNetwork Network;
	TestTrue(TEXT("Loaded"), Network.Load(Record));

	TArray<int32> Route;
	Network.FindRoute(3, Route);
	TestEqual(TEXT("The short way"), Route, TArray<int32>({0, 1, 2, 3}));
	Network.FindRoute(0, Route);
	TestEqual(TEXT("At home"), Route, TArray<int32>({0}));
	Network.FindRoute(99, Route);
	TestTrue(TEXT("No such point"), Route.IsEmpty());

	const FCropoutRaidSettings Settings;
	const TArray<FVector> Villagers = {{2000.0, 300.0, 0.0}, {6000.0, 100.0, 0.0}, {6300.0, 0.0, 0.0}, {30000.0, 0.0, 0.0}};
	const auto Anywhere = [](const FVector& Above, FVector& OutHole) { OutHole = FVector(Above.X, Above.Y, 0.0); return true; };
	FCropoutRaidPlan Plan = CropoutRaidPlanner::ChooseExit(Network, Villagers, 1000.0, Anywhere);
	TestEqual(TEXT("Where most villagers are"), Plan.ExitNode, 3);
	TestTrue(TEXT("Straight up"), Plan.Hole.Equals(FVector(6000.0, 0.0, 0.0)));
	Plan = CropoutRaidPlanner::ChooseExit(Network, Villagers, 1000.0, [&Anywhere](const FVector& Above, FVector& OutHole) { return Above.X < 5000.0 && Anywhere(Above, OutHole); });
	TestEqual(TEXT("Not under a building"), Plan.ExitNode, 1);
	Plan = CropoutRaidPlanner::ChooseExit(Network, {FVector(30000.0, 0.0, 0.0)}, 1000.0, Anywhere);
	TestFalse(TEXT("Nobody near"), Plan.IsSet());

	TestEqual(TEXT("At most Max Raiders"), CropoutRaidPlanner::GetRaiderCount(Settings, 20, 20, 50), Settings.MaxRaiders);
	TestEqual(TEXT("One per villager in reach"), CropoutRaidPlanner::GetRaiderCount(Settings, 20, 2, 50), 2);
	TestEqual(TEXT("The last villager is left alone"), CropoutRaidPlanner::GetRaiderCount(Settings, 20, 1, 1), 0);
	TestEqual(TEXT("Nobody at home"), CropoutRaidPlanner::GetRaiderCount(Settings, 0, 5, 50), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCropoutTunnelFieldTest, "Cropout.Mutants.TunnelField", TestFlags)

bool FCropoutTunnelFieldTest::RunTest(const FString& Parameters)
{
	// A square tunnel along X, seen from inside.
	constexpr double Half = 130.0;
	constexpr double Length = 3000.0;
	const FVector2D Ring[] = {{-Half, -Half}, {Half, -Half}, {Half, Half}, {-Half, Half}};
	FCropoutTunnelTriangles Triangles;
	for (int32 Side = 0; Side < 4; ++Side)
	{
		const FVector A(-Length, Ring[Side].X, Ring[Side].Y);
		const FVector B(-Length, Ring[(Side + 1) % 4].X, Ring[(Side + 1) % 4].Y);
		FVector C = A, D = B;
		C.X = D.X = Length;
		for (TArray<FVector, TInlineAllocator<3>> Corners : {TArray<FVector, TInlineAllocator<3>>{A, B, C}, TArray<FVector, TInlineAllocator<3>>{B, D, C}})
		{
			const FVector Normal = (Corners[2] - Corners[0]).Cross(Corners[1] - Corners[0]);
			if (Normal.Dot(-Corners[0] * FVector(0.0, 1.0, 1.0)) < 0.0)
			{
				Swap(Corners[1], Corners[2]);
			}
			Triangles.Corners.Append(Corners);
		}
	}
	FCropoutTunnelField Field;
	Field.Build(Triangles, FBox(FVector(-3500.0, -3500.0, -800.0), FVector(3500.0, 3500.0, 800.0)));
	TestTrue(TEXT("Inside"), Field.Sample(FVector(50.0, 0.0, 0.0)) > 50.f);
	TestTrue(TEXT("At the wall"), FMath::Abs(Field.Sample(FVector(50.0, Half, 20.0))) < 10.f);
	TestTrue(TEXT("At the ceiling"), FMath::Abs(Field.Sample(FVector(-700.0, 10.0, Half))) < 10.f);
	TestTrue(TEXT("Outside"), Field.Sample(FVector(50.0, Half + 60.0, 0.0)) < -30.f);
	TestTrue(TEXT("Far away"), FMath::IsNearlyEqual(Field.Sample(FVector(50.0, 3000.0, 0.0)), Field.Band, 1.f));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCropoutNestSaveTest, "Cropout.Mutants.NestSave", TestFlags)

bool FCropoutNestSaveTest::RunTest(const FString& Parameters)
{
	// Through the same archive as a save game.
	FCropoutMutantRecord Record;
	Record.Nest.Mutants = 5;
	Record.Nest.bAwake = true;
	Record.Nest.AttacksThisNight = 1;
	Record.Nest.Interests.Add({FVector(1.0, 2.0, 3.0), 0.5f});
	FCropoutCaptive& Captive = Record.Nest.Captives.AddDefaulted_GetRef();
	Captive.Villager.Location = FVector(4.0, 5.0, 6.0);
	Captive.Villager.Job = TEXT("Wood");
	Captive.SecondsLeft = 42.f;

	TArray<uint8> Bytes;
	FMemoryWriter Writer(Bytes);
	FObjectAndNameAsStringProxyArchive WriterProxy(Writer, false);
	FCropoutMutantRecord::StaticStruct()->SerializeItem(WriterProxy, &Record, nullptr);
	FCropoutMutantRecord Loaded;
	FMemoryReader Reader(Bytes);
	FObjectAndNameAsStringProxyArchive ReaderProxy(Reader, false);
	FCropoutMutantRecord::StaticStruct()->SerializeItem(ReaderProxy, &Loaded, nullptr);

	TestEqual(TEXT("Mutants"), Loaded.Nest.Mutants, 5);
	TestTrue(TEXT("Awake"), Loaded.Nest.bAwake);
	TestEqual(TEXT("Attacks"), Loaded.Nest.AttacksThisNight, 1);
	TestEqual(TEXT("Interests"), Loaded.Nest.Interests.Num(), 1);
	if (TestEqual(TEXT("Captives"), Loaded.Nest.Captives.Num(), 1))
	{
		TestEqual(TEXT("Time left"), Loaded.Nest.Captives[0].SecondsLeft, 42.f);
		TestEqual(TEXT("Job"), Loaded.Nest.Captives[0].Villager.Job, FName(TEXT("Wood")));
		TestTrue(TEXT("Place"), Loaded.Nest.Captives[0].Villager.Location.Equals(FVector(4.0, 5.0, 6.0)));
	}
	TestTrue(TEXT("An old save has no nest yet"), FCropoutNestRecord().Mutants < 0);
	return true;
}

#endif
