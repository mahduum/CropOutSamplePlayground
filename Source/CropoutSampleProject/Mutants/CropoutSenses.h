#pragma once

// What the player sees during an attack: only what the mutants perceive. Layers of the custom stencil, and the settings.

#include "CoreMinimal.h"
#include "Mutants/CropoutMutantTypes.h"
#include "CropoutSenses.generated.h"

class UMaterialInterface;
class UNiagaraSystem;
class UPrimitiveComponent;

/**
 * Layers in the custom stencil buffer, one bit each, so that a pixel can belong to several. The lower bits belong to the outlines
 * of the normal picture (PP_Highlight). The echo material reads the same values.
 */
enum class ECropoutSenseLayer : uint8
{
	Tunnel,
	Mutant,
	Villager
};

namespace CropoutSenses
{
	/** Component is drawn into its layer, also where something else marked is in front of it. Does not switch custom depth on. */
	CROPOUTSAMPLEPROJECT_API void Mark(UPrimitiveComponent& Component, ECropoutSenseLayer Layer);

	/** Bit of a layer in the stencil value. */
	CROPOUTSAMPLEPROJECT_API int32 GetStencilValue(ECropoutSenseLayer Layer);
}

/** The camera and the picture during an attack. Colors and rings are set in the echo materials. */
USTRUCT(BlueprintType)
struct FCropoutAttackViewSettings
{
	GENERATED_BODY()

	/** How villagers look to a mutant. Picks one of the Echo Materials. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Senses")
	ECropoutVillagerSense VillagerSense = ECropoutVillagerSense::Combined;

	/** Post process materials, one per look. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Senses")
	TMap<ECropoutVillagerSense, TSoftObjectPtr<UMaterialInterface>> EchoMaterials;

	/** Above the ground the echo reaches this part of the Base Radius of the hearing. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Senses", meta = (ClampMin = "0", ClampMax = "1"))
	float SurfaceFactor = 0.2f;

	/** At most so many villagers are shown at a time, the nearest ones. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Senses", meta = (ClampMin = "1", ClampMax = "200"))
	int32 MaxPerceivedVillagers = 40;

	/** The same for the debug view Cropout.MutantView, which can show the whole island. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Senses", meta = (ClampMin = "1", ClampMax = "2000"))
	int32 MaxVillagersInMutantView = 500;

	/** Closer to the cinematic camera a villager is not shown, it would fill the picture. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Senses", meta = (ClampMin = "0", Units = "cm"))
	float MinCameraDistance = 350.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Senses", meta = (Units = "cm"))
	float HeartHeight = 105.f;

	/** A mutant sends a burst of sonar every so many seconds. It gets weaker until the Base Radius of the hearing. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Sonar", meta = (ClampMin = "0.1", Units = "s"))
	float PulseInterval = 0.5f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Sonar", meta = (ClampMin = "100", Units = "cm/s"))
	float PulseSpeed = 800.f;

	/** Used if Mutant Sonar in Project Settings > Game > Cropout Mass is Particles. Colors and sizes are in its user parameters. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Sonar")
	TSoftObjectPtr<UNiagaraSystem> SonarParticles;

	/** The same for Particles On Mesh. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Sonar")
	TSoftObjectPtr<UNiagaraSystem> SonarParticlesOnMesh;

	/** The same for Trail. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Sonar|Trail")
	TSoftObjectPtr<UNiagaraSystem> SonarTrail;

	/** A mutant sends a leading ring every so many seconds. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Sonar|Trail", meta = (ClampMin = "0.1", Units = "s"))
	float TrailInterval = 1.f;

	/** Speed of the leading ring. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Sonar|Trail", meta = (ClampMin = "100", Units = "cm/s"))
	float TrailSpeed = 600.f;

	/** The leading ring leaves an after-image where it is every so many seconds. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Sonar|Trail", meta = (ClampMin = "0.02", Units = "s"))
	float AfterImageInterval = 0.1f;

	/** An after-image fades away in this time. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Sonar|Trail", meta = (ClampMin = "0.05", ClampMax = "1", Units = "s"))
	float AfterImageLifetime = 0.8f;

	/** Rings that grow from the heart of a villager to its outline. Not for the look Heat. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Senses")
	TSoftObjectPtr<UNiagaraSystem> Heartbeat;

	/** Resolution of the picture the particles are drawn into, as part of the screen. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Senses", meta = (ClampMin = "0.25", ClampMax = "1"))
	float ParticleResolution = 0.5f;

	/** Replaces the materials of the villager's body, slot by slot. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Mutant")
	TArray<TSoftObjectPtr<UMaterialInterface>> MutantMaterials;

	/** A villager on the shoulder, relative to the feet of the mutant. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Mutant")
	FTransform Carried = FTransform(FRotator(-90.0, 0.0, 0.0), FVector(-70.0, 0.0, 150.0));

	/** Walking speed the walk animation was made for, to play it faster for mutants. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Mutant", meta = (ClampMin = "1", Units = "cm/s"))
	float WalkAnimationSpeed = 300.f;

	/**
	 * Distance from the player camera to the mutant it shows. Pitch and field of view stay as the player had them. Short, or the
	 * surroundings tell where it is. Which camera is used: Project Settings > Game > Cropout Mass.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Player Camera", meta = (ClampMin = "500", Units = "cm"))
	float PlayerCameraDistance = 3000.f;

	/** Time until another mutant is shown. Both cameras. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Camera", meta = (ClampMin = "0.5", Units = "s"))
	float MinShotTime = 3.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Camera", meta = (ClampMin = "0.5", Units = "s"))
	float MaxShotTime = 5.5f;

	/** Close shots: more of the surroundings would tell the player where it is. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Camera", meta = (ClampMin = "100", Units = "cm"))
	float MinDistance = 500.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Camera", meta = (ClampMin = "100", Units = "cm"))
	float MaxDistance = 900.f;

	/** Angle of the camera above the mutant, in a tunnel. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Camera", meta = (Units = "deg"))
	FFloatRange TunnelElevation = FFloatRange(0.f, 20.f);

	/** The same above the ground. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Camera", meta = (Units = "deg"))
	FFloatRange SurfaceElevation = FFloatRange(8.f, 28.f);

	/** The camera moves slowly around the mutant, in degrees per second. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Camera")
	float Drift = 4.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Camera", meta = (ClampMin = "10", ClampMax = "120", Units = "deg"))
	float FieldOfView = 60.f;

	/** The camera looks at this height above the feet. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Camera", meta = (Units = "cm"))
	float LookHeight = 90.f;
};
