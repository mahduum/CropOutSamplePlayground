#include "Mutants/CropoutAttackViewSubsystem.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetBlueprintLibrary.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/VolumeTexture.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Mass/CropoutInstancedAnimation.h"
#include "Mass/CropoutMassSettings.h"
#include "Mass/CropoutMassTypes.h"
#include "Mass/CropoutSelectionSubsystem.h"
#include "Mass/CropoutVillagerAvatar.h"
#include "Mass/CropoutVillagerSubsystem.h"
#include "Mass/EntityFragments.h"
#include "MassEntityManager.h"
#include "MassEntitySubsystem.h"
#include "MassEntityView.h"
#include "MassNavigationFragments.h"
#include "MassRepresentationFragments.h"
#include "MassRepresentationSubsystem.h"
#include "MassVisualizer.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Mutants/CropoutAttackStage.h"
#include "Mutants/CropoutMutantData.h"
#include "Mutants/CropoutMutantEntity.h"
#include "Mutants/CropoutMutantSubsystem.h"
#include "Mutants/CropoutUndergroundSubsystem.h"
#include "NiagaraComponent.h"
#include "NiagaraFunctionLibrary.h"
#include "NiagaraSystem.h"
#include "TextureResource.h"

namespace
{
	//~ Parameters of the echo material.
	const FName TunnelRangeName = TEXT("TunnelRange");
	const FName SurfaceRangeName = TEXT("SurfaceRange");
	const FName SenseTextureName = TEXT("SenseTexture");
	const FName PulseIntervalName = TEXT("PulseInterval");
	const FName PulseSpeedName = TEXT("PulseSpeed");
	const FName TunnelRingsName = TEXT("TunnelRings");
	const FName SenseParticlesName = TEXT("SenseParticles");
	const FName BeatsPerMinuteName = TEXT("BeatsPerMinute");

	/** User parameters of the particle systems. */
	namespace ParticleNames
	{
		const FName Time = TEXT("User.Time");
		const FName AfterImageLifetime = TEXT("User.AfterImageLifetime");
		const FName Range = TEXT("User.Range");
		const FName BeatsPerMinute = TEXT("User.BeatsPerMinute");
		const FName FieldOrigin = TEXT("User.FieldOrigin");
		const FName FieldSize = TEXT("User.FieldSize");
		const FString SenseTexture = TEXT("User.SenseTexture");
		const FString RingTexture = TEXT("User.RingTexture");
		const FString TunnelField = TEXT("User.TunnelField");
	}

	/** The distance field is larger than needed by this much, so that it is not made anew for every step of a mutant. */
	constexpr double FieldMargin = 800.0;

	/** The texture that carries the senses to the echo material. The material has the same numbers. */
	namespace SenseLayout
	{
		constexpr int32 Width = 64;
		/** Location, moment in the rhythm of its rings. */
		constexpr int32 Mutants = 0;
		/** 4 texels: from the nest to every mutant. */
		constexpr int32 NestDistance = 56;
		/** Location, radius. */
		constexpr int32 Nest = 60;
		/** Number of mutants, hearts and segments, radius of the tunnels. */
		constexpr int32 Counts = 61;
		/** Location, moment in the rhythm of the heart. */
		constexpr int32 Hearts = Width;
		constexpr int32 Segments = 2 * Width;
		/** From, To, both normals, 4 texels with the distances at From and 4 at To. */
		constexpr int32 TexelsPerSegment = 12;
		constexpr int32 DistanceTexels = CropoutEcho::MaxMutants / 4;
		constexpr int32 Height = 2 + CropoutEcho::MaxSegments * TexelsPerSegment / Width;
		static_assert(CropoutEcho::MaxMutants <= NestDistance && CropoutEcho::MaxHearts <= Width && 4 + 2 * DistanceTexels == TexelsPerSegment);
	}

	/** The texture that carries the rings of the sonar to its particles. They have the same numbers (Saved/Analysis/NiagaraLab/rings.hlsl). */
	namespace RingLayout
	{
		constexpr int32 Width = 128;
		constexpr int32 Height = 32;
		/** Center and way, direction and age. A way of 0: no ring. */
		constexpr int32 TexelsPerRing = 2;
		constexpr int32 MaxRings = Width * Height / TexelsPerRing;
		/** A ring that has just started is not the same as none. */
		constexpr float MinWay = 0.01f;
	}

	/** Every mutant starts its rings at another moment: several in one place give more rings, not brighter ones. */
	constexpr float RingOffset = 0.618034f;

	constexpr int32 CompassPoints = 4;

	FVector4f ToTexel(const FVector& Location, const float Value = 0.f)
	{
		return FVector4f(FVector3f(Location), Value);
	}

	UTexture2D* MakeDataTexture(const int32 Width, const int32 Height)
	{
		UTexture2D* Texture = UTexture2D::CreateTransient(Width, Height, PF_A32B32G32R32F);
		Texture->SRGB = false;
		Texture->Filter = TF_Nearest;
		Texture->NeverStream = true;
		Texture->UpdateResource();
		return Texture;
	}

