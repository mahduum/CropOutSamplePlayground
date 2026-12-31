#include "ZoneRoadDemoPlayerController.h"
#include "Blueprint/GameViewportSubsystem.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "InputActionValue.h"
#include "ZoneRoadDemoView.h"
#include "ZoneRoadLaneSelector.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(ZoneRoadDemoPlayerController)

AZoneRoadDemoPlayerController::AZoneRoadDemoPlayerController()
{
	bShowMouseCursor = true;
	bAutoManageActiveCameraTarget = true;
	ViewClass = AZoneRoadDemoView::StaticClass();
	LaneSelectorClass = UZoneRoadLaneSelector::StaticClass();
}

void AZoneRoadDemoPlayerController::BeginPlay()
{
	Super::BeginPlay();
	Tool = NewObject<UZoneRoadTool>(this);
	Tool->Profile = RoadProfile;
	Tool->Options = ConnectOptions;
	Tool->bPlayerChoosesLanes = true;

	const TActorIterator<AZoneRoadDemoView> Found(GetWorld());
	View = Found ? *Found : ViewClass ? GetWorld()->SpawnActor<AZoneRoadDemoView>(ViewClass) : nullptr;

	if (const APawn* CameraPawn = GetPawn())
	{
		Focus = FVector(CameraPawn->GetActorLocation().X, CameraPawn->GetActorLocation().Y, 0.0);
	}
	PlaceCamera();

	if (const ULocalPlayer* LocalPlayer = GetLocalPlayer())
	{
		UEnhancedInputLocalPlayerSubsystem* Input = LocalPlayer->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>();
		if (Input && InputContext)
		{
			Input->AddMappingContext(InputContext, 0);
		}
	}
	UGameViewportSubsystem* Viewport = UGameViewportSubsystem::Get();
	if (IsLocalPlayerController() && LaneSelectorClass && Viewport)
	{
		LaneSelector = NewObject<UZoneRoadLaneSelector>(this, LaneSelectorClass);
		LaneSelector->SetTool(Tool);
		FGameViewportWidgetSlot Slot;
		Slot.Anchors = FAnchors(0.5f, 1.0f);
		Slot.Alignment = FVector2D(0.5, 1.0);
		Slot.Offsets = FMargin(0.0f, -30.0f, 0.0f, 0.0f);
		Viewport->AddWidgetForPlayer(LaneSelector, GetLocalPlayer(), Slot);
	}
	FInputModeGameAndUI Mode;
	Mode.SetHideCursorDuringCapture(false);
	SetInputMode(Mode);
}

void AZoneRoadDemoPlayerController::EndPlay(const EEndPlayReason::Type Reason)
{
	if (LaneSelector)
	{
		if (UGameViewportSubsystem* Viewport = UGameViewportSubsystem::Get())
		{
			Viewport->RemoveWidget(LaneSelector);
		}
		LaneSelector = nullptr;
	}
	Super::EndPlay(Reason);
}

void AZoneRoadDemoPlayerController::UpdateLaneSelector()
{
	const ESlateVisibility Wanted = Tool->GetMode() == EZoneRoadToolMode::Build ? ESlateVisibility::Visible : ESlateVisibility::Collapsed;
	if (LaneSelector && LaneSelector->GetVisibility() != Wanted)
	{
		LaneSelector->SetVisibility(Wanted);
	}
}

void AZoneRoadDemoPlayerController::SetupInputComponent()
{
	Super::SetupInputComponent();
	UEnhancedInputComponent* Input = Cast<UEnhancedInputComponent>(InputComponent);
	if (!ensureMsgf(Input, TEXT("Set the default input component class to EnhancedInputComponent in the project settings")))
	{
		return;
	}
	const auto Bind = [this, Input](const UInputAction* Action, const ETriggerEvent Event, void (AZoneRoadDemoPlayerController::*Function)())
	{
		if (Action)
		{
			Input->BindAction(Action, Event, this, Function);
		}
	};
	Bind(ClickAction, ETriggerEvent::Started, &AZoneRoadDemoPlayerController::OnClick);
	Bind(ClickAction, ETriggerEvent::Completed, &AZoneRoadDemoPlayerController::OnRelease);
	Bind(NextOptionAction, ETriggerEvent::Started, &AZoneRoadDemoPlayerController::OnNextOption);
	Bind(NextStartOptionAction, ETriggerEvent::Started, &AZoneRoadDemoPlayerController::OnNextStartOption);
	Bind(CancelAction, ETriggerEvent::Started, &AZoneRoadDemoPlayerController::OnCancel);
	Bind(ModeAction, ETriggerEvent::Started, &AZoneRoadDemoPlayerController::OnMode);
	if (BendAction)
	{
		Input->BindActionValue(BendAction);
	}
	if (MoveAction)
	{
		Input->BindAction(MoveAction, ETriggerEvent::Triggered, this, &AZoneRoadDemoPlayerController::OnMove);
	}
	if (ZoomAction)
	{
		Input->BindAction(ZoomAction, ETriggerEvent::Triggered, this, &AZoneRoadDemoPlayerController::OnZoom);
	}
}

