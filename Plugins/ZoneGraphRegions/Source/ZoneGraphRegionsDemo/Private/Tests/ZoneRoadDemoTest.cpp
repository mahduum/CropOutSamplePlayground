#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "InputCoreTypes.h"
#include "InputKeyEventArgs.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Tests/AutomationCommon.h"
#include "UnrealClient.h"
#include "ZoneGraphRegionSubsystem.h"
#include "ZoneRoadDemoPlayerController.h"

namespace UE::ZoneGraphRegions::Demo
{
struct FStep
{
	const TCHAR* Name;
	FVector2D Cursor;
	TArray<TPair<FKey, EInputEvent>> Keys;

	/** Checked a few frames later. */
	TFunction<bool(const UZoneRoadTool&, const FZoneRoadNetwork&)> Check;
};
}

/** One step after the other in the game that runs, with the keys of the mapping context. */
class FPlayZoneRoadDemoCommand : public IAutomationLatentCommand
{
public:
	FPlayZoneRoadDemoCommand(FAutomationTestBase& InTest, TArray<UE::ZoneGraphRegions::Demo::FStep>&& InSteps) : Test(InTest), Steps(MoveTemp(InSteps)) {}

	virtual bool Update() override
	{
		AZoneRoadDemoPlayerController* Player = nullptr;
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			if (Context.World() && Context.World()->IsGameWorld())
			{
				Player = Cast<AZoneRoadDemoPlayerController>(Context.World()->GetFirstPlayerController());
			}
		}
		const UZoneGraphRegionSubsystem* Roads = Player ? Player->GetWorld()->GetSubsystem<UZoneGraphRegionSubsystem>() : nullptr;
		if (!Roads || !Player->GetRoadTool() || Roads->IsBuilding())
		{
			if (++Waited < 2000)
			{
				return false;
			}
			Test.AddError(TEXT("The demo did not start"));
			return true;
		}
		Waited = 0;

		// Frames of a step: cursor, keys, check and picture, wait for the picture
		const UE::ZoneGraphRegions::Demo::FStep& Step = Steps[Current];
		++Frame;
		if (Frame == 1)
		{
			Player->CursorOverride = FVector(Step.Cursor, 0.0);
		}
		else if (Frame >= 4 && Frame - 4 < Step.Keys.Num() * 2)
		{
			if ((Frame - 4) % 2 == 0)
			{
				const TPair<FKey, EInputEvent>& Key = Step.Keys[(Frame - 4) / 2];
				Player->InputKey(FInputKeyEventArgs::CreateSimulated(Key.Key, Key.Value, Key.Value == IE_Released ? 0.0f : 1.0f));
			}
		}
		else if (Frame == 24)
		{
			Test.TestTrue(Step.Name, Step.Check(*Player->GetRoadTool(), Roads->GetNetwork()));
			FScreenshotRequest::RequestScreenshot(FPaths::ProjectSavedDir() / TEXT("ZoneRoadDemo") / FString::Printf(TEXT("%02d.png"), Current), true, false);
		}
		else if (Frame == 34)
		{
			Frame = 0;
			return ++Current == Steps.Num();
		}
		return false;
	}

private:
	FAutomationTestBase& Test;
	TArray<UE::ZoneGraphRegions::Demo::FStep> Steps;
	int32 Current = 0;
	int32 Frame = 0;
	int32 Waited = 0;
};

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FZoneRoadDemoTest, "ZoneGraphRegions.Demo", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