	void UploadTexels(UTexture2D& Texture, TArray<FVector4f>&& Texels)
	{
		/** Belongs to the render thread from the update on. */
		struct FUpload
		{
			FUpdateTextureRegion2D Region;
			TArray<FVector4f> Texels;
		};
		FUpload* Upload = new FUpload{FUpdateTextureRegion2D(0, 0, 0, 0, Texture.GetSizeX(), Texture.GetSizeY()), MoveTemp(Texels)};
		Texture.UpdateTextureRegions(0, 1, &Upload->Region, Texture.GetSizeX() * sizeof(FVector4f), sizeof(FVector4f),
			reinterpret_cast<uint8*>(Upload->Texels.GetData()), [Upload](uint8*, const FUpdateTextureRegion2D*) { delete Upload; });
	}

	const FMassEntityManager* GetEntities(const UWorld* World)
	{
		const UMassEntitySubsystem* EntitySubsystem = UWorld::GetSubsystem<UMassEntitySubsystem>(World);
		return EntitySubsystem ? &EntitySubsystem->GetEntityManager() : nullptr;
	}

	/** What all villagers look like. */
	struct FBody
	{
		const FCropoutInstancedLooks* Looks = nullptr;
		UStaticMesh* Mesh = nullptr;
		/** From the feet of the entity to the mesh. */
		FTransform Local;
	};

	bool FindBody(const UWorld& World, const FMassEntityManager& Entities, FBody& OutBody)
	{
		const UCropoutVillagerSubsystem* Villagers = World.GetSubsystem<UCropoutVillagerSubsystem>();
		UMassRepresentationSubsystem* Representation = World.GetSubsystem<UMassRepresentationSubsystem>();
		const FMassEntityHandle Villager = Villagers ? Villagers->GetAnyVillager() : FMassEntityHandle();
		if (!Representation || !Villager.IsSet() || !Entities.IsEntityActive(Villager))
		{
			return false;
		}
		const FMassEntityView View(Entities, Villager);
		OutBody.Looks = View.GetConstSharedFragmentDataPtr<FCropoutInstancedLooks>();
		const FMassRepresentationFragment* Shown = View.GetFragmentDataPtr<FMassRepresentationFragment>();
		if (!OutBody.Looks || !Shown || !Shown->StaticMeshDescHandle.IsValid())
		{
			return false;
		}
		const FMassInstancedStaticMeshInfoArrayView Infos = Representation->GetMutableInstancedStaticMeshInfos();
		const int32 Index = Shown->StaticMeshDescHandle.ToIndex();
		if (!Infos.IsValidIndex(Index) || Infos[Index].GetDesc().Meshes.IsEmpty())
		{
			return false;
		}
		// The first mesh is the body in every outfit (UCropoutInstancedAnimationProcessor::FindOutfit).
		OutBody.Mesh = Infos[Index].GetDesc().Meshes[0].Mesh;
		OutBody.Local = Infos[Index].GetDesc().Meshes[0].LocalTransform;
		return OutBody.Mesh != nullptr;
	}

	FAutoConsoleCommandWithWorldAndArgs SenseCommand(TEXT("Cropout.VillagerSense"), TEXT("How mutants see villagers: Heat, Heartbeat or Combined"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			UCropoutAttackViewSubsystem* View = UWorld::GetSubsystem<UCropoutAttackViewSubsystem>(World);
			const int64 Value = Args.Num() == 1 ? StaticEnum<ECropoutVillagerSense>()->GetValueByNameString(Args[0]) : INDEX_NONE;
			if (View && Value != INDEX_NONE)
			{
				View->SetVillagerSense(static_cast<ECropoutVillagerSense>(Value));
			}
		}));

	FAutoConsoleCommandWithWorldAndArgs MutantViewCommand(TEXT("Cropout.MutantView"),
		TEXT("Debug view: what all mutants perceive now, through the player's camera. 1: on, 0: off, nothing: the other one"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			if (UCropoutAttackViewSubsystem* View = UWorld::GetSubsystem<UCropoutAttackViewSubsystem>(World))
			{
				View->SetMutantView(Args.IsEmpty() ? !View->IsMutantView() : FCString::ToBool(*Args[0]));
			}
		}));
}

bool UCropoutAttackViewSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UCropoutAttackViewSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UCropoutAttackViewSubsystem, STATGROUP_Tickables);
}

void UCropoutAttackViewSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	Data = UCropoutMutantData::FindFor(InWorld);
	Mutants = InWorld.GetSubsystem<UCropoutMutantSubsystem>();
	if (Data)
	{
		SonarLook = GetDefault<UCropoutMassSettings>()->MutantSonar;
		SonarSystem = SonarLook == ECropoutSonarLook::Particles ? Data->View.SonarParticles.LoadSynchronous()
			: SonarLook == ECropoutSonarLook::ParticlesOnMesh ? Data->View.SonarParticlesOnMesh.LoadSynchronous()
			: SonarLook == ECropoutSonarLook::Trail ? Data->View.SonarTrail.LoadSynchronous() : nullptr;
		HeartbeatSystem = Data->View.Heartbeat.LoadSynchronous();
		ActorsTickedHandle = FWorldDelegates::OnWorldPostActorTick.AddUObject(this, &ThisClass::OnActorsTicked);
		Sense = Data->View.VillagerSense;
		for (const TPair<ECropoutVillagerSense, TSoftObjectPtr<UMaterialInterface>>& Material : Data->View.EchoMaterials)
		{
			EchoMaterials.Add(Material.Key, Material.Value.LoadSynchronous());
		}
		for (const TSoftObjectPtr<UMaterialInterface>& Material : Data->View.MutantMaterials)
		{
			MutantMaterials.Add(Material.LoadSynchronous());
		}
	}
}

