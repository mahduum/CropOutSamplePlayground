#pragma once

// What the mutants have heard and where it was loudest. Plain rules without a world, see UCropoutMutantSubsystem for the use.

#include "Mutants/CropoutMutantTypes.h"

/** What a noise comes from. Decides whether it can wake the nest. */
enum class ECropoutNoiseSource : uint8
{
	/** Gathering or harvesting. */
	Work,
	/** Several villagers walking in one place. */
	Group
};

class CROPOUTSAMPLEPROJECT_API FCropoutHearing
{
public:
	/** Range of a noise in cm, 0 if it cannot be heard at all. */
	static float GetWorkRange(const FCropoutHearingSettings& Settings, FName Label);
	static float GetGroupRange(const FCropoutHearingSettings& Settings) { return Settings.BaseRadius * Settings.GroupRadius; }

	/**
	 * @param Distance  from the noise to the nearest tunnel or the nest
	 * @return true if it was heard. Louder is closer: at the end of the range it counts nothing.
	 */
	bool Hear(const FVector& Location, float Range, double Distance, ECropoutNoiseSource Source, const FCropoutHearingSettings& Settings);

	/** Noises are forgotten. */
	void Fade(float Seconds, const FCropoutHearingSettings& Settings);

	/** The loudest place, null if there is none. */
	const FCropoutInterest* GetLoudest() const;

	/** Nothing more to do there. */
	void Forget(const FVector& Location, double Radius);

	bool IsAwake() const { return bAwake; }

	void Load(const FCropoutNestRecord& Record);
	void Save(FCropoutNestRecord& Record) const;
	const TArray<FCropoutInterest>& GetInterests() const { return Interests; }

private:
	TArray<FCropoutInterest> Interests;
	bool bAwake = false;
};
