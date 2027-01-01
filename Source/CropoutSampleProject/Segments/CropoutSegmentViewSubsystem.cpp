#include "Segments/CropoutSegmentViewSubsystem.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "GameFramework/HUD.h"
#include "GameFramework/PlayerController.h"
#include "InputMappingContext.h"
#include "Mass/CropoutVillagerAvatar.h"
#include "MassVisualizer.h"
#include "Mutants/CropoutAttackViewSubsystem.h"
#include "Segments/CropoutSegmentActor.h"
#include "Segments/CropoutSegmentData.h"
#include "Segments/CropoutSegmentSubsystem.h"
#include "UObject/UObjectIterator.h"

#define LOCTEXT_NAMESPACE "CropoutSegments"

using namespace CropoutSegments;

namespace
{
	const FLinearColor GoodColor(0.35f, 1.f, 0.45f);
	const FLinearColor ExistingColor(0.45f, 0.75f, 1.f);
	const FLinearColor BadColor(1.f, 0.25f, 0.2f);
	const FLinearColor WaterColor(0.1f, 0.4f, 1.f);
	const FLinearColor TextColor(0.95f, 0.95f, 0.9f);
	const FLinearColor DimColor(0.55f, 0.55f, 0.55f);
	constexpr float LineThickness = 2.f;
}

bool UCropoutSegmentViewSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UCropoutSegmentViewSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UCropoutSegmentViewSubsystem, STATGROUP_Tickables);
}

void UCropoutSegmentViewSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	Segments = InWorld.GetSubsystem<UCropoutSegmentSubsystem>();
	DrawHandle = AHUD::OnHUDPostRender.AddUObject(this, &ThisClass::Draw);
}

void UCropoutSegmentViewSubsystem::Deinitialize()
{
	AHUD::OnHUDPostRender.Remove(DrawHandle);
	DrawHandle.Reset();
	Super::Deinitialize();
}

// ---------------------------------------------------------------------------------------------------------------------
// Keys
// ---------------------------------------------------------------------------------------------------------------------

void UCropoutSegmentViewSubsystem::BindInput(APlayerController& InPlayer)
{
	const ULocalPlayer* LocalPlayer = InPlayer.GetLocalPlayer();
	UEnhancedInputLocalPlayerSubsystem* Contexts = LocalPlayer ? LocalPlayer->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>() : nullptr;
	if (!Contexts)
	{
		return;
	}
	Player = &InPlayer;
	// A component of its own on top of the others: the player Blueprint does not have to know about tunnels.
	UEnhancedInputComponent* Component = NewObject<UEnhancedInputComponent>(&InPlayer, NAME_None, RF_Transient);
	Component->RegisterComponent();
	Component->bBlockInput = false;
	InPlayer.PushInputComponent(Component);
	Input = Component;

	const FCropoutSegmentInput& Keys = Segments->GetData()->Input;
	const auto Bind = [this, Component](const TSoftObjectPtr<UInputAction>& Action, TFunction<void()>&& Function)
	{
		if (const UInputAction* Loaded = Action.LoadSynchronous())
		{
			Component->BindActionValueLambda(Loaded, ETriggerEvent::Started, [WeakThis = MakeWeakObjectPtr(this), Function = MoveTemp(Function)](const FInputActionValue&)
			{
				if (WeakThis.IsValid())
				{
					Function();
				}
			});
		}
	};
	Bind(Keys.ToggleView, [this]() { ToggleView(); });
	Bind(Keys.FloorUp, [this]() { ChangeFloor(1); });
	Bind(Keys.FloorDown, [this]() { ChangeFloor(-1); });
	Bind(Keys.DrawShaft, [this]() { SetTool(Tool == ECropoutSegmentTool::Shaft ? ECropoutSegmentTool::None : ECropoutSegmentTool::Shaft); });
	Bind(Keys.DrawCorridor, [this]() { SetTool(Tool == ECropoutSegmentTool::Corridor ? ECropoutSegmentTool::None : ECropoutSegmentTool::Corridor); });
	Bind(Keys.Place, [this]() { Place(); });
	Bind(Keys.NextEndOption, [this]() { NextEndOption(); });
	Bind(Keys.NextSideOption, [this]() { NextSideOption(); });
	Bind(Keys.Cancel, [this]() { Cancel(); });
	if (const UInputMappingContext* View = Keys.ViewContext.LoadSynchronous())
	{
		Contexts->AddMappingContext(View, Keys.DrawContextPriority);
	}
}

