#pragma once

// Shows the player what the mutants perceive, and nothing else. Changes nothing in the game itself. Two parts:
//   - the picture (BeginPicture, EndPicture): echo material, mutants, perceived villagers. Works with any camera.
//   - watching (BeginWatching, EndWatching): during an attack the player also loses camera and input. The camera follows the
//     mutants, in the way chosen in Project Settings > Game > Cropout Mass.
// The debug view Cropout.MutantView uses the picture alone, at any time. While it is on, an attack does not take the camera.
//
// The End functions undo everything the Begin functions did, for every way it can end: the attack is over, the player
// controller is gone, or the world is closed.

#include "Components/SlateWrapperTypes.h"
#include "Mass/EntityHandle.h"
#include "Mutants/CropoutEchoMap.h"
#include "Mutants/CropoutSenses.h"
#include "Mutants/CropoutSonar.h"
#include "Mutants/CropoutTunnelField.h"
#include "Subsystems/WorldSubsystem.h"
#include "Tasks/Task.h"
#include "CropoutAttackViewSubsystem.generated.h"

class ACropoutAttackStage;
class APlayerController;
class UCropoutMutantData;
class UCropoutMutantSubsystem;
class UMaterialInstanceDynamic;
class UNiagaraSystem;
class UTexture2D;
class UUserWidget;
class UVolumeTexture;
enum class ECropoutAttackCamera : uint8;
enum class ECropoutSonarLook : uint8;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FCropoutAttackViewChanged, bool, bWatching);

UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutAttackViewSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	/** The player loses or gets back the camera. */
	UPROPERTY(BlueprintAssignable, Category = "Cropout|Mutants")
	FCropoutAttackViewChanged OnWatchingChanged;

	UFUNCTION(BlueprintPure, Category = "Cropout|Mutants")
	bool IsWatching() const { return bWatching; }

	/** Another look of the villagers, until the game ends. The default is in the data asset. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Mutants")
	void SetVillagerSense(ECropoutVillagerSense Sense);

	/** For debugging: everything all mutants perceive now, seen through the player's own camera. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Mutants")
	void SetMutantView(bool bEnable) { bMutantView = bEnable; }

	UFUNCTION(BlueprintPure, Category = "Cropout|Mutants")
	bool IsMutantView() const { return bMutantView; }

	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	/** The debug view can be switched in a paused game. */
	virtual bool IsTickableWhenPaused() const override { return true; }

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	void BeginPicture();
	void BeginWatching();
	//~ Safe to call at any time and more than once.
	void EndPicture();
	void EndWatching();
	void SetInputBlocked(bool bBlock);
	void ApplyMaterial();
	void UpdateFigures();
	void UpdateParticles();
	/** Keeps the distance field around the tunnels the mutants perceive. Built on another thread, which gets only copies. */
	void UpdateTunnelField();
	/** The cameras have moved: the particles are drawn from the same place as the rest of this frame. */
	void OnActorsTicked(UWorld* World, ELevelTick TickType, float DeltaTime);
	/** Hands the senses to the material. W of a heart is its rhythm. */
	void SendSenses(TConstArrayView<FCropoutSonarSource> Sources, TConstArrayView<FVector4> Hearts);
	/** Hands the rings of the sonar to its particles. */
	void SendRings();
	FCropoutSonarSettings GetSonarSettings() const;
	void UpdateCamera(float DeltaTime);
	/** Next shot. Prefers Wanted, then somebody else than now. */
	void Cut(FMassEntityHandle Wanted = FMassEntityHandle());
	/** Villagers are drawn by copies on the stage, the real ones would write into the same buffers. */
	void HideFromPlayer();

	UPROPERTY(Transient)
	TObjectPtr<const UCropoutMutantData> Data;

	UPROPERTY(Transient)
	TObjectPtr<UCropoutMutantSubsystem> Mutants;

	UPROPERTY(Transient)
	TObjectPtr<ACropoutAttackStage> Stage;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> Echo;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInterface>> MutantMaterials;

	/** Loaded with the map, so that the first attack does not wait for them. */
	UPROPERTY(Transient)
	TMap<ECropoutVillagerSense, TObjectPtr<UMaterialInterface>> EchoMaterials;

	/** Mutants, hearts and tunnels for the material, written every frame. */
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> SenseTexture;

	FCropoutEchoMap EchoMap;

	/** The rings of the sonar for its particles, written every frame. */
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> RingTexture;

	FCropoutSonar Sonar;

	UPROPERTY(Transient)
	TObjectPtr<UNiagaraSystem> SonarSystem;

	UPROPERTY(Transient)
	TObjectPtr<UNiagaraSystem> HeartbeatSystem;

	UPROPERTY(Transient)
	TObjectPtr<UVolumeTexture> TunnelFieldTexture;

	ECropoutSonarLook SonarLook{};
	FDelegateHandle ActorsTickedHandle;

	//~ The distance field in the making. The task keeps its own reference.
	TSharedPtr<FCropoutTunnelField> NewField;
	UE::Tasks::FTask FieldTask;
	FBox FieldBox = FBox(ForceInit);
	int32 FieldVersion = 0;

	ECropoutVillagerSense Sense = ECropoutVillagerSense::Combined;
	bool bWatching = false;
	bool bPicture = false;
	bool bMutantView = false;

	//~ To give back at the end.
	TWeakObjectPtr<APlayerController> Player;
	TWeakObjectPtr<AActor> OldViewTarget;
	TWeakObjectPtr<APawn> BlockedPawn;
	TArray<TPair<TWeakObjectPtr<UUserWidget>, ESlateVisibility>> HiddenWidgets;
	TArray<TWeakObjectPtr<AActor>> HiddenActors;
	bool bOldShowCursor = false;
	bool bInputBlocked = false;
	bool bOldDisableOcclusionQueries = false;

	//~ The shot.
	ECropoutAttackCamera CameraKind{};
	FMassEntityHandle Filmed;
	float ShotTimeLeft = 0.f;
	float Azimuth = 0.f;
	float Elevation = 0.f;
	float Distance = 0.f;
	float DriftDirection = 1.f;
	/** Who carries somebody already: a new one is worth a cut. */
	TSet<FMassEntityHandle> Carrying;
};