void UCropoutAttackViewSubsystem::Deinitialize()
{
	FWorldDelegates::OnWorldPostActorTick.Remove(ActorsTickedHandle);
	EndPicture();
	Super::Deinitialize();
}

void UCropoutAttackViewSubsystem::Tick(const float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!Data || !Mutants)
	{
		return;
	}
	const UCropoutUndergroundSubsystem* Underground = GetWorld()->GetSubsystem<UCropoutUndergroundSubsystem>();
	const bool bWantWatching = Mutants->GetRaidState() == ECropoutRaidState::Running && !bMutantView;
	const bool bWantPicture = bWantWatching || (bMutantView && Underground && Underground->IsStarted());
	const bool bLost = bPicture && (!Player.IsValid() || !Stage);
	if (!bWantWatching || bLost)
	{
		EndWatching();
	}
	if (!bWantPicture || bLost)
	{
		EndPicture();
	}
	if (bWantPicture && !bPicture)
	{
		BeginPicture();
	}
	if (!bPicture)
	{
		return;
	}
	if (bWatching)
	{
		SetInputBlocked(true); // one frame after the keys were released, see BeginWatching
	}
	else if (bWantWatching)
	{
		BeginWatching();
	}
	HideFromPlayer();
	if (bWatching)
	{
		UpdateCamera(GetWorld()->IsPaused() ? 0.f : DeltaTime);
	}
	UpdateFigures();
	UpdateParticles();
}

void UCropoutAttackViewSubsystem::OnActorsTicked(UWorld* World, ELevelTick, float)
{
	if (bPicture && World == GetWorld() && IsValid(Stage) && Player.IsValid())
	{
		Stage->CaptureParticles(*Player);
	}
}

void UCropoutAttackViewSubsystem::UpdateParticles()
{
	const float Now = GetWorld()->GetTimeSeconds();
	if (UNiagaraComponent* Rings = Stage->GetSonar(); Rings->GetAsset())
	{
		if (SonarLook != ECropoutSonarLook::Particles)
		{
			UpdateTunnelField();
		}
		SendRings();
		Rings->SetVariableFloat(ParticleNames::Range, Data->Hearing.BaseRadius);
		if (SonarLook == ECropoutSonarLook::Trail)
		{
			Rings->SetVariableFloat(ParticleNames::AfterImageLifetime, Data->View.AfterImageLifetime);
		}
		UNiagaraFunctionLibrary::SetTextureObject(Rings, ParticleNames::SenseTexture, SenseTexture);
		UNiagaraFunctionLibrary::SetTextureObject(Rings, ParticleNames::RingTexture, RingTexture);
		if (TunnelFieldTexture)
		{
			UNiagaraFunctionLibrary::SetVolumeTextureObject(Rings, ParticleNames::TunnelField, TunnelFieldTexture);
			Rings->SetVariableVec3(ParticleNames::FieldOrigin, FieldBox.Min);
			Rings->SetVariableVec3(ParticleNames::FieldSize, FieldBox.GetSize());
		}
	}
	if (UNiagaraComponent* Heartbeat = Stage->GetHeartbeat(); Heartbeat->GetAsset())
	{
		Heartbeat->SetVariableFloat(ParticleNames::Time, Now);
		float BeatsPerMinute = 0.f;
		if (Echo && Echo->GetScalarParameterValue(BeatsPerMinuteName, BeatsPerMinute))
		{
			Heartbeat->SetVariableFloat(ParticleNames::BeatsPerMinute, BeatsPerMinute); // the body glows in the same rhythm
		}
		UNiagaraFunctionLibrary::SetTextureObject(Heartbeat, ParticleNames::SenseTexture, SenseTexture);
	}
}

void UCropoutAttackViewSubsystem::UpdateTunnelField()
{
	if (NewField && FieldTask.IsCompleted())
	{
		// A new texture each time: the render thread may still read the old one.
		UVolumeTexture* Texture = UVolumeTexture::CreateTransient(FCropoutTunnelField::SizeXY, FCropoutTunnelField::SizeXY, FCropoutTunnelField::SizeZ, PF_R16F);
		Texture->SRGB = false;
		Texture->Filter = TF_Bilinear;
		Texture->NeverStream = true;
		FByteBulkData& Bulk = Texture->GetPlatformData()->Mips[0].BulkData;
		FMemory::Memcpy(Bulk.Lock(LOCK_READ_WRITE), NewField->Distances.GetData(), NewField->Distances.Num() * sizeof(FFloat16));
		Bulk.Unlock();
		Texture->UpdateResource();
		TunnelFieldTexture = Texture;
		FieldBox = NewField->Box;
		NewField.Reset();
	}
	const UCropoutUndergroundSubsystem* Underground = GetWorld()->GetSubsystem<UCropoutUndergroundSubsystem>();
	if (NewField || !Underground || Underground->GetMeshVersion() == 0 || EchoMap.Segments.IsEmpty())
	{
		return;
	}
	FBox Wanted(ForceInit);
	for (const FCropoutEchoSegment& Segment : EchoMap.Segments)
	{
		Wanted += Segment.From;
		Wanted += Segment.To;
	}
	Wanted = Wanted.ExpandBy(FMath::Max(Data->Tunnels.NestRadius, Data->Tunnels.GetRadius()) * 1.2);
	if (TunnelFieldTexture && FieldVersion == Underground->GetMeshVersion() && FieldBox.IsInside(Wanted))
	{
		return;
	}
	FieldVersion = Underground->GetMeshVersion();
	const FBox Box = Wanted.ExpandBy(FVector(FieldMargin, FieldMargin, 0.0));
	FCropoutTunnelTriangles Triangles;
	Underground->CollectTriangles(Box, Triangles);
	NewField = MakeShared<FCropoutTunnelField>();
	FieldTask = UE::Tasks::Launch(UE_SOURCE_LOCATION, [Field = NewField, Triangles = MoveTemp(Triangles), Box]() { Field->Build(Triangles, Box); },
		UE::Tasks::ETaskPriority::BackgroundNormal);
}

