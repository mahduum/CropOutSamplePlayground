#pragma once

#include "GameFramework/Actor.h"
#include "Mutants/CropoutSenses.h"
#include "CropoutAttackStage.generated.h"

class UCameraComponent;
class UInstancedStaticMeshComponent;
class UNiagaraComponent;
class UNiagaraSystem;
class UPostProcessComponent;
class USceneCaptureComponent2D;
class UStaticMesh;
class UTextureRenderTarget2D;
struct FCropoutVillagerInstanceData;
struct FMinimalViewInfo;

/**
 * Exists only while the player sees what the mutants perceive: the echo picture, the mutants, and copies of the villagers they
 * perceive. The real villagers are hidden from the player meanwhile, see UCropoutAttackViewSubsystem. The camera is used
 * during an attack only.
 */
UCLASS(NotBlueprintable, Transient)
class CROPOUTSAMPLEPROJECT_API ACropoutAttackStage : public AActor
{
	GENERATED_BODY()

public:
	ACropoutAttackStage();

	UCameraComponent& GetCamera() const { return *Camera; }

	/** The echo material, for every camera the player looks through. Null for none. */
	void SetPicture(UMaterialInterface* Material);

	/**
	 * Particles are drawn into a picture of their own, which the echo material adds. Drawn with the rest they would lie under
	 * the echo picture, and letting them through would let every other effect through that could tell where this is.
	 * Null for a system that is not wanted.
	 */
	void SetParticles(UNiagaraSystem* Sonar, UNiagaraSystem* Heartbeat, float Resolution);
	UNiagaraComponent* GetSonar() const { return Sonar; }
	UNiagaraComponent* GetHeartbeat() const { return Heartbeat; }
	/** Null if there are no particles. */
	UTextureRenderTarget2D* GetParticlePicture() const { return ParticlePicture; }
	/** After the cameras have moved: draws the particles as this player sees them. */
	void CaptureParticles(const APlayerController& Player);

	/** Mutants are part of the picture, villagers only of their layer. Materials replace those of the mesh, null keeps one. */
	void AddFigure(ECropoutSenseLayer Layer, UStaticMesh* Mesh, const FTransform& Transform, const FCropoutVillagerInstanceData& Data,
		TConstArrayView<UMaterialInterface*> Materials = {});

	/** Everything added since the last call replaces what was shown before. */
	void ShowFigures();

private:
	struct FBatch
	{
		TWeakObjectPtr<UInstancedStaticMeshComponent> Component;
		TArray<FTransform> Transforms;
		TArray<float> CustomData;
	};

	UPROPERTY(VisibleAnywhere, Category = "Attack")
	TObjectPtr<UCameraComponent> Camera;

	UPROPERTY(VisibleAnywhere, Category = "Attack")
	TObjectPtr<UPostProcessComponent> Picture;

	UPROPERTY(VisibleAnywhere, Category = "Attack")
	TObjectPtr<USceneCaptureComponent2D> ParticleCapture;

	UPROPERTY(VisibleAnywhere, Category = "Attack")
	TObjectPtr<UNiagaraComponent> Sonar;

	UPROPERTY(VisibleAnywhere, Category = "Attack")
	TObjectPtr<UNiagaraComponent> Heartbeat;

	UPROPERTY(Transient)
	TObjectPtr<UTextureRenderTarget2D> ParticlePicture;

	float ParticleResolution = 1.f;

	/** One component per mesh and layer. */
	TMap<TPair<ECropoutSenseLayer, TObjectKey<UStaticMesh>>, FBatch> Batches;
};
