#pragma once

// Far-away villagers: animated instances instead of avatar actors.
//
// WHICH level of detail uses instances, and at which distance, is not decided here. It is set per entity type on the
// Movable Visualization trait of the entity config (LOD Representation, Base/Visible LOD Distance). Wherever a level says
// "Static Mesh Instance", Mass draws all those villagers with one instanced mesh, and this file animates them.
//
// An instance has no skeleton. Its animation was baked into textures beforehand (AnimToTexture plugin), and the material
// moves the vertices. All we have to tell the material is which frames to loop, as a few numbers per instance.
//
// Hair, hats and tools are separate small meshes with the same baked animation. Mass draws whatever meshes are listed in the
// "mesh description" an entity points to. So for every combination in use (this hair, that hat, that tool) one description
// is registered, and a villager that puts on another hat just points to another description. Equal meshes share one
// instanced component, so the number of draw calls depends on the number of meshes, not on combinations or villagers.

#include "Components/InstancedStaticMeshComponent.h"
#include "MassEntityTraitBase.h"
#include "MassProcessor.h"
#include "MassEntityQuery.h"
#include "MassRepresentationTypes.h"
#include "Mass/CropoutMassTypes.h"
#include "CropoutInstancedAnimation.generated.h"

class UAnimSequence;
class UAnimToTextureDataAsset;
class UInstancedStaticMeshComponent;
class UMassRepresentationSubsystem;
class UNiagaraSystem;
class USoundBase;
class UStaticMesh;

/** A sound or effect at one moment of a clip. Comes from the notifies Play Sound and Play Niagara Effect of the sequence. */
USTRUCT()
struct FCropoutClipEvent
{
	GENERATED_BODY()

	UPROPERTY()
	float Time = 0.f;

	UPROPERTY()
	TObjectPtr<USoundBase> Sound;

	UPROPERTY()
	float Volume = 1.f;

	UPROPERTY()
	float Pitch = 1.f;

	UPROPERTY()
	TObjectPtr<UNiagaraSystem> Effect;

	/** Relative to the skeletal mesh component. Instances have no bones, so the pose is looked up once, beforehand. */
	UPROPERTY()
	FTransform EffectTransform;
};

/** A clip and its frame range inside the baked textures: avatars play the sequence, instances the frames. */
USTRUCT()
struct FCropoutBakedClip
{
	GENERATED_BODY()

	UPROPERTY()
	TObjectPtr<UAnimSequence> Sequence;

	UPROPERTY()
	float StartFrame = 0.f;

	UPROPERTY()
	float EndFrame = 0.f;

	/** Seconds. 0 means the clip is not in the bake. */
	UPROPERTY()
	float Length = 0.f;

	UPROPERTY()
	TArray<FCropoutClipEvent> Events;

	bool IsValid() const { return Length > 0.f; }
};

/**
 * Custom data of one instance, in the order the material reads it. The first four belong to the AnimToTexture material
 * functions, the rest to the M_VillagerInstanced materials. Only floats, Mass copies this as a plain array.
 */
struct FCropoutVillagerInstanceData
{
	float TimeOffset = 0.f;
	float PlayRate = 1.f;
	float StartFrame = 0.f;
	float EndFrame = 0.f;
	float SkinRandom = 0.f;
	float OutfitShift = 0.f;
	float HairRange = 0.f;

	FCropoutVillagerInstanceData() = default;
	/** @param Random  the villager's own number between 0 and 1, see FCropoutInstancedLooks::GetRandom */
	FCropoutVillagerInstanceData(const FCropoutBakedClip& Clip, float ClipStartTime, float Random);
};

/** Work animation of one job (avatars and instances) and its baked meshes (instances only). */
USTRUCT(BlueprintType)
struct FCropoutInstancedJobLook
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Animation")
	TObjectPtr<UAnimSequence> WorkAnimation;

	/** Baked mesh. None for no hat. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Animation")
	TObjectPtr<UStaticMesh> Hat;

	/** Baked mesh, shown while working. None for no tool. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Animation")
	TObjectPtr<UStaticMesh> Tool;
};

USTRUCT()
struct FCropoutBakedJob
{
	GENERATED_BODY()

	UPROPERTY()
	FName Job;

	UPROPERTY()
	FCropoutBakedClip Work;

	UPROPERTY()
	TObjectPtr<UStaticMesh> Hat;

	UPROPERTY()
	TObjectPtr<UStaticMesh> Tool;
};

/** Clips and meshes of one entity type. The clips are looked up in the bake once, when the template is built. */
USTRUCT()
struct FCropoutInstancedLooks : public FMassConstSharedFragment
{
	GENERATED_BODY()

	UPROPERTY()
	FCropoutBakedClip Idle;

	UPROPERTY()
	FCropoutBakedClip Walk;

	UPROPERTY()
	FCropoutBakedClip Carry;

	UPROPERTY()
	FCropoutBakedClip Deliver;

	UPROPERTY()
	TArray<FCropoutBakedJob> Jobs;

	UPROPERTY()
	TArray<TObjectPtr<UStaticMesh>> Hair;

	UPROPERTY()
	TObjectPtr<UStaticMesh> CarriedLoad;

	UPROPERTY()
	TSubclassOf<UInstancedStaticMeshComponent> AccessoryComponentClass;

	UPROPERTY()
	TEnumAsByte<EMassLOD::Type> LastLODWithEffects = EMassLOD::Low;

	int32 FindJob(FName Job) const;