void UCropoutAttackViewSubsystem::BeginPicture()
{
	UWorld* World = GetWorld();
	APlayerController* Controller = World->GetFirstPlayerController();
	if (!Controller || !Controller->IsLocalController() || !Controller->PlayerCameraManager)
	{
		return;
	}
	FActorSpawnParameters Parameters;
	Parameters.ObjectFlags |= RF_Transient;
	Parameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Stage = World->SpawnActor<ACropoutAttackStage>(Parameters);
	if (!Stage)
	{
		return;
	}
	bPicture = true;
	Player = Controller;
	ApplyMaterial();
	if (UCropoutUndergroundSubsystem* Underground = World->GetSubsystem<UCropoutUndergroundSubsystem>())
	{
		Underground->SetMarkedForSenses(true);
	}
	// Tunnels lie behind the ground: they would be sorted out before they are drawn into their layer.
	if (UGameViewportClient* Viewport = World->GetGameViewport())
	{
		bOldDisableOcclusionQueries = Viewport->EngineShowFlags.DisableOcclusionQueries;
		Viewport->EngineShowFlags.SetDisableOcclusionQueries(true);
	}
}

void UCropoutAttackViewSubsystem::EndPicture()
{
	EndWatching();
	if (!bPicture)
	{
		return;
	}
	bPicture = false;
	UWorld* World = GetWorld();
	if (UGameViewportClient* Viewport = World ? World->GetGameViewport() : nullptr)
	{
		Viewport->EngineShowFlags.SetDisableOcclusionQueries(bOldDisableOcclusionQueries);
	}
	if (UCropoutUndergroundSubsystem* Underground = UWorld::GetSubsystem<UCropoutUndergroundSubsystem>(World))
	{
		Underground->SetMarkedForSenses(false);
	}
	if (APlayerController* Controller = Player.Get())
	{
		for (const TWeakObjectPtr<AActor>& Actor : HiddenActors)
		{
			Controller->HiddenActors.Remove(Actor.Get());
		}
	}
	HiddenActors.Reset();
	if (IsValid(Stage) && World && !World->bIsTearingDown)
	{
		Stage->Destroy();
	}
	Stage = nullptr;
	Echo = nullptr;
	Sonar.Reset();
	Player.Reset();
}

void UCropoutAttackViewSubsystem::BeginWatching()
{
	UWorld* World = GetWorld();
	APlayerController* Controller = Player.Get();
	bWatching = true;

	// A drag or a drawn selection ends here. The Blueprints of the player need one frame to notice that the keys are released,
	// only then their input is taken away.
	if (UCropoutSelectionSubsystem* Selection = World->GetSubsystem<UCropoutSelectionSubsystem>())
	{
		Selection->ClearSelection();
	}
	Controller->FlushPressedKeys();
	Controller->SetIgnoreMoveInput(true);
	bOldShowCursor = Controller->bShowMouseCursor;
	Controller->bShowMouseCursor = false;

	TArray<UUserWidget*> Widgets;
	UWidgetBlueprintLibrary::GetAllWidgetsOfClass(World, Widgets, UUserWidget::StaticClass(), /*TopLevelOnly*/ true);
	for (UUserWidget* Widget : Widgets)
	{
		HiddenWidgets.Emplace(Widget, Widget->GetVisibility());
		Widget->SetVisibility(ESlateVisibility::Collapsed);
	}

	Carrying.Reset();
	CameraKind = GetDefault<UCropoutMassSettings>()->AttackCamera;
	if (CameraKind == ECropoutAttackCamera::PlayerCamera)
	{
		// As the player had it, but turned to any point of the compass: the picture does not tell where north is. Once for the
		// whole attack, with every cut it could not be followed.
		Stage->GetCamera().SetFieldOfView(Controller->PlayerCameraManager->GetFOVAngle());
		Elevation = -static_cast<float>(FRotator::NormalizeAxis(Controller->PlayerCameraManager->GetCameraRotation().Pitch));
		Azimuth = 360.f / CompassPoints * FMath::RandHelper(CompassPoints);
		Distance = Data->View.PlayerCameraDistance;
	}
	else
	{
		Stage->GetCamera().SetFieldOfView(Data->View.FieldOfView);
	}
	OldViewTarget = Controller->GetViewTarget();
	Cut();
	Controller->SetViewTarget(Stage);
	OnWatchingChanged.Broadcast(true);
}

