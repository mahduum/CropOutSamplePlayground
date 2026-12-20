#pragma once

// The door between the normal game (Blueprints, player, save game) and the entities. Blueprints cannot handle entities and
// fragments conveniently, so they call this class: BP_GM spawns and loads villagers, the avatar passes on the player's
// orders, BP_GI asks for the records to save.
//
// A world subsystem is created by the engine once per world, needs no placement and is found with
// UWorld::GetSubsystem. It replaces "get all actors of class BP_Villager": with entities there are no actors to collect.

#include "Mass/EntityHandle.h"
#include "MassSubsystemBase.h"
#include "CropoutVillagerSubsystem.generated.h"

class ACropoutVillagerAvatar;
class UDataTable;
class UMassEntityConfigAsset;
struct FCropoutVillagerFragment;
struct FMassEntityManager;

/**
 * What is saved about a villager. Entity handles are only valid while the game runs, so a save contains the few values
 * needed to spawn an equal villager again.
 */
USTRUCT(BlueprintType)
struct FCropoutVillagerRecord
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadWrite, EditAnywhere, Category = "Cropout|Villager")
	FVector Location = FVector::ZeroVector;

	UPROPERTY(BlueprintReadWrite, EditAnywhere, Category = "Cropout|Villager")
	FName Job;
};

/**
 * Blueprint access to the villager entities.
 *
 * The base class matters. Mass has to know for every subsystem that tasks or processors depend on whether it may be used
 * from other threads. UMassTickableSubsystemBase registers that information when it is initialized (default: game thread
 * only). With a plain UTickableWorldSubsystem the engine reports "Failed to find type information".
 */
UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutVillagerSubsystem : public UMassTickableSubsystemBase
{
	GENERATED_BODY()

public:
	/**
	 * Spawns a villager on the NavMesh near Location. Job None uses the default of the entity config.
	 * While Mass is processing (e.g. a villager finishes a house) the spawn happens on the next tick.
	 */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Villager")
	void SpawnVillager(FVector Location, FName Job);

	/** Sends a villager to an actor. It takes the job named by the actor's first tag, if that is a job. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Villager")
	void CommandVillager(ACropoutVillagerAvatar* Avatar, AActor* Target);

	/** Location and job of every villager, for saving. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Villager")
	TArray<FCropoutVillagerRecord> GetVillagerRecords() const;

	UFUNCTION(BlueprintPure, Category = "Cropout|Villager")
	int32 GetVillagerCount() const;

	/** Where the player points. Villagers near it are shown as avatars, so that they can be selected at any distance. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Villager")
	void SetCursorLocation(FVector Location) { CursorLocation = Location; }

	const TOptional<FVector>& GetCursorLocation() const { return CursorLocation; }

	/**
	 * The villager the player is giving an order to, null for none. It keeps its avatar until the order is given: avatars are
	 * pooled, so the player's reference could otherwise end up on another villager while the cursor moves to the target.
	 */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Villager")
	void SetSelectedVillager(AActor* Avatar);

	FMassEntityHandle GetSelectedVillager() const { return SelectedVillager; }

	bool IsValidJob(FName Job) const;

	/** Changes the job data only: a new job drops the carried load and the old targets. */
	static void ApplyJob(FCropoutVillagerFragment& Villager, FName Job);

	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	FMassEntityManager* GetEntityManager() const;
	void SpawnNow(const FCropoutVillagerRecord& Record);

	/** Makes the villager's StateTree select again from the root. */
	void NotifyJobChanged(FMassEntityHandle Entity) const;

	TOptional<FVector> CursorLocation;
	FMassEntityHandle SelectedVillager;

	UPROPERTY(Transient)
	TObjectPtr<UMassEntityConfigAsset> VillagerConfig;

	UPROPERTY(Transient)
	TObjectPtr<UDataTable> JobTable;

	//~ A handle is an index plus a serial number. If the entity is destroyed and its index is used again, the serial number
	//~ differs, so an old handle is recognized as invalid (IsEntityActive) and never reaches a wrong villager.
	TArray<FMassEntityHandle> Villagers;
	//~ Villagers requested at a moment when entities must not be created. Spawned by the next Tick.
	TArray<FCropoutVillagerRecord> PendingSpawns;
};
