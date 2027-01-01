#include "Mutants/CropoutHearing.h"

namespace
{
	/** Weaker than this a place is forgotten. */
	constexpr float MinStrength = 0.02f;
}

float FCropoutHearing::GetWorkRange(const FCropoutHearingSettings& Settings, const FName Label)
{
	const float* Factor = Settings.WorkRadius.Find(Label);
	return Factor ? FMath::Max(*Factor, 0.f) * Settings.BaseRadius : 0.f;
}

bool FCropoutHearing::Hear(const FVector& Location, const float Range, const double Distance, const ECropoutNoiseSource Source,
	const FCropoutHearingSettings& Settings)
{
	if (Range <= 0.f || Distance < 0.0 || Distance >= Range || (Source == ECropoutNoiseSource::Group && !bAwake))
	{
		return false;
	}
	bAwake = true;
	const float Strength = static_cast<float>(1.0 - Distance / Range);
	for (FCropoutInterest& Interest : Interests)
	{
		if (FVector::Dist2D(Interest.Location, Location) <= Settings.PlaceSize)
		{
			// The place moves to where most of the noise is.
			Interest.Location = FMath::Lerp(Interest.Location, Location, Strength / (Interest.Strength + Strength));
			Interest.Strength += Strength;
			return true;
		}
	}
	FCropoutInterest& Interest = Interests.AddDefaulted_GetRef();
	Interest.Location = Location;
	Interest.Strength = Strength;
	return true;
}

void FCropoutHearing::Fade(const float Seconds, const FCropoutHearingSettings& Settings)
{
	const float Factor = FMath::Pow(0.5f, Seconds / FMath::Max(Settings.HalfLife, UE_KINDA_SMALL_NUMBER));
	for (FCropoutInterest& Interest : Interests)
	{
		Interest.Strength *= Factor;
	}
	Interests.RemoveAllSwap([](const FCropoutInterest& Interest) { return Interest.Strength < MinStrength; });
}

const FCropoutInterest* FCropoutHearing::GetLoudest() const
{
	const FCropoutInterest* Loudest = nullptr;
	for (const FCropoutInterest& Interest : Interests)
	{
		if (!Loudest || Interest.Strength > Loudest->Strength)
		{
			Loudest = &Interest;
		}
	}
	return Loudest;
}

void FCropoutHearing::Forget(const FVector& Location, const double Radius)
{
	Interests.RemoveAllSwap([&Location, Radius](const FCropoutInterest& Interest) { return FVector::Dist2D(Interest.Location, Location) <= Radius; });
}

void FCropoutHearing::Load(const FCropoutNestRecord& Record)
{
	Interests = Record.Interests;
	bAwake = Record.bAwake;
}

void FCropoutHearing::Save(FCropoutNestRecord& Record) const
{
	Record.Interests = Interests;
	Record.bAwake = bAwake;
}
