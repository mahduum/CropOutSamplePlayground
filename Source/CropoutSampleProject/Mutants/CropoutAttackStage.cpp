#include "Mutants/CropoutAttackStage.h"
#include "Camera/CameraComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PostProcessComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/StaticMesh.h"
#include "Engine/TextureRenderTarget2D.h"
#include "GameFramework/PlayerController.h"
#include "Mass/CropoutInstancedAnimation.h"
#include "NiagaraComponent.h"
#include "NiagaraSystem.h"
#include "SceneView.h"
#include "UnrealClient.h"

namespace
{
	/** Above the post process volumes of the map. */
	constexpr float PicturePriority = 1000.f;

	/** Particles are everywhere on the island: never sorted out because of their place. */
	constexpr double ParticleReach = 100000.0;

	constexpr int32 NumCustomData = sizeof(FCropoutVillagerInstanceData) / sizeof(float);
}

namespace
{
	/** Glowing dots on black need nothing of this. */
	void KeepOnlyParticles(FEngineShowFlags& Flags)
	{
		Flags.SetAtmosphere(false);
		Flags.SetFog(false);
		Flags.SetVolumetricFog(false);
		Flags.SetCloud(false);
		Flags.SetSkyLighting(false);
		Flags.SetDynamicShadows(false);
		Flags.SetGlobalIllumination(false);
		Flags.SetLumenGlobalIllumination(false);
		Flags.SetLumenReflections(false);
		Flags.SetScreenSpaceReflections(false);
		Flags.SetAmbientOcclusion(false);
		Flags.SetDistanceFieldAO(false);
		Flags.SetDecals(false);
		Flags.SetMotionBlur(false);
		Flags.SetBloom(false);
		Flags.SetEyeAdaptation(false);
		Flags.SetTemporalAA(false);
		Flags.SetAntiAliasing(false);
	}

	UNiagaraComponent* CreateParticles(AActor& Owner, const FName Name)
	{
		UNiagaraComponent* Component = Owner.CreateDefaultSubobject<UNiagaraComponent>(Name);
		Component->SetupAttachment(Owner.GetRootComponent());
		Component->SetAutoActivate(false);
		Component->bVisibleInSceneCaptureOnly = true;
		return Component;
	}
}

ACropoutAttackStage::ACropoutAttackStage()
{
	PrimaryActorTick.bCanEverTick = false;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Camera"));
	Camera->SetupAttachment(RootComponent);
	Camera->bConstrainAspectRatio = false;
	Picture = CreateDefaultSubobject<UPostProcessComponent>(TEXT("Picture"));
	Picture->SetupAttachment(RootComponent);
	Picture->bUnbound = true;
	Picture->Priority = PicturePriority;
	Sonar = CreateParticles(*this, TEXT("Sonar"));
	Heartbeat = CreateParticles(*this, TEXT("Heartbeat"));
	ParticleCapture = CreateDefaultSubobject<USceneCaptureComponent2D>(TEXT("ParticleCapture"));
	ParticleCapture->SetupAttachment(RootComponent);
	ParticleCapture->bCaptureEveryFrame = false;
	ParticleCapture->bCaptureOnMovement = false;
	ParticleCapture->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
	ParticleCapture->CaptureSource = ESceneCaptureSource::SCS_SceneColorHDR;
	KeepOnlyParticles(ParticleCapture->ShowFlags);
	// The echo material draws a new picture over this one. While it is not ready (shaders still compiling), the player must see
	// nothing instead of the place.
	// Not with Scene Color Tint: the exposure takes that into account.
	Camera->PostProcessSettings.bOverride_ColorGain = true;
	Camera->PostProcessSettings.ColorGain = FVector4(0.0, 0.0, 0.0, 0.0);
	Camera->PostProcessSettings.bOverride_BloomIntensity = true;
	Camera->PostProcessSettings.BloomIntensity = 0.f;
	// The echo material reads only depth, normals and base color. Lumen would cost most of the frame and never be seen.
	Camera->PostProcessSettings.bOverride_DynamicGlobalIlluminationMethod = true;
	Camera->PostProcessSettings.DynamicGlobalIlluminationMethod = EDynamicGlobalIlluminationMethod::None;
	Camera->PostProcessSettings.bOverride_ReflectionMethod = true;
	Camera->PostProcessSettings.ReflectionMethod = EReflectionMethod::None;
}

void ACropoutAttackStage::SetParticles(UNiagaraSystem* SonarSystem, UNiagaraSystem* HeartbeatSystem, const float Resolution)
{
	ParticleResolution = Resolution;
	for (const TPair<UNiagaraComponent*, UNiagaraSystem*>& Pair : {TPair<UNiagaraComponent*, UNiagaraSystem*>(Sonar, SonarSystem), TPair<UNiagaraComponent*, UNiagaraSystem*>(Heartbeat, HeartbeatSystem)})
	{
		if (Pair.Key->GetAsset() == Pair.Value)
		{
			continue;
		}
		Pair.Key->DeactivateImmediate();
		Pair.Key->SetAsset(Pair.Value);
		if (Pair.Value)
		{
			Pair.Key->SetSystemFixedBounds(FBox::BuildAABB(FVector::ZeroVector, FVector(ParticleReach)));
			Pair.Key->Activate(/*bReset*/ true);
		}
	}
	if (!SonarSystem && !HeartbeatSystem)
	{
		ParticleCapture->TextureTarget = nullptr;
		ParticlePicture = nullptr;
	}
	else if (!ParticlePicture)
	{
		// The size follows with the first capture.
		ParticlePicture = NewObject<UTextureRenderTarget2D>(this);
		ParticlePicture->ClearColor = FLinearColor::Black;
		ParticlePicture->InitCustomFormat(64, 64, PF_FloatRGBA, /*bInForceLinearGamma*/ true);
		ParticlePicture->UpdateResourceImmediate(/*bClearRenderTarget*/ true);
		ParticleCapture->TextureTarget = ParticlePicture;
	}
}

