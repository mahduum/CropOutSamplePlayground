#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Framework/Application/SlateApplication.h"
#include "InputCoreTypes.h"
#include "InputKeyEventArgs.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Tests/AutomationCommon.h"
#include "UnrealClient.h"
#include "ZoneGraphRegionSubsystem.h"
#include "ZoneRoadDemoPlayerController.h"
#include "ZoneRoadLaneSelector.h"

namespace UE::ZoneGraphRegions::Demo
{
/** An arrow of the lane panel. */
struct FLaneClick
{
	int32 Column = INDEX_NONE;
	EZoneRoadLaneChoice Direction = EZoneRoadLaneChoice::None;
};

/** With the mouse, through the window: finds out whether the panel is where it seems to be and whether the game gets the click as well. */
void Click(const UZoneRoadLaneSelector& Selector, const FLaneClick& Button)
{
	const FVector2D Local = Selector.GetArrowPosition(Button.Column, Button.Direction);
	const FVector2D Position = Selector.GetCachedGeometry().LocalToAbsolute(Local);
	FSlateApplication& Slate = FSlateApplication::Get();
	const FPointerEvent Down(FSlateApplication::CursorPointerIndex, Position, Position, {EKeys::LeftMouseButton}, EKeys::LeftMouseButton, 0.0f, FModifierKeysState());
	const FPointerEvent Up(FSlateApplication::CursorPointerIndex, Position, Position, {}, EKeys::LeftMouseButton, 0.0f, FModifierKeysState());
	Slate.ProcessMouseButtonDownEvent(nullptr, Down);
	Slate.ProcessMouseButtonUpEvent(Up);
}

struct FStep
{
	const TCHAR* Name;
	FVector2D Cursor;
	TArray<TPair<FKey, EInputEvent>> Keys;

	/** Checked a few frames later. */
	TFunction<bool(const UZoneRoadTool&, const FZoneRoadNetwork&)> Check;

