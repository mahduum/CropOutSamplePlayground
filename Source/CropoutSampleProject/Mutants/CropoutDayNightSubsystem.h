#pragma once

// Day and night. Turns the directional light that is already in the map: by day it is the sun, at night the moon. The sky
// atmosphere and the sky light follow by themselves (the sky light of the map captures the sky in real time).
// Others ask GetPhase or listen to OnPhaseChanged. Nothing should read the angle of the light.

#include "Mutants/CropoutDayClock.h"
#include "Subsystems/WorldSubsystem.h"
#include "CropoutDayNightSubsystem.generated.h"

class APostProcessVolume;
class UDirectionalLightComponent;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FCropoutDayPhaseChanged, ECropoutDayPhase, Phase);

UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutDayNightSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	/** Sent once when the night starts and once when it ends. */
	UPROPERTY(BlueprintAssignable, Category = "Cropout|Day and Night")
	FCropoutDayPhaseChanged OnPhaseChanged;

	/** False in maps without day and night. */
	UFUNCTION(BlueprintPure, Category = "Cropout|Day and Night")
	bool IsRunning() const { return bRunning; }

	UFUNCTION(BlueprintPure, Category = "Cropout|Day and Night")
	ECropoutDayPhase GetPhase() const { return Phase; }

	/** 0 to 24. */
	UFUNCTION(BlueprintPure, Category = "Cropout|Day and Night")
	float GetHour() const { return Clock.GetHour(); }

	/** Jumps to a time of day. Sends OnPhaseChanged if that is in the other phase. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Day and Night")
	void SetHour(float Hour);

	/** Time of day of a new game. */
	void ResetHour() { SetHour(Clock.Settings.StartHour); }

	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	void FindSun(const UWorld& World);
	void ApplyLight();
	void UpdatePhase();

	FCropoutDayClock Clock;
	ECropoutDayPhase Phase = ECropoutDayPhase::Day;
	bool bRunning = false;

	//~ Weak: the light and the volume belong to the level.
	TWeakObjectPtr<UDirectionalLightComponent> Sun;
	TWeakObjectPtr<APostProcessVolume> NightExposure;

	//~ The light as it was placed in the map: how the sun looks at noon.
	FRotator NoonRotation = FRotator::ZeroRotator;
	float SunIntensity = 0.f;
	FLinearColor SunColor = FLinearColor::White;
};
