#pragma once

// What a designer sets for the mutants, and what is saved about them. The settings are edited in the mutant data asset
// (UCropoutMutantData).

#include "CoreMinimal.h"
#include "Mass/CropoutVillagerSubsystem.h"
#include "CropoutMutantTypes.generated.h"

/** What happens to a villager that was carried into the nest. */
UENUM(BlueprintType)
enum class ECropoutCaptiveFate : uint8
{
	/** One more mutant. */
	BecomesMutant,
	/** Gone for good. */
	Eaten
};

/** How mutants perceive villagers during an attack. */
UENUM(BlueprintType)
enum class ECropoutVillagerSense : uint8
{
	Heat,
	/** Sound waves from the heart. */
	Heartbeat,
	Combined
};

/** What the mutants hear. All distances are multiples of BaseRadius, the range of a mutant's senses under the ground. */
USTRUCT(BlueprintType)
struct FCropoutHearingSettings
{
	GENERATED_BODY()

	/** Range of the senses under the ground. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Hearing", meta = (ClampMin = "100", Units = "cm"))
	float BaseRadius = 3000.f;

	/**
	 * How far work is heard, per label of what is worked on, as a multiple of Base Radius. "Harvest" is the label of a grown crop.
	 * What is not listed makes no noise.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Hearing")
	TMap<FName, float> WorkRadius = {{TEXT("Stone"), 2.f}, {TEXT("Wood"), 1.5f}, {TEXT("Harvest"), 0.5f}};

	/** How far a group of walking villagers is heard, as a multiple of Base Radius. Only after a harvest noise has woken the nest. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Hearing|Groups", meta = (ClampMin = "0"))
	float GroupRadius = 0.5f;

	/** So many walking villagers in one place are a group. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Hearing|Groups", meta = (ClampMin = "2"))
	int32 GroupSize = 3;

	/** Size of such a place. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Hearing|Groups", meta = (ClampMin = "100", Units = "cm"))
	float GroupArea = 800.f;

	/** Time between two looks at who is walking. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Hearing|Groups", meta = (ClampMin = "0.1", Units = "s"))
	float GroupInterval = 1.f;

	/** Noises this close to each other add up as one place. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Hearing|Memory", meta = (ClampMin = "50", Units = "cm"))
	float PlaceSize = 600.f;

	/** After this time a noise counts half. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Hearing|Memory", meta = (ClampMin = "1", Units = "s"))
	float HalfLife = 60.f;

	/** Time between two decisions where to dig. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Hearing|Memory", meta = (ClampMin = "0.1", Units = "s"))
	float DecisionInterval = 3.f;
};

/** The attacks at night. */
USTRUCT(BlueprintType)
struct FCropoutRaidSettings
{
	GENERATED_BODY()

	/** Mutants in the nest of a new game. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Attack", meta = (ClampMin = "1", ClampMax = "50"))
	int32 StartMutants = 3;

	/** At most this many take part in one attack. Never more than there are villagers to take. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Attack", meta = (ClampMin = "1", ClampMax = "8"))
	int32 MaxRaiders = 4;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Attack", meta = (ClampMin = "0"))
	int32 AttacksPerNight = 1;

	/**
	 * Time from the beginning of the night, or from the end of the last attack, to the next one. The place is chosen when this
	 * time starts.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Attack", meta = (ClampMin = "0", Units = "s"))
	float MinPreparation = 15.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Attack", meta = (ClampMin = "0", Units = "s"))
	float MaxPreparation = 60.f;

	/** So many villagers are always left alone, or the game could not go on. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Attack", meta = (ClampMin = "1"))
	int32 VillagersLeftAlone = 1;

	/** How far from the hole mutants look for villagers. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Attack", meta = (ClampMin = "100", Units = "cm"))
	float HuntRadius = 2000.f;

	/** After this time above the ground they go home, with or without a villager. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Attack", meta = (ClampMin = "1", Units = "s"))
	float MaxHuntTime = 30.f;
};

USTRUCT(BlueprintType)
struct FCropoutCaptiveSettings
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Captives")
	ECropoutCaptiveFate Fate = ECropoutCaptiveFate::BecomesMutant;

	/** Time in the nest until it happens. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Captives", meta = (ClampMin = "0", Units = "s"))
	float TimeInNest = 120.f;
};

/** A place that made noise. */
USTRUCT(BlueprintType)
struct FCropoutInterest
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	FVector Location = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	float Strength = 0.f;
};

/** A villager in the nest. */
USTRUCT(BlueprintType)
struct FCropoutCaptive
{
	GENERATED_BODY()

	/** As it was when it was taken, for a later rescue. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	FCropoutVillagerRecord Villager;

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	float SecondsLeft = 0.f;
};

/** Everything saved about the mutants themselves. An attack is not saved: after loading they are in the nest, with who they had taken. */
USTRUCT(BlueprintType)
struct FCropoutNestRecord
{
	GENERATED_BODY()

	/** Negative: not saved yet, the nest starts as in a new game. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	int32 Mutants = -1;

	/** Has heard the village once. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	bool bAwake = false;

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	TArray<FCropoutInterest> Interests;

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	TArray<FCropoutCaptive> Captives;

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = "Cropout|Mutants")
	int32 AttacksThisNight = 0;
};
