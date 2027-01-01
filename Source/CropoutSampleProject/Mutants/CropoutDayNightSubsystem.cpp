#include "Mutants/CropoutDayNightSubsystem.h"
#include "Components/DirectionalLightComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Mass/CropoutMassTypes.h"
#include "Mutants/CropoutMutantData.h"

namespace
{
	/** Above the volumes of the map, whose exposure it changes at night. */
	constexpr float NightVolumePriority = 100.f;

	FAutoConsoleCommandWithWorldAndArgs SetHourCommand(TEXT("Cropout.SetHour"), TEXT("Jumps to a time of day, 0 to 24."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
		{
			UCropoutDayNightSubsystem* DayNight = UWorld::GetSubsystem<UCropoutDayNightSubsystem>(World);
			if (DayNight && Args.Num() == 1)
			{
				DayNight->SetHour(FCString::Atof(*Args[0]));
			}
		}));
}

bool UCropoutDayNightSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UCropoutDayNightSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UCropoutDayNightSubsystem, STATGROUP_Tickables);
}

void UCropoutDayNightSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);

	const UCropoutMutantData* Data = UCropoutMutantData::FindFor(InWorld);
	if (!Data)
	{
		return;
	}
	Clock.Settings = Data->Day;
	Clock.SetHour(Clock.Settings.StartHour);
	Phase = Clock.GetPhase();
	bRunning = true;
	FindSun(InWorld);

	FActorSpawnParameters Parameters;
	Parameters.ObjectFlags |= RF_Transient;
	APostProcessVolume* Volume = InWorld.SpawnActor<APostProcessVolume>(Parameters);
	if (Volume)
	{
		Volume->bUnbound = true;
		Volume->Priority = NightVolumePriority;
		Volume->BlendWeight = 0.f;
		Volume->Settings.bOverride_AutoExposureBias = true;
		Volume->Settings.AutoExposureBias = Clock.Settings.NightExposureBias;
		NightExposure = Volume;
	}
	ApplyLight();
}

void UCropoutDayNightSubsystem::FindSun(const UWorld& World)
{
	for (TActorIterator<ADirectionalLight> It(&World); It; ++It)
	{
		UDirectionalLightComponent* Light = Cast<UDirectionalLightComponent>(It->GetLightComponent());
		if (!Light || !Light->IsUsedAsAtmosphereSunLight())
		{
			continue;
		}
		if (Light->Mobility != EComponentMobility::Movable)
		{
			UE_LOG(LogCropoutMass, Warning, TEXT("%s has to be Movable to become night. It stays as it is."), *It->GetName());
			continue;
		}
		Sun = Light;
		NoonRotation = Light->GetComponentRotation();
		SunIntensity = Light->Intensity;
		SunColor = Light->GetLightColor();
		return;
	}
	UE_LOG(LogCropoutMass, Warning, TEXT("No movable directional light with Atmosphere Sun Light: the night will not be visible."));
}

void UCropoutDayNightSubsystem::Tick(const float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (bRunning)
	{
		Clock.Advance(DeltaTime);
		ApplyLight();
		UpdatePhase();
	}
}

void UCropoutDayNightSubsystem::SetHour(const float Hour)
{
	if (bRunning)
	{
		Clock.SetHour(Hour);
		ApplyLight();
		UpdatePhase();
	}
}

void UCropoutDayNightSubsystem::ApplyLight()
{
	const FCropoutSkyLightState State = Clock.GetLight(-NoonRotation.Pitch);
	if (UDirectionalLightComponent* Light = Sun.Get())
	{
		Light->SetWorldRotation(FRotator(-State.Elevation, NoonRotation.Yaw + State.YawOffset, NoonRotation.Roll));
		Light->SetIntensity(SunIntensity * FMath::Lerp(1.f, Clock.Settings.MoonBrightness, State.NightAmount));
		Light->SetLightColor(FMath::Lerp(SunColor, Clock.Settings.MoonColor, State.NightAmount));
	}
	if (APostProcessVolume* Volume = NightExposure.Get())
	{
		Volume->BlendWeight = State.NightAmount;
	}
}

void UCropoutDayNightSubsystem::UpdatePhase()
{
	const ECropoutDayPhase NewPhase = Clock.GetPhase();
	if (NewPhase != Phase)
	{
		Phase = NewPhase;
		OnPhaseChanged.Broadcast(Phase);
	}
}
