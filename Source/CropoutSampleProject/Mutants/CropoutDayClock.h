#pragma once

// Time of day as plain data and rules, without a world, so that tests can run them. UCropoutDayNightSubsystem applies the
// result to the lights of the map.

#include "CropoutDayClock.generated.h"

UENUM(BlueprintType)
enum class ECropoutDayPhase : uint8
{
	Day,
	Night
};

/** When it is day and night, and how the night looks. */
USTRUCT(BlueprintType)
struct FCropoutDaySettings
{
	GENERATED_BODY()

	/** Time of day at which a new game starts. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Time", meta = (ClampMin = "0", ClampMax = "24", Units = "Hours"))
	float StartHour = 9.f;

	/** The night ends and the sun rises. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Time", meta = (ClampMin = "0", ClampMax = "24", Units = "Hours"))
	float DayStartHour = 6.f;

	/** The sun has set and the night starts. Later than Day Start Hour. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Time", meta = (ClampMin = "0", ClampMax = "24", Units = "Hours"))
	float NightStartHour = 20.f;

	/** Real minutes from sunrise to sunset. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Time", meta = (ClampMin = "0.1", Units = "min"))
	float DayMinutes = 10.f;

	/** Real minutes from sunset to sunrise. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Time", meta = (ClampMin = "0.1", Units = "min"))
	float NightMinutes = 4.f;

	/** For this long before sunset the light fades to that of the night, and back after sunrise. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Light", meta = (ClampMin = "0.1", ClampMax = "6", Units = "Hours"))
	float TwilightHours = 1.5f;

	/**
	 * How far the sun turns from sunrise to sunset. At noon it stands where the light of the map was placed. The moon takes the
	 * same way back, so the shadows never jump.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Light", meta = (ClampMin = "0", ClampMax = "180", Units = "deg"))
	float SunSweep = 120.f;

	/** Height of sun and moon above the horizon when they change. Lower: longer shadows, darker sunset. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Light", meta = (ClampMin = "1", ClampMax = "45", Units = "deg"))
	float LowestElevation = 14.f;

	/** Height of the moon above the horizon at midnight. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Light", meta = (ClampMin = "5", ClampMax = "90", Units = "deg"))
	float MoonElevation = 50.f;

	/** Moonlight as part of the sunlight of the map. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Light", meta = (ClampMin = "0", ClampMax = "1"))
	float MoonBrightness = 0.15f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Light")
	FLinearColor MoonColor = FLinearColor(0.45f, 0.6f, 1.f);

	/** Exposure compensation at night. Without it the automatic exposure would make the night as bright as the day. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Light", meta = (ClampMin = "-8", ClampMax = "4"))
	float NightExposureBias = -1.f;
};

/** What the one directional light of the map has to show. By day it is the sun, at night the moon. */
struct FCropoutSkyLightState
{
	/** Degrees above the horizon. */
	float Elevation = 0.f;
	/** Degrees, relative to the light as placed in the map. */
	float YawOffset = 0.f;
	/** 0: light of the day, 1: light of the night. */
	float NightAmount = 0.f;
};

struct CROPOUTSAMPLEPROJECT_API FCropoutDayClock
{
	static constexpr float HoursPerDay = 24.f;

	FCropoutDaySettings Settings;

	void SetHour(float NewHour);
	float GetHour() const { return Hour; }

	/** Moves the time on by real seconds. Day and night can pass at different speeds. */
	void Advance(float Seconds);

	ECropoutDayPhase GetPhase() const { return GetPhase(Hour); }
	ECropoutDayPhase GetPhase(float AtHour) const;

	/** 0 at the start of the current day or night, 1 at its end. */
	float GetPhaseProgress() const;

	/** @param NoonElevation  height of the sun at noon, degrees */
	FCropoutSkyLightState GetLight(float NoonElevation) const;

private:
	float GetPhaseHours(ECropoutDayPhase Phase) const;
	float GetHoursIntoPhase() const;

	float Hour = 12.f;
};