void UCropoutAttackViewSubsystem::EndWatching()
{
	if (!bWatching)
	{
		return;
	}
	bWatching = false;
	const UWorld* World = GetWorld();
	for (const TPair<TWeakObjectPtr<UUserWidget>, ESlateVisibility>& Widget : HiddenWidgets)
	{
		if (Widget.Key.IsValid())
		{
			Widget.Key->SetVisibility(Widget.Value);
		}
	}
	HiddenWidgets.Reset();
	if (APlayerController* Controller = Player.Get())
	{
		SetInputBlocked(false);
		Controller->SetIgnoreMoveInput(false);
		Controller->bShowMouseCursor = bOldShowCursor;
		AActor* Target = OldViewTarget.IsValid() ? OldViewTarget.Get() : Controller->GetPawn();
		if (Target && World && !World->bIsTearingDown)
		{
			Controller->SetViewTarget(Target);
			if (Controller->PlayerCameraManager)
			{
				Controller->PlayerCameraManager->SetGameCameraCutThisFrame();
			}
		}
	}
	bInputBlocked = false;
	OldViewTarget.Reset();
	Filmed = FMassEntityHandle();
	OnWatchingChanged.Broadcast(false);
}

void UCropoutAttackViewSubsystem::SetInputBlocked(const bool bBlock)
{
	if (bInputBlocked == bBlock)
	{
		return;
	}
	bInputBlocked = bBlock;
	if (bBlock)
	{
		BlockedPawn = Player->GetPawn();
	}
	if (APawn* Pawn = BlockedPawn.Get())
	{
		if (bBlock)
		{
			Pawn->DisableInput(Player.Get());
		}
		else
		{
			Pawn->EnableInput(Player.Get());
		}
	}
}

void UCropoutAttackViewSubsystem::SetVillagerSense(const ECropoutVillagerSense InSense)
{
	Sense = InSense;
	if (bPicture && Stage)
	{
		ApplyMaterial();
	}
}

void UCropoutAttackViewSubsystem::ApplyMaterial()
{
	UMaterialInstanceDynamic* Old = Echo;
	Echo = nullptr;
	Stage->SetPicture(nullptr);
	UMaterialInterface* Parent = EchoMaterials.FindRef(Sense);
	if (!Parent)
	{
		UE_LOG(LogCropoutMass, Error, TEXT("%s has no echo material for this look of the villagers."), *Data->GetName());
		return;
	}
	Echo = UMaterialInstanceDynamic::Create(Parent, this);
	if (Old)
	{
		// Where everybody is: also right while the game is paused.
		Echo->CopyParameterOverrides(Old);
	}
	Echo->SetScalarParameterValue(TunnelRangeName, Data->Hearing.BaseRadius);
	Echo->SetScalarParameterValue(SurfaceRangeName, Data->Hearing.BaseRadius * Data->View.SurfaceFactor);
	if (!SenseTexture)
	{
		SenseTexture = MakeDataTexture(SenseLayout::Width, SenseLayout::Height);
	}
	if (SonarSystem && !RingTexture)
	{
		RingTexture = MakeDataTexture(RingLayout::Width, RingLayout::Height);
	}
	Echo->SetTextureParameterValue(SenseTextureName, SenseTexture);
	Echo->SetScalarParameterValue(PulseIntervalName, Data->View.PulseInterval);
	Echo->SetScalarParameterValue(PulseSpeedName, Data->View.PulseSpeed);
	// Without its particle system the sonar would be invisible: then the material shows it.
	Echo->SetScalarParameterValue(TunnelRingsName, SonarSystem ? 0.f : 1.f);
	Stage->SetParticles(SonarSystem, Sense != ECropoutVillagerSense::Heat ? HeartbeatSystem : nullptr, Data->View.ParticleResolution);
	UTexture* Particles = Stage->GetParticlePicture();
	if (!Particles)
	{
		Parent->GetTextureParameterValue(SenseParticlesName, Particles); // black, and not the one copied from the last look
	}
	Echo->SetTextureParameterValue(SenseParticlesName, Particles);
	Stage->SetPicture(Echo);
}

void UCropoutAttackViewSubsystem::HideFromPlayer()
{
	APlayerController* Controller = Player.Get();
	const auto Hide = [this, Controller](AActor* Actor)
	{
		if (Actor && !Controller->HiddenActors.Contains(Actor))
		{
			Controller->HiddenActors.Add(Actor);
			HiddenActors.Add(Actor);
		}
	};
	Hide(Controller->GetPawn()); // the cursor
	for (TActorIterator<AMassVisualizer> It(GetWorld()); It; ++It)
	{
		Hide(*It);
	}
	for (TActorIterator<ACropoutVillagerAvatar> It(GetWorld()); It; ++It)
	{
		Hide(*It);
	}
}