	//~ The same random numbers as BP_VillagerAvatar.OnVillagerAssigned, so a villager keeps its looks when it becomes an avatar.
	//~ The Blueprint creates the stream anew for every number, that is why all of them are the first one.
	static float GetRandom(const int32 AppearanceSeed) { return FRandomStream(AppearanceSeed).FRand(); }
	int32 GetHairIndex(const int32 AppearanceSeed) const
	{
		return Hair.IsEmpty() ? INDEX_NONE : FRandomStream(AppearanceSeed).RandRange(0, Hair.Num() - 1);
	}

	/** The one place that decides what a villager plays, for avatars and instances alike. */
	const FCropoutBakedClip& SelectClip(int32 JobIndex, const FCropoutVillagerFragment& Villager, ECropoutVillagerAction Action, bool bMoving) const;
};

/** What a villager plays since when. Survives the switch between avatar and instance. */
USTRUCT()
struct FCropoutInstancedAnimationFragment : public FMassFragment
{
	GENERATED_BODY()

	UPROPERTY()
	TWeakObjectPtr<UAnimSequence> Clip;

	/** World time at which the clip was at its first frame. */
	UPROPERTY()
	float ClipStartTime = 0.f;

	UPROPERTY()
	bool bAvatar = false;

	/** The mesh description from the visualization trait: the body without hair, hat and tool. */
	UPROPERTY()
	int32 BodyDesc = INDEX_NONE;
};

/**
 * The animations of an entity type, for every level of detail: avatars play the clips with UAF, instances from the bake.
 * Hair, hats and tools listed here are the baked meshes for instances, the avatar has its own.
 */
UCLASS(meta = (DisplayName = "Cropout Villager Animation"))
class CROPOUTSAMPLEPROJECT_API UCropoutInstancedAnimationTrait : public UMassEntityTraitBase
{
	GENERATED_BODY()

protected:
	virtual void BuildTemplate(FMassEntityTemplateBuildContext& BuildContext, const UWorld& World) const override;

	/** The bake. Its static mesh belongs into Static Mesh Instance Desc of the visualization trait. */
	UPROPERTY(EditAnywhere, Category = "Animation")
	TObjectPtr<UAnimToTextureDataAsset> BakedAnimations;

	UPROPERTY(EditAnywhere, Category = "Animation")
	TObjectPtr<UAnimSequence> Idle;

	UPROPERTY(EditAnywhere, Category = "Animation")
	TObjectPtr<UAnimSequence> Walk;

	UPROPERTY(EditAnywhere, Category = "Animation")
	TObjectPtr<UAnimSequence> Carry;

	UPROPERTY(EditAnywhere, Category = "Animation")
	TObjectPtr<UAnimSequence> Deliver;

	/** Per row of the job table. */
	UPROPERTY(EditAnywhere, Category = "Animation")
	TMap<FName, FCropoutInstancedJobLook> Jobs;

	/** One is picked per villager. Same order as in BP_VillagerAvatar, so that a villager keeps its hair. */
	UPROPERTY(EditAnywhere, Category = "Looks")
	TArray<TObjectPtr<UStaticMesh>> Hair;

	/** Shown while the villager carries something. */
	UPROPERTY(EditAnywhere, Category = "Looks")
	TObjectPtr<UStaticMesh> CarriedLoad;

	/** Draws hats, tools and the load. The body's component class is set in the Static Mesh Instance Desc. */
	UPROPERTY(EditAnywhere, Category = "Looks")
	TSubclassOf<UInstancedStaticMeshComponent> AccessoryComponentClass;

	/**
	 * Sounds and effects of the animations are played up to this level of detail, for avatars and instances. They come from
	 * the notifies Play Sound and Play Niagara Effect in the sequences.
	 */
	UPROPERTY(EditAnywhere, Category = "Effects")
	TEnumAsByte<EMassLOD::Type> LastLODWithEffects = EMassLOD::Low;

private:
	FCropoutBakedClip FindClip(const UAnimSequence* Sequence) const;
};

/**
 * Instances that show as a silhouette behind buildings, as the avatars do. The post process material reads custom depth, and
 * Mass has no setting for it, only for the component class. Stencil 0 is the body, 1 accessories.
 */
UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutSilhouetteInstancesComponent : public UInstancedStaticMeshComponent
{
	GENERATED_BODY()

public:
	UCropoutSilhouetteInstancesComponent();
};

UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutAccessoryInstancesComponent : public UCropoutSilhouetteInstancesComponent
{
	GENERATED_BODY()

public:
	UCropoutAccessoryInstancesComponent();
};

/** Dresses every instanced villager, sends its clip and colours to the material, and plays the effects of all clips. */
UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutInstancedAnimationProcessor : public UMassProcessor
{
	GENERATED_BODY()

public:
	UCropoutInstancedAnimationProcessor();

protected:
	virtual void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
	virtual void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
	struct FOutfit
	{
		FStaticMeshInstanceVisualizationDescHandle Desc;
		uint64 CreatedFrame = 0;
	};

	/** The mesh description for body + hair + hat + tool. Invalid in the frame it is registered, its components do not exist yet. */
	FStaticMeshInstanceVisualizationDescHandle FindOutfit(UMassRepresentationSubsystem& Subsystem, const FCropoutInstancedLooks& Looks,
		int32 BodyDesc, int32 HairIndex, int32 JobIndex, const UStaticMesh* HandMesh);

	struct FDueEvent
	{
		const FCropoutClipEvent* Event = nullptr;
		FTransform MeshTransform;
	};

	TMap<uint32, FOutfit> Outfits;

	/** Events of this frame. A member only to keep the memory. */
	TArray<FDueEvent> DueEvents;

	FMassEntityQuery InstanceQuery;
};
