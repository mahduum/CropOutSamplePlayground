#include "Mutants/CropoutDayClock.h"

namespace
{
	constexpr float SecondsPerMinute = 60.f;
	/** Shorter phases would never let the clock get ahead. */
	constexpr float MinPhaseHours = 0.01f;

	float WrapHour(const float Hour)
	{
		const float Wrapped = FMath::Fmod(Hour, FCropoutDayClock::HoursPerDay);
		return Wrapped < 0.f ? Wrapped + FCropoutDayClock::HoursPerDay : Wrapped;
	}
}

void FCropoutDayClock::SetHour(const float NewHour)
{
	Hour = WrapHour(NewHour);
}

ECropoutDayPhase FCropoutDayClock::GetPhase(const float AtHour) const
{
	return AtHour >= Settings.DayStartHour && AtHour < Settings.NightStartHour ? ECropoutDayPhase::Day : ECropoutDayPhase::Night;
}

float FCropoutDayClock::GetPhaseHours(const ECropoutDayPhase Phase) const
{
	const float DayHours = Settings.NightStartHour - Settings.DayStartHour;
	return FMath::Max(Phase == ECropoutDayPhase::Day ? DayHours : HoursPerDay - DayHours, MinPhaseHours);
}

float FCropoutDayClock::GetHoursIntoPhase() const
{
	return WrapHour(Hour - (GetPhase() == ECropoutDayPhase::Day ? Settings.DayStartHour : Settings.NightStartHour));
}

float FCropoutDayClock::GetPhaseProgress() const
{
	return FMath::Clamp(GetHoursIntoPhase() / GetPhaseHours(GetPhase()), 0.f, 1.f);
}

void FCropoutDayClock::Advance(float Seconds)
{
	// Step by step to the next sunset or sunrise, because the speed changes there. A whole day is two or three steps; the
	// limit only stops wrong settings from looping for ever.
	constexpr int32 MaxSteps = 64;
	for (int32 Step = 0; Step < MaxSteps && Seconds > 0.f; ++Step)
	{
		const ECropoutDayPhase Phase = GetPhase();
		const float PhaseHours = GetPhaseHours(Phase);
		const float PhaseSeconds = FMath::Max((Phase == ECropoutDayPhase::Day ? Settings.DayMinutes : Settings.NightMinutes) * SecondsPerMinute, 1.f);
		const float SecondsLeft = FMath::Max(PhaseHours - GetHoursIntoPhase(), 0.f) / PhaseHours * PhaseSeconds;
		if (Seconds < SecondsLeft)
		{
			Hour = WrapHour(Hour + Seconds / PhaseSeconds * PhaseHours);
			return;
		}
		Seconds -= SecondsLeft;
		// Exactly the hour of the change: adding up small steps could stop just before it.
		Hour = WrapHour(Phase == ECropoutDayPhase::Day ? Settings.NightStartHour : Settings.DayStartHour);
	}
}

FCropoutSkyLightState FCropoutDayClock::GetLight(const float NoonElevation) const
{
	// Sun and moon change at the same place: the lowest point at the evening side, and in the morning at the other one. So the one
	// light can be both, without a jump of the shadows.
	const float Progress = GetPhaseProgress();
	const float Height = FMath::Sin(Progress * UE_PI);
	const float Turned = (Progress - 0.5f) * Settings.SunSweep;
	FCropoutSkyLightState Light;
	if (GetPhase() == ECropoutDayPhase::Night)
	{
		Light.Elevation = FMath::Lerp(Settings.LowestElevation, Settings.MoonElevation, Height);
		Light.YawOffset = -Turned;
		Light.NightAmount = 1.f;
		return Light;
	}
	const float DayHours = GetPhaseHours(ECropoutDayPhase::Day);
	const float HoursToEdge = FMath::Min(Progress, 1.f - Progress) * DayHours;
	Light.Elevation = FMath::Lerp(Settings.LowestElevation, NoonElevation, Height);
	Light.YawOffset = Turned;
	Light.NightAmount = 1.f - FMath::SmoothStep(0.f, FMath::Min(Settings.TwilightHours, DayHours * 0.5f), HoursToEdge);
	return Light;
}
