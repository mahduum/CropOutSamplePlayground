#pragma once

// All mutants together: what they hear, where they dig, when and where they attack, and what becomes of the villagers they
// take. A single mutant is an entity with its own StateTree, see CropoutMutantTasks.h. The tunnels belong to
// UCropoutUndergroundSubsystem, which also saves and loads the state kept here.
//
// One night: the night begins > a place is chosen (Preparing) > mutants are called (Running) > the last one is home (None).
// Between choosing and attacking there is time on purpose: a trap set at the right place needs it later.

#include "Mass/EntityHandle.h"
#include "MassSubsystemBase.h"
#include "Mutants/CropoutHearing.h"
#include "Mutants/CropoutRaidPlanner.h"
#include "CropoutMutantSubsystem.generated.h"

class UCropoutMutantData;
class UCropoutUndergroundSubsystem;
class UMassEntityConfigAsset;
enum class ECropoutDayPhase : uint8;
struct FCropoutMutantFragment;
struct FMassEntityManager;

UENUM(BlueprintType)
enum class ECropoutRaidState : uint8
{
	None,
	/** The place is chosen, nobody has left the nest. */
	Preparing,
	Running
};

UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutMutantSubsystem : public UMassTickableSubsystemBase
{
	GENERATED_BODY()

public:
	//~ Called by UCropoutUndergroundSubsystem.
	void LoadNest(const FCropoutNestRecord& Record);
	void SaveNest(FCropoutNestRecord& Record) const;

	/** Somebody works on something with this label. Can be called while Mass runs. */
	void ReportWork(const FVector& Location, FName Label);

	/** Several villagers walk here. Can be called while Mass runs. */
	void ReportGroup(const FVector& Location);

	/** It is time to look for groups again, and somebody would hear them. */
	bool WantsFootsteps() const;
	void NoteFootstepsDone();
	const FCropoutHearingSettings& GetHearingSettings() const;

	/** An attack at once, at any time of day. False if there are no villagers near the tunnels. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Mutants")
	bool StartAttack();

	/** Makes a noise. For tests. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Mutants")
	void MakeNoise(const FVector& Location, const FName Label) { ReportWork(Location, Label); }

	/** Lets this many seconds pass for the captives. For tests. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Mutants")
	void SkipCaptivity(const float Seconds) { UpdateCaptives(Seconds); }

	UFUNCTION(BlueprintPure, Category = "Cropout|Mutants")
	ECropoutRaidState GetRaidState() const { return RaidState; }

	UFUNCTION(BlueprintPure, Category = "Cropout|Mutants")
	bool IsAwake() const { return Hearing.IsAwake(); }

	UFUNCTION(BlueprintPure, Category = "Cropout|Mutants")
	int32 GetMutantCount() const { return Population; }

	UFUNCTION(BlueprintPure, Category = "Cropout|Mutants")
	int32 GetCaptiveCount() const { return Captives.Num(); }

	/** Where they come out, during and before an attack. */
	UFUNCTION(BlueprintPure, Category = "Cropout|Mutants")
	FVector GetHole() const { return Plan.Hole; }

	//~ For the StateTree tasks of a mutant.
	/** Points for the feet from the nest to the hole. Empty without an attack. */
	const TArray<FVector>& GetRouteOut() const { return Route; }
	TArray<FVector> GetRouteHome() const;
	/** The night is over. */
	bool MustRetreat() const { return bRetreat; }
	float GetMaxHuntTime() const;
	/** The nearest villager nobody else is after. Invalid if there is none. */
	FMassEntityHandle ChooseVictim(FMassEntityHandle Mutant, const FVector& From);
	/** It cannot be reached: nobody tries it again in this attack. */
	void GiveUpVictim(FMassEntityHandle Villager) { Unreachable.AddUnique(Villager); }
	bool GetVictimLocation(FMassEntityHandle Villager, FVector& OutLocation) const;
	bool FindGroundPath(const FVector& From, const FVector& To, TArray<FVector>& OutPoints) const;
	/** Takes the villager out of the village with the next tick and gives it to the mutant. */
	void RequestGrab(FMassEntityHandle Mutant, FMassEntityHandle Villager);
	void NoteHome(FCropoutMutantFragment& Mutant);

	/** All of them, also those in the nest. */
	const TArray<FMassEntityHandle>& GetMutants() const { return Mutants; }

	/** Who takes part in the attack. */
	const TArray<FMassEntityHandle>& GetRaiders() const { return Raiders; }

	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	struct FNoise
	{
		FVector Location;
		float Range = 0.f;
		ECropoutNoiseSource Source = ECropoutNoiseSource::Work;
	};
	struct FGrab
	{
		FMassEntityHandle Mutant;
		FMassEntityHandle Villager;
	};

	FMassEntityManager* GetEntityManager() const;
	void SpawnMissing();
	void Listen(float DeltaTime);
	void DecideWhereToDig();
	void UpdateNight(float DeltaTime);
	void UpdateCaptives(float DeltaTime);
	void CarryOutGrabs();
	/** Chooses the place. */
	bool Prepare();
	bool Launch();
	/** Mutants and villagers in reach of the plan. */
	int32 GetRaiderCount() const;
	TArray<FVector> GetVillagerLocations() const;

	UPROPERTY(Transient)
	TObjectPtr<const UCropoutMutantData> Data;

	UPROPERTY(Transient)
	TObjectPtr<UMassEntityConfigAsset> MutantConfig;

	UPROPERTY(Transient)
	TObjectPtr<UCropoutUndergroundSubsystem> Underground;

	bool bNestLoaded = false;

	/** Mutants there should be. Entities follow in SpawnMissing. */
	int32 Population = 0;
	TArray<FMassEntityHandle> Mutants;
	TArray<FCropoutCaptive> Captives;

	FCropoutHearing Hearing;
	TArray<FNoise> Noises;
	float TimeToDecision = 0.f;
	float TimeToFootsteps = 0.f;

	ECropoutRaidState RaidState = ECropoutRaidState::None;
	FCropoutRaidPlan Plan;
	TArray<FVector> Route;
	TArray<FMassEntityHandle> Raiders;
	/** Of the raiders, who is not home yet. */
	int32 RaidersOut = 0;
	TArray<FMassEntityHandle> Unreachable;
	TArray<FGrab> Grabs;
	float TimeToAttack = 0.f;
	int32 AttacksThisNight = 0;
	ECropoutDayPhase LastPhase;
	bool bRetreat = false;
};