void ACropoutAttackStage::CaptureParticles(const APlayerController& Player)
{
	const ULocalPlayer* LocalPlayer = Player.GetLocalPlayer();
	FViewport* Viewport = LocalPlayer && LocalPlayer->ViewportClient ? LocalPlayer->ViewportClient->Viewport : nullptr;
	FSceneViewProjectionData Projection;
	if (!ParticlePicture || !Viewport || !LocalPlayer->GetProjectionData(Viewport, Projection))
	{
		return;
	}
	const FIntPoint Screen = Projection.GetConstrainedViewRect().Size();
	const FIntPoint Size(FMath::Max(FMath::RoundToInt32(Screen.X * ParticleResolution), 1), FMath::Max(FMath::RoundToInt32(Screen.Y * ParticleResolution), 1));
	if (ParticlePicture->SizeX != Size.X || ParticlePicture->SizeY != Size.Y)
	{
		ParticlePicture->ResizeTarget(Size.X, Size.Y);
	}
	FVector Location;
	FRotator Rotation;
	Player.GetPlayerViewPoint(Location, Rotation);
	ParticleCapture->SetWorldLocationAndRotation(Projection.ViewOrigin, Rotation);
	ParticleCapture->bUseCustomProjectionMatrix = true;
	ParticleCapture->CustomProjectionMatrix = Projection.ProjectionMatrix;
	// The villagers too: not to be seen, but the heartbeat reads their outline from the custom stencil.
	ParticleCapture->ShowOnlyComponents.Reset();
	ParticleCapture->ShowOnlyComponents.Add(Sonar);
	ParticleCapture->ShowOnlyComponents.Add(Heartbeat);
	for (const TPair<TPair<ECropoutSenseLayer, TObjectKey<UStaticMesh>>, FBatch>& Pair : Batches)
	{
		if (Pair.Key.Key == ECropoutSenseLayer::Villager && Pair.Value.Component.IsValid())
		{
			ParticleCapture->ShowOnlyComponents.Add(Pair.Value.Component);
		}
	}
	ParticleCapture->CaptureSceneDeferred();
}

void ACropoutAttackStage::SetPicture(UMaterialInterface* Material)
{
	Picture->Settings.WeightedBlendables.Array.Reset();
	if (Material)
	{
		Picture->Settings.WeightedBlendables.Array.Add(FWeightedBlendable(1.f, Material));
	}
}

void ACropoutAttackStage::AddFigure(const ECropoutSenseLayer Layer, UStaticMesh* Mesh, const FTransform& Transform,
	const FCropoutVillagerInstanceData& Data, const TConstArrayView<UMaterialInterface*> Materials)
{
	if (!Mesh)
	{
		return;
	}
	FBatch& Batch = Batches.FindOrAdd({Layer, Mesh});
	if (!Batch.Component.IsValid())
	{
		UInstancedStaticMeshComponent* Component = NewObject<UInstancedStaticMeshComponent>(this);
		Component->SetStaticMesh(Mesh);
		Component->SetMobility(EComponentMobility::Movable);
		Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Component->SetGenerateOverlapEvents(false);
		Component->SetCanEverAffectNavigation(false);
		Component->SetCastShadow(false);
		Component->bAffectDistanceFieldLighting = false;
		Component->bAffectDynamicIndirectLighting = false;
		Component->bVisibleInRayTracing = false;
		Component->bReceivesDecals = false;
		if (Layer != ECropoutSenseLayer::Mutant)
		{
			Component->bRenderInMainPass = false;
			Component->bRenderInDepthPass = false;
		}
		for (int32 Slot = 0; Slot < Materials.Num(); ++Slot)
		{
			if (Materials[Slot])
			{
				Component->SetMaterial(Slot, Materials[Slot]);
			}
		}
		Component->SetNumCustomDataFloats(NumCustomData);
		CropoutSenses::Mark(*Component, Layer);
		Component->SetRenderCustomDepth(true);
		Component->SetupAttachment(RootComponent);
		Component->RegisterComponent();
		Batch.Component = Component;
	}
	Batch.Transforms.Add(Transform);
	Batch.CustomData.Append(reinterpret_cast<const float*>(&Data), NumCustomData);
}

void ACropoutAttackStage::ShowFigures()
{
	for (TPair<TPair<ECropoutSenseLayer, TObjectKey<UStaticMesh>>, FBatch>& Pair : Batches)
	{
		FBatch& Batch = Pair.Value;
		if (UInstancedStaticMeshComponent* Component = Batch.Component.Get())
		{
			if (Component->GetInstanceCount() == Batch.Transforms.Num())
			{
				if (!Batch.Transforms.IsEmpty())
				{
					Component->BatchUpdateInstancesTransforms(0, Batch.Transforms, /*bWorldSpace*/ true, /*bMarkRenderStateDirty*/ false, /*bTeleport*/ true);
				}
			}
			else
			{
				Component->ClearInstances();
				Component->AddInstances(Batch.Transforms, /*bShouldReturnIndices*/ false, /*bWorldSpace*/ true);
			}
			for (int32 Index = 0; Index < Batch.Transforms.Num(); ++Index)
			{
				Component->SetCustomData(Index, MakeArrayView(&Batch.CustomData[Index * NumCustomData], NumCustomData), /*bMarkRenderStateDirty*/ false);
			}
			Component->MarkRenderStateDirty();
		}
		Batch.Transforms.Reset();
		Batch.CustomData.Reset();
	}
}