	/** Instead of keys. */
	TArray<FLaneClick> Clicks;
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
		else if (Frame >= 4 && Frame - 4 < Step.Clicks.Num() * 2)
		{
			// Every other frame, so that the panel has its new size
			if ((Frame - 4) % 2 == 0 && Test.TestNotNull(TEXT("Lane panel"), Player->GetLaneSelector()))
			{
				UE::ZoneGraphRegions::Demo::Click(*Player->GetLaneSelector(), Step.Clicks[(Frame - 4) / 2]);
			}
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

	constexpr EZoneRoadLaneChoice F = EZoneRoadLaneChoice::Forward;
	constexpr EZoneRoadLaneChoice B = EZoneRoadLaneChoice::Backward;
	const auto HasColumns = [](const UZoneRoadTool& Tool, const TArray<EZoneRoadLaneChoice>& Columns) { return Tool.Lanes.GetColumns() == Columns && !Tool.HasStart(); };
	constexpr EZoneRoadLaneChoice O = EZoneRoadLaneChoice::None;

	// A crossing at the origin with roads to the west and north, its openings to the east and south are free. A road ends at (6000, 0).
	ADD_LATENT_AUTOMATION_COMMAND(FPlayZoneRoadDemoCommand(*this, {
		{TEXT("No lanes yet"), FVector2D(800, 0), Press, [=](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return HasColumns(Tool, {O}) && !Tool.HasLanes(); }},
		{TEXT("One lane"), FVector2D(800, 0), {}, [=](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return HasColumns(Tool, {O, F, O}); }, {{0, F}}},
		{TEXT("One forward, two back"), FVector2D(800, 0), {}, [=](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return HasColumns(Tool, {O, F, B, B, O}); }, {{2, B}, {3, B}}},
		{TEXT("The designer's lanes: one back, one forward"), FVector2D(800, 0), {}, [=](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return HasColumns(Tool, {O, B, F, O}); }, {{3, B}, {1, B}, {2, F}}},
		{TEXT("Roads of the designer"), FVector2D(800, 0), {}, [=](const UZoneRoadTool& Tool, const FZoneRoadNetwork& Roads)
			{ return Remember(Roads, Roads.GetRoads().Num() > 3 && Tool.Start.GetSelected().Type == EZoneRoadConnectionType::Opening); }},
		{TEXT("Start at the opening"), FVector2D(700, 0), Press, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return Tool.HasStart(); }},
		{TEXT("To the loose road"), FVector2D(6000, 100), {}, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&)
			{ return Tool.CanBuild() && Tool.End.GetSelected().Type == EZoneRoadConnectionType::Continue && Tool.End.Options.Num() > 1; }},
		{TEXT("The next option"), FVector2D(6000, 100), Next, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return Tool.End.GetSelected().Type == EZoneRoadConnectionType::None && Tool.End.bSelectedByPlayer; }},
		{TEXT("And back"), FVector2D(6000, 100), Next, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return Tool.End.GetSelected().Type == EZoneRoadConnectionType::Continue; }},
		{TEXT("Built"), FVector2D(6000, 100), Press, [=](const UZoneRoadTool& Tool, const FZoneRoadNetwork& Roads) { return !Tool.HasStart() && Roads.GetRoads().Num() > *Count; }},
		{TEXT("Start of a second road"), FVector2D(-5000, 4000), Press, [=](const UZoneRoadTool& Tool, const FZoneRoadNetwork& Roads) { return Remember(Roads, Tool.HasStart()); }},
		{TEXT("A bend"), FVector2D(-3000, 2500), Bend, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return Tool.HasStart(); }},
		{TEXT("Across the road to the west"), FVector2D(-3000, -4000), {}, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return Tool.CanBuild() && Tool.Plan.NumCrossings == 1; }},
		{TEXT("Built with a crossing"), FVector2D(-3000, -4000), Press, [=](const UZoneRoadTool& Tool, const FZoneRoadNetwork& Roads) { return Roads.GetRoads().Num() == *Count + 4; }},
		{TEXT("Start on open ground"), FVector2D(-2000, -2000), Press, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return Tool.HasStart(); }},
		{TEXT("Through a crossing"), FVector2D(2000, 2500), {}, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return !Tool.CanBuild() && Tool.Plan.Problem == EZoneRoadProblem::ThroughJunction; }},
		{TEXT("Cancel"), FVector2D(2000, 2500), {{EKeys::BackSpace, IE_Pressed}, {EKeys::BackSpace, IE_Released}}, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return !Tool.HasStart(); }},
		{TEXT("One lane again"), FVector2D(1200, 350), {}, [=](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return HasColumns(Tool, {O, F, O}); }, {{1, B}}},
		{TEXT("Start beside the new road"), FVector2D(1200, 350), Press, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return Tool.HasStart(); }},
		{TEXT("Alongside it"), FVector2D(4500, 350), {}, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return Tool.CanBuild() && Tool.Plan.bAddsLane; }},
		{TEXT("One more lane"), FVector2D(4500, 350), Press, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork& Roads) { return !Tool.HasStart() && Roads.GetMadeProfiles().Num() > 0; }},
		{TEXT("Two lanes each way"), FVector2D(3500, 1800), {}, [=](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return HasColumns(Tool, {O, B, B, F, F, O}); }, {{0, B}, {0, B}, {4, F}}},
		{TEXT("Start of a wide road"), FVector2D(3500, 1800), Press, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return Tool.HasStart(); }},
		{TEXT("A wide road"), FVector2D(3500, 4300), Press, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return !Tool.HasStart(); }},
		{TEXT("Only two lanes now"), FVector2D(3100, 4350), {}, [=](const UZoneRoadTool& Tool, const FZoneRoadNetwork&)
			{ return HasColumns(Tool, {O, B, F, O}) && Tool.Start.GetSelected().Type == EZoneRoadConnectionType::Continue && Tool.Start.GetSelected().FirstLane == 0; }, {{4, F}, {1, B}}},
		{TEXT("Aimed at the middle lanes"), FVector2D(3450, 4350), {}, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return Tool.Start.GetSelected().FirstLane == 1; }},
		{TEXT("Aimed at the outer lanes"), FVector2D(3100, 4350), Press, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return Tool.HasStart(); }},
		{TEXT("They go on in their direction"), FVector2D(2000, 6000), {}, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&)
			{ return Tool.CanBuild() && Tool.Plan.Junctions.IsEmpty() && Tool.Start.GetSelected().FirstLane == 0 && Tool.Start.GetSelected().NumLanes == 2; }},
		{TEXT("Built without a junction"), FVector2D(2000, 6000), Press, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return !Tool.HasStart(); }},
		{TEXT("Two forward, one back, for the other side of the road"), FVector2D(2000, 6000), {}, [=](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return HasColumns(Tool, {O, F, F, B, O}); }, {{1, B}, {2, B}, {0, F}}},
		{TEXT("Start where two lanes end"), FVector2D(2000, 6000), Press, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return Tool.HasStart(); }},
		{TEXT("On with three"), FVector2D(-1500, 8000), {}, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&)
			{ return Tool.CanBuild() && Tool.Start.GetSelected().Type == EZoneRoadConnectionType::Continue && Tool.Start.GetSelected().NumExtraLanes == 1 && Tool.Plan.Junctions.Num() == 1
				&& Tool.Plan.After.FindProfile(Tool.Plan.After.FindRoad(Tool.Plan.NewRoads[0])->Profile)->Lanes.Num() == 3; }},
		{TEXT("Built with three"), FVector2D(-1500, 8000), Press, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return !Tool.HasStart(); }},
		{TEXT("The same three lanes at a two-way road"), FVector2D(2500, -6000), Press, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return Tool.HasStart(); }},
		{TEXT("Two away and one back"), FVector2D(2000, -8800), {}, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&)
			{
				if (!Tool.CanBuild() || Tool.Start.GetSelected().NumExtraLanes != 1)
				{
					return false;
				}
				// Listed from the right edge to the left one
				const TArray<FZoneLaneDesc>& Lanes = Tool.Plan.After.FindProfile(Tool.Plan.After.FindRoad(Tool.Plan.NewRoads[0])->Profile)->Lanes;
				return Lanes.Num() == 3 && Lanes[0].Direction == EZoneLaneDirection::Forward && Lanes[1].Direction == EZoneLaneDirection::Forward && Lanes[2].Direction == EZoneLaneDirection::Backward;
			}},
		{TEXT("Built two-way"), FVector2D(2000, -8800), Press, [](const UZoneRoadTool& Tool, const FZoneRoadNetwork&) { return !Tool.HasStart(); }},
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