void AZoneRoadDemoPlayerController::PlayerTick(const float DeltaTime)
{
	// Input first: a click does what the player saw in the last frame
	Super::PlayerTick(DeltaTime);
	if (!Tool)
	{
		return;
	}
	UpdateLaneSelector();
	const bool bOverInterface = !CursorOverride && LaneSelector && LaneSelector->IsHovered();
	if (bOverInterface || FindCursor(LastCursor))
	{
		Tool->Refresh(LastCursor);
		if (View)
		{
			View->ShowTool(*Tool);
		}
	}
}

bool AZoneRoadDemoPlayerController::FindCursor(FVector& OutPosition) const
{
	if (CursorOverride)
	{
		OutPosition = *CursorOverride;
		return true;
	}
	FVector Origin;
	FVector Direction;
	if (!DeprojectMousePositionToWorld(Origin, Direction))
	{
		return false;
	}
	constexpr double Reach = 1000000.0;
	FHitResult Hit;
	if (GetWorld()->LineTraceSingleByChannel(Hit, Origin, Origin + Direction * Reach, ECC_Visibility))
	{
		OutPosition = Hit.Location;
		return true;
	}
	if (Direction.Z > -UE_KINDA_SMALL_NUMBER)
	{
		return false;
	}
	OutPosition = Origin - Direction * (Origin.Z / Direction.Z);
	return true;
}

void AZoneRoadDemoPlayerController::PlaceCamera()
{
	if (APawn* CameraPawn = GetPawn())
	{
		const FRotator Rotation(Pitch, 0.0, 0.0);
		CameraPawn->SetActorLocation(Focus - Rotation.Vector() * (Height / FMath::Max(0.1, -Rotation.Vector().Z)));
		SetControlRotation(Rotation);
		CameraPawn->SetActorRotation(Rotation);
	}
}

void AZoneRoadDemoPlayerController::OnClick()
{
	const UEnhancedInputComponent* Input = Cast<UEnhancedInputComponent>(InputComponent);
	if (Tool->GetMode() == EZoneRoadToolMode::Remove)
	{
		Tool->BeginRemoval();
	}
	else if (Tool->HasStart() && Input && BendAction && Input->GetBoundActionValue(BendAction).Get<bool>())
	{
		Tool->AddBend();
	}
	else
	{
		Tool->PlaceStartOrBuild();
	}
}

void AZoneRoadDemoPlayerController::OnRelease()
{
	if (Tool->GetMode() == EZoneRoadToolMode::Remove)
	{
		Tool->EndRemoval();
	}
}

void AZoneRoadDemoPlayerController::OnNextOption()
{
	Tool->SelectNext();
}

void AZoneRoadDemoPlayerController::OnNextStartOption()
{
	Tool->SelectNextStart();
}

void AZoneRoadDemoPlayerController::OnCancel()
{
	Tool->Cancel();
}

void AZoneRoadDemoPlayerController::OnMode()
{
	Tool->SetMode(Tool->GetMode() == EZoneRoadToolMode::Build ? EZoneRoadToolMode::Remove : EZoneRoadToolMode::Build);
}

void AZoneRoadDemoPlayerController::OnMove(const FInputActionValue& Value)
{
	const FVector2D Axis = Value.Get<FVector2D>();
	Focus += FVector(Axis.Y, Axis.X, 0.0) * (Height * MoveSpeed * GetWorld()->GetDeltaSeconds());
	PlaceCamera();
}

void AZoneRoadDemoPlayerController::OnZoom(const FInputActionValue& Value)
{
	Height = FMath::Clamp(Height * (1.0 - FMath::Clamp<double>(Value.Get<float>(), -1.0, 1.0) * ZoomStep), HeightRange.X, HeightRange.Y);
	PlaceCamera();
}