void UCropoutAttackViewSubsystem::Cut(const FMassEntityHandle Wanted)
{
	const FMassEntityManager* Entities = GetEntities(GetWorld());
	TArray<FMassEntityHandle> Out;
	for (const FMassEntityHandle Raider : Mutants->GetRaiders())
	{
		if (Entities && Entities->IsEntityActive(Raider) && FMassEntityView(*Entities, Raider).GetFragmentData<FCropoutMutantFragment>().Place != ECropoutMutantPlace::Nest)
		{
			Out.Add(Raider);
		}
	}
	const FCropoutAttackViewSettings& Settings = Data->View;
	if (Out.Contains(Wanted))
	{
		Filmed = Wanted;
	}
	else if (!Out.IsEmpty())
	{
		if (Out.Num() > 1)
		{
			Out.Remove(Filmed);
		}
		Filmed = Out[FMath::RandHelper(Out.Num())];
	}
	else if (!Mutants->GetRaiders().IsEmpty())
	{
		Filmed = Mutants->GetRaiders()[0]; // the first moment: they are about to leave the nest
	}
	const bool bSurface = Entities && Entities->IsEntityActive(Filmed)
		&& FMassEntityView(*Entities, Filmed).GetFragmentData<FCropoutMutantFragment>().Place == ECropoutMutantPlace::Surface;
	const FFloatRange& Range = bSurface ? Settings.SurfaceElevation : Settings.TunnelElevation;
	ShotTimeLeft = FMath::FRandRange(Settings.MinShotTime, FMath::Max(Settings.MinShotTime, Settings.MaxShotTime));
	if (CameraKind == ECropoutAttackCamera::Cinematic)
	{
		Azimuth = FMath::FRandRange(0.f, 360.f);
		Elevation = FMath::FRandRange(Range.GetLowerBoundValue(), Range.GetUpperBoundValue());
		Distance = FMath::FRandRange(Settings.MinDistance, FMath::Max(Settings.MinDistance, Settings.MaxDistance));
		DriftDirection = FMath::RandBool() ? 1.f : -1.f;
	}
	if (Player.IsValid() && Player->PlayerCameraManager)
	{
		Player->PlayerCameraManager->SetGameCameraCutThisFrame();
	}
}

void UCropoutAttackViewSubsystem::UpdateCamera(const float DeltaTime)
{
	const FMassEntityManager* Entities = GetEntities(GetWorld());
	if (!Entities)
	{
		return;
	}
	FMassEntityHandle Grabbed;
	for (const FMassEntityHandle Raider : Mutants->GetRaiders())
	{
		if (Entities->IsEntityActive(Raider) && FMassEntityView(*Entities, Raider).GetFragmentData<FCropoutMutantFragment>().bCarrying && !Carrying.Contains(Raider))
		{
			Carrying.Add(Raider);
			Grabbed = Raider;
		}
	}
	const auto IsWorthFilming = [Entities](const FMassEntityHandle Entity)
	{
		return Entities->IsEntityActive(Entity) && FMassEntityView(*Entities, Entity).GetFragmentData<FCropoutMutantFragment>().Place != ECropoutMutantPlace::Nest;
	};
	ShotTimeLeft -= DeltaTime;
	if (Grabbed.IsSet() || ShotTimeLeft <= 0.f || !IsWorthFilming(Filmed))
	{
		Cut(Grabbed);
	}
	if (!Entities->IsEntityActive(Filmed))
	{
		return;
	}
	if (CameraKind == ECropoutAttackCamera::Cinematic)
	{
		Azimuth += Data->View.Drift * DriftDirection * DeltaTime;
	}
	const FVector Center = FMassEntityView(*Entities, Filmed).GetFragmentData<FTransformFragment>().GetTransform().GetLocation()
		+ FVector(0.0, 0.0, Data->View.LookHeight);
	const FVector Offset = FRotator(Elevation, Azimuth, 0.f).Vector() * Distance;
	Stage->GetCamera().SetWorldLocationAndRotation(Center + Offset, (-Offset).Rotation());
}