/** Needs the level: -ZoneRoadDemoMap=/Game/... Leaves pictures in Saved/ZoneRoadDemo. */
bool FZoneRoadDemoTest::RunTest(const FString& Parameters)
{
	using namespace UE::ZoneGraphRegions::Demo;
	FString Map;
	if (!FParse::Value(FCommandLine::Get(), TEXT("ZoneRoadDemoMap="), Map))
	{
		AddInfo(TEXT("Skipped: no level was given with -ZoneRoadDemoMap="));
		return true;
	}
	AutomationOpenMap(Map);

	using FKeys = TArray<TPair<FKey, EInputEvent>>;
	const FKeys Press = {{EKeys::LeftMouseButton, IE_Pressed}, {EKeys::LeftMouseButton, IE_Released}};
	const FKeys Next = {{EKeys::RightMouseButton, IE_Pressed}, {EKeys::RightMouseButton, IE_Released}};
	const FKeys Bend = {{EKeys::LeftShift, IE_Pressed}, {EKeys::LeftMouseButton, IE_Pressed}, {EKeys::LeftMouseButton, IE_Released}, {EKeys::LeftShift, IE_Released}};
	const FKeys Mode = {{EKeys::X, IE_Pressed}, {EKeys::X, IE_Released}};
	const TSharedRef<int32> Count = MakeShared<int32>(0);
	const auto Remember = [Count](const FZoneRoadNetwork& Roads, const bool bResult) { *Count = Roads.GetRoads().Num(); return bResult; };

	// A crossing at the origin with roads to the west and north, its openings to the east and south are free. A road ends at (6000, 0).
	ADD_LATENT_AUTOMATION_COMMAND(FPlayZoneRoadDemoCommand(*this, {
		{TEXT("Roads of the designer"), FVector2D(800, 0), {}, [=](const UZoneRoadTool& Tool, const FZoneRoadNetwork& Roads)
			{ return Remember(Roads, Roads.GetRoads().Num() > 3 && Tool.Start.GetSelected().Type == EZoneRoadConnectionType::Opening); }},
		{TEXT("Start at the opening"), FVector2D(700, 0), Press, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return Tool.HasStart(); }},
		{TEXT("To the loose road"), FVector2D(6000, 100), {}, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&)
			{ return Tool.CanBuild() && Tool.End.GetSelected().Type == EZoneRoadConnectionType::Continue && Tool.End.Options.Num() > 1; }},
		{TEXT("The next option"), FVector2D(6000, 100), Next, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return Tool.End.Selected == 1 && Tool.End.bSelectedByPlayer; }},
		{TEXT("Built"), FVector2D(6000, 100), Press, [=](const UZoneRoadTool& Tool, const FZoneRoadNetwork& Roads) { return !Tool.HasStart() && Roads.GetRoads().Num() > *Count; }},
		{TEXT("Start of a second road"), FVector2D(-5000, 4000), Press, [=](const UZoneRoadTool& Tool, const FZoneRoadNetwork& Roads) { return Remember(Roads, Tool.HasStart()); }},
		{TEXT("A bend"), FVector2D(-3000, 2500), Bend, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return Tool.HasStart(); }},
		{TEXT("Across the road to the west"), FVector2D(-3000, -4000), {}, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return Tool.CanBuild() && Tool.Plan.NumCrossings == 1; }},
		{TEXT("Built with a crossing"), FVector2D(-3000, -4000), Press, [=](const UZoneRoadTool& Tool, const FZoneRoadNetwork& Roads) { return Roads.GetRoads().Num() == *Count + 4; }},
		{TEXT("Start on open ground"), FVector2D(-2000, -2000), Press, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return Tool.HasStart(); }},
		{TEXT("Through a crossing"), FVector2D(2000, 2500), {}, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return !Tool.CanBuild() && Tool.Plan.Problem == EZoneRoadProblem::ThroughJunction; }},
		{TEXT("Cancel"), FVector2D(2000, 2500), {{EKeys::BackSpace, IE_Pressed}, {EKeys::BackSpace, IE_Released}}, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return !Tool.HasStart(); }},
		{TEXT("Start beside the new road"), FVector2D(1200, 350), Press, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return Tool.HasStart(); }},
		{TEXT("Alongside it"), FVector2D(4500, 350), {}, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return Tool.CanBuild() && Tool.Plan.bAddsLane; }},
		{TEXT("One more lane"), FVector2D(4500, 350), Press, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork& Roads) { return !Tool.HasStart() && Roads.GetMadeProfiles().Num() == 1; }},
		{TEXT("Remove mode"), FVector2D(5000, 0), Mode, [=](const UZoneRoadTool& Tool, const FZoneRoadNetwork& Roads) { return Remember(Roads, Tool.GetMode() == EZoneRoadToolMode::Remove && Tool.HasRoadToRemove()); }},
		{TEXT("Only one lane"), FVector2D(2500, 450), Next, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&)
			{ return Tool.RemovalTarget == EZoneRoadRemovalTarget::Lane && Tool.Plan.IsPossible() && Tool.Plan.Preview.Num() == 1; }},
		{TEXT("Lane removed"), FVector2D(2500, 450), Press, [=](const UZoneRoadTool&, const FZoneRoadNetwork& Roads) { return Remember(Roads, Roads.GetRoads().Num() < *Count); }},
		{TEXT("Whole roads again"), FVector2D(5000, 0), Next, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return Tool.RemovalTarget == EZoneRoadRemovalTarget::Road; }},
		{TEXT("Mark a part"), FVector2D(2000, 0), {{EKeys::LeftMouseButton, IE_Pressed}}, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return Tool.HasRoadToRemove(); }},
		{TEXT("Drag"), FVector2D(3000, 0), {}, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return !Tool.bRemovesWholeRoad && Tool.Plan.IsPossible(); }},
		{TEXT("Part removed"), FVector2D(3000, 0), {{EKeys::LeftMouseButton, IE_Released}}, [=](const UZoneRoadTool&, const FZoneRoadNetwork& Roads) { return Roads.GetRoads().Num() == *Count + 1; }},
		{TEXT("A road of the designer removed"), FVector2D(0, 3000), Press, [=](const UZoneRoadTool&, const FZoneRoadNetwork& Roads) { return Roads.GetRoads().Num() == *Count; }},
	}));
	return true;
}

#endif
