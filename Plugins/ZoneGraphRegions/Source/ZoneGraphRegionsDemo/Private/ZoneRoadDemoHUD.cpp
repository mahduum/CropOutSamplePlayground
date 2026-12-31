#include "ZoneRoadDemoHUD.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "ZoneRoadDemoPlayerController.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(ZoneRoadDemoHUD)

#define LOCTEXT_NAMESPACE "ZoneRoadDemo"

FText AZoneRoadDemoHUD::GetText(const FZoneRoadConnection& Option)
{
	switch (Option.Type)
	{
	case EZoneRoadConnectionType::Continue: return Option.NumExtraLanes > 0 ? LOCTEXT("ContinueWider", "Continue this road with more lanes") : Option.bAllLanes ? LOCTEXT("Continue", "Continue this road") : LOCTEXT("ContinueLanes", "Continue the lanes at the cursor");
	case EZoneRoadConnectionType::Opening: return LOCTEXT("Opening", "Use the free opening of the crossing");
	case EZoneRoadConnectionType::RoadEnd: return LOCTEXT("RoadEnd", "New junction at the end of this road");
	case EZoneRoadConnectionType::RoadMiddle: return LOCTEXT("RoadMiddle", "New junction in the middle of this road");
	case EZoneRoadConnectionType::Junction: return LOCTEXT("Junction", "Join this junction");
	case EZoneRoadConnectionType::AddLane: return LOCTEXT("AddLane", "Add a lane to this road");
	default: return LOCTEXT("None", "Leave unconnected");
	}
}

FText AZoneRoadDemoHUD::GetText(const EZoneRoadProblem Problem)
{
	switch (Problem)
	{
	case EZoneRoadProblem::TooShort: return LOCTEXT("TooShort", "the road is too short");
	case EZoneRoadProblem::OtherTooShort: return LOCTEXT("OtherTooShort", "no room for a junction on the other road");
	case EZoneRoadProblem::AngleTooSmall: return LOCTEXT("AngleTooSmall", "the roads meet at too small an angle");
	case EZoneRoadProblem::TurnTooSharp: return LOCTEXT("TurnTooSharp", "the turn is too sharp");
	case EZoneRoadProblem::CrossingsTooClose: return LOCTEXT("CrossingsTooClose", "the crossings are too close to each other");
	case EZoneRoadProblem::ThroughJunction: return LOCTEXT("ThroughJunction", "the road runs through a junction");
	case EZoneRoadProblem::Overlap: return LOCTEXT("Overlap", "the road would lie on another road");
	case EZoneRoadProblem::LanesDoNotFit: return LOCTEXT("LanesDoNotFit", "the lanes do not fit together");
	case EZoneRoadProblem::OnlyLane: return LOCTEXT("OnlyLane", "it is the only lane, remove the road instead");
	case EZoneRoadProblem::NoWayOn: return LOCTEXT("NoWayOn", "another lane would lead nowhere");
	case EZoneRoadProblem::NotSquare: return LOCTEXT("NotSquare", "a junction needs nearly a right angle");
	case EZoneRoadProblem::Gone: return LOCTEXT("Gone", "what it was connected to has changed");
	default: return FText::GetEmpty();
	}
}

void AZoneRoadDemoHUD::AddChoice(const FText& Title, const FZoneRoadConnectionChoice& Choice, TArray<FLine>& OutLines) const
{
	OutLines.Add({Title.ToString(), TextColor});
	for (int32 Index = 0; Index < Choice.Options.Num(); ++Index)
	{
		const FZoneRoadConnection& Option = Choice.Options[Index];
		const bool bBlocked = Option.Problem != EZoneRoadProblem::None;
		FString Text = (Index == Choice.Selected ? TEXT("  > ") : TEXT("     ")) + GetText(Option).ToString();
		if (bBlocked)
		{
			Text += TEXT(": ") + GetText(Option.Problem).ToString();
		}
		OutLines.Add({Text, bBlocked ? BlockedColor : Index == Choice.Selected ? SelectedColor : TextColor});
	}
}

void AZoneRoadDemoHUD::DrawMarkers(const FZoneRoadConnectionChoice& Choice)
{
	for (int32 Index = 0; Index < Choice.Options.Num(); ++Index)
	{
		const FZoneRoadConnection& Option = Choice.Options[Index];
		const FVector Place = Project(Option.Position);
		if (Option.Type != EZoneRoadConnectionType::None && Place.Z > 0.0)
		{
			const float Size = Index == Choice.Selected ? 14.0f : 8.0f;
			DrawRect(Option.Problem != EZoneRoadProblem::None ? BlockedColor : Index == Choice.Selected ? SelectedColor : TextColor, Place.X - Size * 0.5f, Place.Y - Size * 0.5f, Size, Size);
		}
	}
}