void UCropoutSegmentViewSubsystem::UpdateDrawContext()
{
	// Also while only looking: a click would otherwise select villagers on the surface that are not shown.
	const bool bWanted = Tool != ECropoutSegmentTool::None || ViewFloor != GroundFloor;
	const ULocalPlayer* LocalPlayer = Player.IsValid() ? Player->GetLocalPlayer() : nullptr;
	UEnhancedInputLocalPlayerSubsystem* Contexts = LocalPlayer ? LocalPlayer->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>() : nullptr;
	const FCropoutSegmentInput& Keys = Segments->GetData()->Input;
	const UInputMappingContext* Context = Keys.DrawContext.LoadSynchronous();
	if (bWanted == bDrawContextActive || !Contexts || !Context)
	{
		return;
	}
	bDrawContextActive = bWanted;
	if (bWanted)
	{
		Contexts->AddMappingContext(Context, Keys.DrawContextPriority);
	}
	else
	{
		Contexts->RemoveMappingContext(Context);
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// View
// ---------------------------------------------------------------------------------------------------------------------

void UCropoutSegmentViewSubsystem::SetViewFloor(int32 Floor)
{
	if (!Segments || !Segments->IsStarted())
	{
		return;
	}
	Floor = FMath::Min(Floor, GroundFloor);
	if (Floor == ViewFloor)
	{
		return;
	}
	ViewFloor = Floor;
	Segments->SetViewFloor(Floor);
	if (Floor != GroundFloor)
	{
		LastFloor = Floor;
		HideSurface();
	}
	else
	{
		ShowSurface();
	}
	if (Tool == ECropoutSegmentTool::Corridor && Start.IsSet() && Start->Z != Floor)
	{
		Start.Reset();
	}
}

void UCropoutSegmentViewSubsystem::ToggleView()
{
	SetViewFloor(ViewFloor == GroundFloor ? LastFloor : GroundFloor);
	if (ViewFloor == GroundFloor && Tool == ECropoutSegmentTool::Corridor)
	{
		SetTool(ECropoutSegmentTool::None);
	}
}

void UCropoutSegmentViewSubsystem::ChangeFloor(const int32 Change)
{
	// Not deeper than the tunnels the player knows.
	int32 Lowest = GroundFloor - 1;
	for (int32 Cell = 0; Cell < Segments->GetNetwork().Num(); ++Cell)
	{
		if (Segments->IsKnown(Cell))
		{
			Lowest = FMath::Min(Lowest, Segments->GetNetwork().GetCell(Cell).Place.Z);
		}
	}
	const int32 Highest = Tool == ECropoutSegmentTool::Corridor ? GroundFloor - 1 : GroundFloor;
	SetViewFloor(FMath::Clamp(ViewFloor + Change, Lowest, Highest));
}

void UCropoutSegmentViewSubsystem::HideSurface()
{
	APlayerController* Controller = Player.Get();
	if (!Controller)
	{
		return;
	}
	// For this player's view only: nothing in the world changes, so nothing has to be repaired if the view ends unexpectedly.
	for (TObjectIterator<UPrimitiveComponent> It; It; ++It)
	{
		UPrimitiveComponent* Component = *It;
		const AActor* Owner = Component->GetOwner();
		if (Component->GetWorld() != GetWorld() || !Component->IsRegistered() || !Owner || Owner == Segments->GetActor()
			|| Owner->IsA<AMassVisualizer>() || Owner->IsA<ACropoutVillagerAvatar>() || HiddenComponents.Contains(Component))
		{
			continue;
		}
		HiddenComponents.Add(Component);
		Controller->HiddenPrimitiveComponents.Add(Component);
	}
}

void UCropoutSegmentViewSubsystem::ShowSurface()
{
	if (APlayerController* Controller = Player.Get())
	{
		Controller->HiddenPrimitiveComponents.RemoveAll([this](const TWeakObjectPtr<UPrimitiveComponent>& Component) { return HiddenComponents.Contains(Component); });
	}
	HiddenComponents.Reset();
}

// ---------------------------------------------------------------------------------------------------------------------
// Drawing tunnels
// ---------------------------------------------------------------------------------------------------------------------

void UCropoutSegmentViewSubsystem::SetTool(const ECropoutSegmentTool InTool)
{
	if (!Segments || !Segments->IsStarted())
	{
		return;
	}
	Tool = InTool;
	Start.Reset();
	WantedEnd.Reset();
	WantedSide.Reset();
	Plan = FCropoutSegmentPlan();
	if (Tool == ECropoutSegmentTool::Corridor && ViewFloor == GroundFloor)
	{
		SetViewFloor(LastFloor); // corridors begin in a tunnel
	}
}

bool UCropoutSegmentViewSubsystem::GetPointerRay(FVector& OutOrigin, FVector& OutDirection) const
{
	const APlayerController* Controller = Player.Get();
	if (!Controller)
	{
		return false;
	}
	return FixedPointer.IsSet() ? Controller->DeprojectScreenPositionToWorld(FixedPointer->X, FixedPointer->Y, OutOrigin, OutDirection)
		: Controller->DeprojectMousePositionToWorld(OutOrigin, OutDirection);
}

FIntVector UCropoutSegmentViewSubsystem::FindShaftStart(const FIntVector& Place) const
{
	const FCropoutSegmentNetwork& Network = Segments->GetNetwork();
	const auto GetBottom = [this, &Network](const FIntVector& Top)
	{
		const FIntVector Bottom = Network.FindShaftBottom(Top);
		return Bottom != Top && Segments->IsKnown(Network.FindIndex(Bottom)) ? Bottom : Top;
	};
	const FIntVector Bottom = GetBottom(Place);
	if (Bottom != Place || Place.Z != GroundFloor)
	{
		return Bottom;
	}
	// The wall of an entrance stands on the cells around it, and nothing else can be built there.
	for (int32 Y = -1; Y <= 1; ++Y)
	{
		for (int32 X = -1; X <= 1; ++X)
		{
			const FIntVector Beside = Place + FIntVector(X, Y, 0);
			const FIntVector Found = GetBottom(Beside);
			if (Found != Beside)
			{
				return Found;
			}
		}
	}
	return Place;
}

void UCropoutSegmentViewSubsystem::CheckCorridorStart()
{
	Plan = FCropoutSegmentPlan();
	const int32 Cell = Segments->GetNetwork().FindIndex(Cursor.GetValue());
	if (Cell == INDEX_NONE || !Segments->IsKnown(Cell))
	{
		Plan.Problem = ECropoutSegmentProblem::NoTunnelHere;
		Plan.ProblemPlace = Cursor.GetValue();
	}
	else if (Segments->GetNetwork().GetCell(Cell).bFlooded)
	{
		Plan.Problem = ECropoutSegmentProblem::Flooded;
		Plan.ProblemPlace = Cursor.GetValue();
	}
}

void UCropoutSegmentViewSubsystem::UpdatePlan()
{
	Plan = FCropoutSegmentPlan();
	bBeginsAnew = false;
	Cursor.Reset();
	FVector Origin, Direction;
	if (!GetPointerRay(Origin, Direction))
	{
		return;
	}
	TOptional<FIntVector> Pointed; // without being moved onto the straight line
	FCropoutSegmentDrawing Drawing;
	Drawing.Kind = Tool == ECropoutSegmentTool::Shaft ? ECropoutSegmentKind::Shaft : ECropoutSegmentKind::Corridor;
	Drawing.End = WantedEnd;
	Drawing.Side = WantedSide;

	if (Tool == ECropoutSegmentTool::Shaft && Start.IsSet())
	{
		// The pointer moves along the vertical line through the start.
		const FVector Top = GetLocation(Start.GetValue());
		constexpr double Far = 1000000.0;
		FVector OnRay, OnAxis;
		FMath::SegmentDistToSegmentSafe(Origin, Origin + Direction * Far, Top, Top - FVector(0.0, 0.0, FloorHeight * Segments->GetData()->MaxRunLength), OnRay, OnAxis);
		Cursor = Start.GetValue() - FIntVector(0, 0, FMath::Max(FMath::RoundToInt32((Top.Z - OnAxis.Z) / FloorHeight), 1));
	}
	else if (Direction.Z < -UE_KINDA_SMALL_NUMBER)
	{
		const double Height = ViewFloor * FloorHeight;
		Cursor = GetPlace(Origin + Direction * ((Height - Origin.Z) / Direction.Z), ViewFloor);
		Pointed = Cursor;
		if (Tool == ECropoutSegmentTool::Shaft)
		{
			Cursor = FindShaftStart(Cursor.GetValue());
		}
		else if (Tool == ECropoutSegmentTool::Corridor && Start.IsSet())
		{
			// Straight: along the axis the pointer is farther away on.
			const FIntVector Distance = Cursor.GetValue() - Start.GetValue();
			(FMath::Abs(Distance.X) >= FMath::Abs(Distance.Y) ? Cursor->Y : Cursor->X) = FMath::Abs(Distance.X) >= FMath::Abs(Distance.Y) ? Start->Y : Start->X;
		}
	}
	if (!Cursor.IsSet())
	{
		return;
	}
	if (Start.IsSet())
	{
		Drawing.From = Start.GetValue();
		Drawing.To = Cursor.GetValue();
	}
	else
	{
		// Shows before the first click whether anything can begin here: the shortest possible shaft, or a tunnel.
		Drawing.From = Cursor.GetValue();
		Drawing.To = Cursor.GetValue() - FIntVector(0, 0, 1);
		if (Tool == ECropoutSegmentTool::Corridor)
		{
			CheckCorridorStart();
			return;
		}
	}
	Plan = Segments->Plan(Drawing);
	if (Tool == ECropoutSegmentTool::Corridor && Pointed.IsSet() && Pointed != Start)
	{
		// A tunnel that cannot be connected with the start: the player wants to branch off there.
		const int32 Cell = Segments->GetNetwork().FindIndex(Pointed.GetValue());
		if (Cell != INDEX_NONE && Segments->IsKnown(Cell) && (Pointed != Cursor || !Plan.IsPossible()))
		{
			bBeginsAnew = true;
			Cursor = Pointed;
			CheckCorridorStart();
		}
	}
}

void UCropoutSegmentViewSubsystem::Place()
{
	if (Tool == ECropoutSegmentTool::None || !Segments || !Segments->IsStarted())
	{
		return;
	}
	UpdatePlan(); // the pointer may have moved since the last frame
	if (!Cursor.IsSet() || Plan.Problem != ECropoutSegmentProblem::None)
	{
		return;
	}
	if (!Start.IsSet() || bBeginsAnew)
	{
		Start = Cursor;
		WantedEnd.Reset();
		WantedSide.Reset();
		return;
	}
	if (Segments->Build(Plan))
	{
		// A corridor goes on from its end, a shaft is complete.
		Start = Tool == ECropoutSegmentTool::Corridor ? Cursor : TOptional<FIntVector>();
		WantedEnd.Reset();
		WantedSide.Reset();
	}
}

void UCropoutSegmentViewSubsystem::NextOption(const TArray<FCropoutSegmentOption>& Options, const int32 Selected, TOptional<ECropoutSegmentChoice>& Wanted)
{
	for (int32 Step = 1; Step <= Options.Num(); ++Step)
	{
		const FCropoutSegmentOption& Option = Options[(FMath::Max(Selected, 0) + Step) % Options.Num()];
		if (Option.Problem == ECropoutSegmentProblem::None)
		{
			Wanted = Option.Choice;
			return;
		}
	}
}

void UCropoutSegmentViewSubsystem::NextEndOption()
{
	NextOption(Plan.EndOptions, Plan.EndOption, WantedEnd);
}

void UCropoutSegmentViewSubsystem::NextSideOption()
{
	NextOption(Plan.SideOptions, Plan.SideOption, WantedSide);
}

void UCropoutSegmentViewSubsystem::Cancel()
{
	if (Start.IsSet())
	{
		Start.Reset();
	}
	else if (Tool != ECropoutSegmentTool::None)
	{
		SetTool(ECropoutSegmentTool::None);
	}
	else
	{
		SetViewFloor(GroundFloor);
	}
}

void UCropoutSegmentViewSubsystem::Tick(const float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!Segments || !Segments->IsStarted())
	{
		return;
	}
	if (!Player.IsValid())
	{
		APlayerController* Controller = GetWorld()->GetFirstPlayerController();
		if (Controller && Controller->IsLocalController())
		{
			BindInput(*Controller);
		}
		return;
	}
	const UCropoutAttackViewSubsystem* Attack = GetWorld()->GetSubsystem<UCropoutAttackViewSubsystem>();
	bAttackShown = Attack && (Attack->IsWatching() || Attack->IsMutantView());
	Segments->SetSeenThroughHoles(AreHolesOpen());
	if (bAttackShown)
	{
		SetTool(ECropoutSegmentTool::None);
		SetViewFloor(GroundFloor);
	}
	UpdateDrawContext();
	if (Tool != ECropoutSegmentTool::None)
	{
		UpdatePlan();
	}
	TimeToHide -= DeltaTime;
	if (ViewFloor != GroundFloor && TimeToHide <= 0.f)
	{
		constexpr float HideInterval = 0.5f;
		TimeToHide = HideInterval;
		HideSurface(); // what has appeared meanwhile
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// On the screen
// ---------------------------------------------------------------------------------------------------------------------

void UCropoutSegmentViewSubsystem::DrawCell(AHUD& HUD, const FIntVector& Place, const FLinearColor& Color, const float Fill) const
{
	constexpr double Half = CellSize * 0.5 - 4.0;
	const FVector Center = GetLocation(Place);
	FVector2D Corners[4];
	const FVector2D Offsets[] = {FVector2D(-Half, -Half), FVector2D(Half, -Half), FVector2D(Half, Half), FVector2D(-Half, Half)};
	for (int32 Index = 0; Index < 4; ++Index)
	{
		const FVector OnScreen = HUD.Project(Center + FVector(Offsets[Index], 0.0));
		if (OnScreen.Z <= 0.0)
		{
			return; // behind the camera
		}
		Corners[Index] = FVector2D(OnScreen);
	}
	if (Fill > 0.f)
	{
		// Hatched: a HUD draws lines and upright rectangles, but no area seen at an angle.
		constexpr int32 NumLines = 8;
		for (int32 Line = 1; Line < NumLines; ++Line)
		{
			const double Alpha = static_cast<double>(Line) / NumLines;
			const FVector2D A = FMath::Lerp(Corners[0], Corners[1], Alpha);
			const FVector2D B = FMath::Lerp(Corners[3], Corners[2], Alpha);
			HUD.DrawLine(A.X, A.Y, B.X, B.Y, Color.CopyWithNewOpacity(Fill), LineThickness);
		}
	}
	for (int32 Index = 0; Index < 4; ++Index)
	{
		const FVector2D& A = Corners[Index];
		const FVector2D& B = Corners[(Index + 1) % 4];
		HUD.DrawLine(A.X, A.Y, B.X, B.Y, Color, LineThickness);
	}
}

void UCropoutSegmentViewSubsystem::Draw(AHUD* HUD, UCanvas* Canvas) const
{
	// The broadcast is global, see UCropoutSelectionSubsystem::DrawBox.
	if (!HUD || !Canvas || HUD->GetWorld() != GetWorld() || !Segments || !Segments->IsStarted())
	{
		return;
	}
	const UCropoutAttackViewSubsystem* Attack = GetWorld()->GetSubsystem<UCropoutAttackViewSubsystem>();
	if (Attack && (Attack->IsWatching() || Attack->IsMutantView()))
	{
		return;
	}
	constexpr float Light = 0.12f;
	constexpr float Strong = 0.35f;

	// 1. Planned pieces and water.
	const FCropoutSegmentNetwork& Network = Segments->GetNetwork();
	const bool bBelow = ViewFloor != GroundFloor;
	for (int32 Index = 0; Index < Network.Num() && (bBelow || Tool != ECropoutSegmentTool::None); ++Index)
	{
		const FCropoutSegmentCell& Cell = Network.GetCell(Index);
		if (!Segments->IsKnown(Index) || (bBelow ? Cell.Place.Z != ViewFloor : !Cell.IsEntrance()))
		{
			continue;
		}
		if (Cell.bFlooded)
		{
			DrawCell(*HUD, Cell.Place, WaterColor, Strong);
		}
		else if (!Cell.IsDug() || !bBelow)
		{
			DrawCell(*HUD, Cell.Place, ExistingColor, 0.f); // only the outline, the hologram shows the rest
		}
	}

	// 2. What would be built.
	const bool bPossible = Plan.Problem == ECropoutSegmentProblem::None;
	if (Tool != ECropoutSegmentTool::None && Cursor.IsSet())
	{
		const FLinearColor Color = bPossible ? GoodColor : BadColor;
		if (Start.IsSet() && !bBeginsAnew)
		{
			FIntVector Before = Start.GetValue();
			DrawCell(*HUD, Before, Color, Light);
			for (const FCropoutSegmentCell& Cell : Plan.Cells)
			{
				DrawCell(*HUD, Cell.Place, Cell.bFlooded ? WaterColor : Color, Cell.Place == Cursor.GetValue() ? Strong : Light);
				if (Cell.bShaftUp)
				{
					// The edges of the shaft.
					constexpr double Half = CellSize * 0.5;
					for (const FVector2D& Corner : {FVector2D(-Half, -Half), FVector2D(Half, -Half), FVector2D(Half, Half), FVector2D(-Half, Half)})
					{
						const FVector A = HUD->Project(GetLocation(Before) + FVector(Corner, 0.0));
						const FVector B = HUD->Project(GetLocation(Cell.Place) + FVector(Corner, 0.0));
						HUD->DrawLine(A.X, A.Y, B.X, B.Y, Color, LineThickness);
					}
				}
				Before = Cell.Place;
			}
		}
		DrawCell(*HUD, Cursor.GetValue(), Color, Strong);
		if (Tool == ECropoutSegmentTool::Shaft && Cursor->Z != GroundFloor)
		{
			const FVector Label = HUD->Project(GetLocation(Cursor.GetValue()));
			HUD->DrawText(FText::Format(LOCTEXT("DownTo", "Floor {0}"), FText::AsNumber(-Cursor->Z)).ToString(), Color, Label.X, Label.Y, GEngine->GetMediumFont());
		}
		if (!bPossible)
		{
			DrawCell(*HUD, Plan.ProblemPlace, BadColor, Strong);
		}
	}

	// 3. Text.
	struct FLine
	{
		FString Text;
		FLinearColor Color;
	};
	TArray<FLine> Lines;
	const auto GetName = [](const UEnum* Enum, const int64 Value) { return Enum->GetDisplayNameTextByValue(Value).ToString(); };
	const auto AddOptions = [&](const FText& Title, const TArray<FCropoutSegmentOption>& Options, const int32 Selected)
	{
		if (Options.IsEmpty())
		{
			return;
		}
		Lines.Add({Title.ToString(), TextColor});
		for (int32 Index = 0; Index < Options.Num(); ++Index)
		{
			const FCropoutSegmentOption& Option = Options[Index];
			FString Text = (Index == Selected ? TEXT("  > ") : TEXT("     ")) + GetName(StaticEnum<ECropoutSegmentChoice>(), static_cast<int64>(Option.Choice));
			if (Option.Problem != ECropoutSegmentProblem::None)
			{
				Text += TEXT(": ") + GetName(StaticEnum<ECropoutSegmentProblem>(), static_cast<int64>(Option.Problem));
			}
			Lines.Add({Text, Option.Problem != ECropoutSegmentProblem::None ? DimColor : Index == Selected ? GoodColor : TextColor});
		}
	};
	switch (Tool)
	{
	case ECropoutSegmentTool::None:
		Lines.Add({LOCTEXT("Keys", "Tunnels:  B  dig a shaft    N  dig a corridor    V  look below ground").ToString(), DimColor});
		break;
	case ECropoutSegmentTool::Shaft:
		if (Start.IsSet() && Cursor.IsSet())
		{
			Lines.Add({FText::Format(LOCTEXT("ShaftDepth", "Shaft: {0} {0}|plural(one=floor,other=floors) deeper, down to floor {1}. Move the mouse down for more, click to dig"),
				FText::AsNumber(Start->Z - Cursor->Z), FText::AsNumber(-Cursor->Z)).ToString(), TextColor});
		}
		else if (Cursor.IsSet() && Cursor->Z != GroundFloor && Plan.Problem == ECropoutSegmentProblem::None)
		{
			Lines.Add({FText::Format(LOCTEXT("ShaftGoesOn", "Shaft: click to dig deeper from floor {0}"), FText::AsNumber(-Cursor->Z)).ToString(), TextColor});
		}
		else
		{
			Lines.Add({LOCTEXT("ShaftStart", "Shaft: click on free ground, or on a shaft to dig it deeper").ToString(), TextColor});
		}
		break;
	case ECropoutSegmentTool::Corridor:
		Lines.Add({(Start.IsSet() && !bBeginsAnew ? LOCTEXT("CorridorEnd", "Corridor: choose the end, click to dig. Or click another tunnel to begin there")
			: LOCTEXT("CorridorStart", "Corridor: click on the tunnel where it begins, dug or only planned")).ToString(), TextColor});
		break;
	}
	if (bBelow)
	{
		Lines.Add({FText::Format(LOCTEXT("Floor", "Floor {0}   (Page Up / Page Down)   V  back to the surface"), FText::AsNumber(-ViewFloor)).ToString(), TextColor});
	}
	if (Tool != ECropoutSegmentTool::None)
	{
		if (!bPossible)
		{
			Lines.Add({GetName(StaticEnum<ECropoutSegmentProblem>(), static_cast<int64>(Plan.Problem)), BadColor});
		}
		if (Start.IsSet())
		{
			if (Plan.StartJunction != ECropoutSegmentJunction::None)
			{
				Lines.Add({FText::Format(LOCTEXT("Start", "Start: {0}"), StaticEnum<ECropoutSegmentJunction>()->GetDisplayNameTextByValue(static_cast<int64>(Plan.StartJunction))).ToString(), TextColor});
			}
			AddOptions(LOCTEXT("End", "End (right click)"), Plan.EndOptions, Plan.EndOption);
			AddOptions(Tool == ECropoutSegmentTool::Shaft ? LOCTEXT("Ladder", "Ladder (Q)") : LOCTEXT("Sides", "Sides (Q)"), Plan.SideOptions, Plan.SideOption);
			if (Plan.NumFlooded > 0)
			{
				Lines.Add({FText::Format(LOCTEXT("Water", "{0} pieces will be under water: nobody can pass there"), FText::AsNumber(Plan.NumFlooded)).ToString(), WaterColor});
			}
		}
		Lines.Add({LOCTEXT("Cancel", "Backspace or Esc: cancel").ToString(), DimColor});
	}
	UFont* Font = GEngine->GetMediumFont();
	constexpr float Margin = 10.f;
	const float Top = Canvas->ClipY * 0.22f; // below the resources
	float Width = 0.f, Height = 0.f, LineHeight = 0.f;
	for (const FLine& Line : Lines)
	{
		float LineWidth = 0.f;
		HUD->GetTextSize(Line.Text, LineWidth, LineHeight, Font);
		Width = FMath::Max(Width, LineWidth);
		Height += LineHeight;
	}
	HUD->DrawRect(FLinearColor(0.f, 0.f, 0.f, 0.45f), Margin, Top, Width + Margin * 2.f, Height + Margin * 2.f);
	float Y = Top + Margin;
	for (const FLine& Line : Lines)
	{
		HUD->DrawText(Line.Text, Line.Color, Margin * 2.f, Y, Font);
		Y += LineHeight;
	}
}

#undef LOCTEXT_NAMESPACE