void UCropoutAttackViewSubsystem::UpdateFigures()
{
	const FMassEntityManager* Entities = GetEntities(GetWorld());
	const UCropoutVillagerSubsystem* Villagers = GetWorld()->GetSubsystem<UCropoutVillagerSubsystem>();
	if (!Entities || !Villagers)
	{
		return;
	}
	const FCropoutAttackViewSettings& Settings = Data->View;
	TArray<FCropoutSonarSource> Places;
	FBody Body;
	if (!FindBody(*GetWorld(), *Entities, Body))
	{
		// Nobody is left in the village: then the mutants cannot be drawn either, but their echo can.
		for (const FMassEntityHandle Entity : Mutants->GetMutants())
		{
			if (Entities->IsEntityActive(Entity))
			{
				Places.Add({Entity, FMassEntityView(*Entities, Entity).GetFragmentData<FTransformFragment>().GetTransform().GetLocation()});
			}
		}
		Stage->ShowFigures();
		SendSenses(Places, {});
		return;
	}
	const FCropoutInstancedLooks& Looks = *Body.Looks;
	const float Now = GetWorld()->GetTimeSeconds(); // the materials play with this clock
	const FVector HeartOffset(0.0, 0.0, Settings.HeartHeight);

	TArray<FVector4> Hearts;
	const auto AddVillager = [&](const FTransform& Feet, const FCropoutBakedClip& Clip, const float ClipStart, const int32 Seed)
	{
		const float Random = FCropoutInstancedLooks::GetRandom(Seed);
		const FCropoutVillagerInstanceData Instance(Clip, ClipStart, Random);
		Stage->AddFigure(ECropoutSenseLayer::Villager, Body.Mesh, Body.Local * Feet, Instance);
		const int32 HairIndex = Looks.GetHairIndex(Seed);
		if (Looks.Hair.IsValidIndex(HairIndex))
		{
			Stage->AddFigure(ECropoutSenseLayer::Villager, Looks.Hair[HairIndex], Body.Local * Feet, Instance);
		}
		Hearts.Add(FVector4(Feet.TransformPosition(HeartOffset), Random)); // its own rhythm
	};

	// 1. The mutants, and whom they carry.
	TArray<UMaterialInterface*> Materials;
	for (const TObjectPtr<UMaterialInterface>& Material : MutantMaterials)
	{
		Materials.Add(Material);
	}
	// Who is out comes first, in case there are more than the material can take.
	TArray<FCropoutSonarSource> Resting;
	for (const FMassEntityHandle Raider : Mutants->GetMutants())
	{
		if (!Entities->IsEntityActive(Raider))
		{
			continue;
		}
		const FMassEntityView View(*Entities, Raider);
		const FCropoutMutantFragment& Mutant = View.GetFragmentData<FCropoutMutantFragment>();
		if (Mutant.Place == ECropoutMutantPlace::Nest)
		{
			// Only the debug view knows of them.
			if (bMutantView)
			{
				Resting.Add({Raider, View.GetFragmentData<FTransformFragment>().GetTransform().GetLocation()});
			}
			continue;
		}
		const FCropoutMutantPathFragment& Path = View.GetFragmentData<FCropoutMutantPathFragment>();
		const FTransform& Feet = View.GetFragmentData<FTransformFragment>().GetTransform();
		const FCropoutBakedClip& Clip = !Path.IsWalking() ? Looks.Idle : Mutant.bCarrying && Looks.Carry.IsValid() ? Looks.Carry : Looks.Walk;
		const float Random = FCropoutInstancedLooks::GetRandom(Mutant.AppearanceSeed);
		FCropoutVillagerInstanceData Instance(Clip, -Random * Clip.Length, Random);
		Instance.PlayRate = Path.IsWalking() ? Path.Speed / Settings.WalkAnimationSpeed : 1.f;
		Stage->AddFigure(ECropoutSenseLayer::Mutant, Body.Mesh, Body.Local * Feet, Instance, Materials);
		Places.Add({Raider, Feet.GetLocation() + FVector(0.0, 0.0, Settings.LookHeight)});
		if (Mutant.bCarrying)
		{
			AddVillager(Settings.Carried * Feet, Looks.Idle, 0.f, Mutant.CaptiveSeed);
		}
	}

	Places.Append(Resting);

	// 2. Villagers within the radius of at least one of them, nearest to the camera first.
	const double Radius = Data->Hearing.BaseRadius;
	const APlayerCameraManager* PlayerCamera = Player->PlayerCameraManager;
	const FVector CameraLocation = bWatching || !PlayerCamera ? Stage->GetCamera().GetComponentLocation() : PlayerCamera->GetCameraLocation();
	const FVector CameraForward = bWatching || !PlayerCamera ? Stage->GetCamera().GetForwardVector() : PlayerCamera->GetCameraRotation().Vector();
	const double MinCameraDistance = bWatching && CameraKind == ECropoutAttackCamera::Cinematic ? Settings.MinCameraDistance : 0.0;
	const int32 MaxVillagers = bMutantView ? Settings.MaxVillagersInMutantView : Settings.MaxPerceivedVillagers;
	TSet<FMassEntityHandle> Known;
	TArray<TPair<double, FMassEntityHandle>> Near;
	for (const FCropoutSonarSource& Place : Places)
	{
		TArray<FCropoutGridItem> Items;
		Villagers->GetGrid().Query(FBox::BuildAABB(Place.Location, FVector(Radius)), Items);
		for (const FCropoutGridItem& Item : Items)
		{
			if (Known.Contains(Item.Entity) || !Entities->IsEntityActive(Item.Entity))
			{
				continue;
			}
			// The grid of the villagers knows only their cells.
			const FVector Location = FMassEntityView(*Entities, Item.Entity).GetFragmentData<FTransformFragment>().GetTransform().GetLocation();
			const bool bInPicture = (Location - CameraLocation).Dot(CameraForward) > 0.0 && FVector::Dist2D(Location, CameraLocation) >= MinCameraDistance;
			if (bInPicture && FVector::Dist2D(Location, Place.Location) <= Radius)
			{
				Known.Add(Item.Entity);
				Near.Emplace(FVector::DistSquared(Location, CameraLocation), Item.Entity);
			}
		}
	}
	Near.Sort([](const TPair<double, FMassEntityHandle>& A, const TPair<double, FMassEntityHandle>& B) { return A.Key < B.Key; });
	for (int32 Index = 0; Index < FMath::Min(Near.Num(), MaxVillagers); ++Index)
	{
		const FMassEntityView View(*Entities, Near[Index].Value);
		const FCropoutVillagerFragment& Villager = View.GetFragmentData<FCropoutVillagerFragment>();
		const FCropoutVillagerVisualFragment& Visual = View.GetFragmentData<FCropoutVillagerVisualFragment>();
		const FCropoutInstancedAnimationFragment& Animation = View.GetFragmentData<FCropoutInstancedAnimationFragment>();
		const bool bMoving = View.GetFragmentData<FMassMoveTargetFragment>().GetCurrentAction() == EMassMovementAction::Move;
		const FCropoutBakedClip& Clip = Looks.SelectClip(Looks.FindJob(Villager.Job), Villager, Visual.Action, bMoving);
		// Out of sight of the camera nobody keeps the start time up to date: then any will do.
		const float Start = Animation.Clip == Clip.Sequence ? Animation.ClipStartTime : 0.f;
		AddVillager(View.GetFragmentData<FTransformFragment>().GetTransform(), Clip, FMath::Min(Start, Now), Visual.AppearanceSeed);
	}
	Stage->ShowFigures();

	SendSenses(Places, Hearts);
}