void AZoneRoadDemoHUD::DrawPanel(const TArray<FLine>& Lines, const FVector2D& Position)
{
	UFont* Font = GEngine->GetMediumFont();
	constexpr float Margin = 10.0f;
	float Width = 0.0f;
	float Height = 0.0f;
	for (const FLine& Line : Lines)
	{
		float LineWidth;
		float LineHeight;
		GetTextSize(Line.Text, LineWidth, LineHeight, Font, TextScale);
		Width = FMath::Max(Width, LineWidth);
		Height = FMath::Max(Height, LineHeight);
	}
	DrawRect(PanelColor, Position.X - Margin, Position.Y - Margin, Width + Margin * 2.0f, Height * Lines.Num() + Margin * 2.0f);
	for (int32 Index = 0; Index < Lines.Num(); ++Index)
	{
		DrawText(Lines[Index].Text, Lines[Index].Color, Position.X, Position.Y + Height * Index, Font, TextScale);
	}
}

void AZoneRoadDemoHUD::DrawHUD()
{
	Super::DrawHUD();
	const AZoneRoadDemoPlayerController* Player = Cast<AZoneRoadDemoPlayerController>(GetOwningPlayerController());
	const UZoneRoadTool* Tool = Player ? Player->GetRoadTool() : nullptr;
	if (!Tool || !Canvas)
	{
		return;
	}
	TArray<FLine> Lines;
	const FZoneRoadPlan& Plan = Tool->Plan;
	if (Tool->GetMode() == EZoneRoadToolMode::Remove)
	{
		Lines.Add({LOCTEXT("Remove", "REMOVE ROADS").ToString(), TextColor});
		Lines.Add({(!Tool->HasRoadToRemove() ? LOCTEXT("NoRoad", "No road at the cursor")
			: !Plan.IsPossible() ? FText::Format(LOCTEXT("CannotRemove", "Not possible: {0}"), GetText(Plan.Problem))
			: Tool->bRemovesWholeRoad ? LOCTEXT("WholeRoad", "Removes it along the whole road") : LOCTEXT("PartOfRoad", "Removes the marked part")).ToString(), Tool->HasRoadToRemove() ? BlockedColor : TextColor});
		const bool bLane = Tool->RemovalTarget == EZoneRoadRemovalTarget::Lane;
		Lines.Add({LOCTEXT("RemovalTarget", "What to remove (right click for the next one)").ToString(), TextColor});
		Lines.Add({(bLane ? TEXT("     ") : TEXT("  > ")) + LOCTEXT("RemoveRoad", "The road").ToString(), bLane ? TextColor : SelectedColor});
		Lines.Add({(bLane ? TEXT("  > ") : TEXT("     ")) + LOCTEXT("RemoveLane", "Only this lane").ToString(), bLane ? SelectedColor : TextColor});
		Lines.Add({FString(), TextColor});
		Lines.Add({LOCTEXT("RemoveKeys", "Click: whole length    Drag: a part    X: build roads    W A S D, wheel: camera").ToString(), TextColor});
	}
	else
	{
		Lines.Add({LOCTEXT("Build", "BUILD ROADS").ToString(), TextColor});
		if (!Tool->HasLanes())
		{
			Lines.Add({LOCTEXT("ChooseLane", "Choose the direction of a lane below").ToString(), SelectedColor});
		}
		else if (!Tool->HasStart())
		{
			Lines.Add({LOCTEXT("SetStart", "Click where the road starts").ToString(), TextColor});
			AddChoice(LOCTEXT("StartOptions", "Start (right click for the next one)"), Tool->Start, Lines);
		}
		else
		{
			if (Plan.IsPossible() && Plan.bAddsLane)
			{
				Lines.Add({LOCTEXT("CanAddLane", "Click to add a lane").ToString(), SelectedColor});
			}
			else if (Plan.IsPossible())
			{
				Lines.Add({FText::Format(LOCTEXT("CanBuild", "Click to build. Crossings: {0}"), Plan.NumCrossings).ToString(), SelectedColor});
			}
			else
			{
				Lines.Add({FText::Format(LOCTEXT("CannotBuild", "Not possible: {0}"), GetText(Plan.Problem)).ToString(), BlockedColor});
			}
			if (!Plan.bAddsLane)
			{
				AddChoice(LOCTEXT("StartOptionsLater", "Start (Q for the next one)"), Tool->Start, Lines);
			}
			AddChoice(LOCTEXT("EndOptions", "End (right click for the next one)"), Tool->End, Lines);
			DrawMarkers(Tool->End);
			if (!Plan.IsPossible())
			{
				const FVector Place = Project(Plan.ProblemPosition);
				if (Place.Z > 0.0)
				{
					DrawText(TEXT("X"), BlockedColor, Place.X - 8.0f, Place.Y - 12.0f, GEngine->GetLargeFont(), TextScale * 1.5f);
				}
			}
		}
		DrawMarkers(Tool->Start);
		Lines.Add({FString(), TextColor});
		Lines.Add({LOCTEXT("BuildKeys", "Click: start, build    Shift + click: bend    Backspace or Esc: cancel    X: remove roads    W A S D, wheel: camera").ToString(), TextColor});
	}
	DrawPanel(Lines, FVector2D(30.0, 30.0));
}

#undef LOCTEXT_NAMESPACE