void UCropoutAttackViewSubsystem::SendSenses(const TConstArrayView<FCropoutSonarSource> Sources, const TConstArrayView<FVector4> Hearts)
{
	const UCropoutUndergroundSubsystem* Underground = GetWorld()->GetSubsystem<UCropoutUndergroundSubsystem>();
	if (!Underground || !Underground->IsStarted() || !SenseTexture || !SenseTexture->GetResource())
	{
		return;
	}
	const int32 NumMutants = FMath::Min(Sources.Num(), CropoutEcho::MaxMutants);
	TArray<FVector, TInlineAllocator<CropoutEcho::MaxMutants>> Places;
	for (const FCropoutSonarSource& Source : Sources.Left(NumMutants))
	{
		Places.Add(Source.Location);
	}
	if (SonarSystem)
	{
		Sonar.Advance(Underground->GetNetwork(), Underground->GetHole(), Sources.Left(NumMutants), GetWorld()->GetTimeSeconds(), GetSonarSettings());
	}
	const int32 NumHearts = FMath::Min(Hearts.Num(), CropoutEcho::MaxHearts);
	const bool bHadTooMany = EchoMap.bTooMany;
	EchoMap.Build(Underground->GetNetwork(), Underground->GetHole(), Places, Data->Tunnels.GetRadius(), Data->Tunnels.NestRadius, Data->Hearing.BaseRadius);
	if (EchoMap.bTooMany && !bHadTooMany)
	{
		UE_LOG(LogCropoutMass, Warning, TEXT("Mutants perceive more tunnels than the echo material can show: the farthest stay dark (CropoutEcho::MaxSegments)."));
	}

	TArray<FVector4f> Texels;
	Texels.SetNumZeroed(SenseLayout::Width * SenseLayout::Height);
	const auto SetDistances = [&Texels](const int32 First, const CropoutEcho::FDistances& Distances)
	{
		for (int32 Index = 0; Index < CropoutEcho::MaxMutants; ++Index)
		{
			Texels[First + Index / 4][Index % 4] = Distances[Index];
		}
	};
	for (int32 Index = 0; Index < NumMutants; ++Index)
	{
		Texels[SenseLayout::Mutants + Index] = ToTexel(Places[Index], FMath::Frac(Index * RingOffset));
	}
	for (int32 Index = 0; Index < NumHearts; ++Index)
	{
		Texels[SenseLayout::Hearts + Index] = ToTexel(FVector(Hearts[Index]), static_cast<float>(Hearts[Index].W));
	}
	SetDistances(SenseLayout::NestDistance, EchoMap.NestDistance);
	Texels[SenseLayout::Nest] = ToTexel(Underground->GetNetwork().GetRecord().Nodes[0].Location, Data->Tunnels.NestRadius);
	Texels[SenseLayout::Counts] = FVector4f(static_cast<float>(NumMutants), static_cast<float>(NumHearts), static_cast<float>(EchoMap.Segments.Num()), Data->Tunnels.GetRadius());
	for (int32 Index = 0; Index < EchoMap.Segments.Num(); ++Index)
	{
		const FCropoutEchoSegment& Segment = EchoMap.Segments[Index];
		const int32 First = SenseLayout::Segments + Index * SenseLayout::TexelsPerSegment;
		Texels[First] = ToTexel(Segment.From);
		Texels[First + 1] = ToTexel(Segment.To);
		Texels[First + 2] = ToTexel(Segment.FromNormal);
		Texels[First + 3] = ToTexel(Segment.ToNormal);
		SetDistances(First + 4, Segment.FromDistance);
		SetDistances(First + 4 + SenseLayout::DistanceTexels, Segment.ToDistance);
	}
	UploadTexels(*SenseTexture, MoveTemp(Texels));
}

FCropoutSonarSettings UCropoutAttackViewSubsystem::GetSonarSettings() const
{
	const FCropoutAttackViewSettings& View = Data->View;
	const bool bTrail = SonarLook == ECropoutSonarLook::Trail;
	FCropoutSonarSettings Settings;
	Settings.Interval = bTrail ? View.TrailInterval : View.PulseInterval;
	Settings.Speed = bTrail ? View.TrailSpeed : View.PulseSpeed;
	Settings.Range = Data->Hearing.BaseRadius;
	Settings.TunnelRadius = Data->Tunnels.GetRadius();
	Settings.NestRadius = Data->Tunnels.NestRadius;
	Settings.AfterImageInterval = bTrail ? View.AfterImageInterval : 0.f;
	Settings.AfterImageLifetime = bTrail ? View.AfterImageLifetime : 0.f;
	return Settings;
}

void UCropoutAttackViewSubsystem::SendRings()
{
	if (!RingTexture || !RingTexture->GetResource())
	{
		return;
	}
	TArray<FCropoutSonarRing> Rings;
	Sonar.GetRings(GetWorld()->GetTimeSeconds(), GetSonarSettings(), RingLayout::MaxRings, Rings);
	TArray<FVector4f> Texels;
	Texels.SetNumZeroed(RingLayout::Width * RingLayout::Height);
	for (int32 Index = 0; Index < Rings.Num(); ++Index)
	{
		const FCropoutSonarRing& Ring = Rings[Index];
		Texels[Index * RingLayout::TexelsPerRing] = ToTexel(Ring.Center, FMath::Max(Ring.Way, RingLayout::MinWay));
		Texels[Index * RingLayout::TexelsPerRing + 1] = ToTexel(Ring.Forward, Ring.Age);
	}
	UploadTexels(*RingTexture, MoveTemp(Texels));
}
