#include "Mass/CropoutInstancedAnimation.h"
#include "Animation/AnimNotifies/AnimNotify_PlaySound.h"
#include "Animation/AnimSequence.h"
#include "Animation/Skeleton.h"
#include "AnimNotify_PlayNiagaraEffect.h"
#include "AnimToTextureDataAsset.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Kismet/GameplayStatics.h"
#include "Mass/EntityFragments.h"
#include "MassCommonTypes.h"
#include "MassEntityTemplateRegistry.h"
#include "MassEntityUtils.h"
#include "MassExecutionContext.h"
#include "MassNavigationFragments.h"
#include "MassRepresentationFragments.h"
#include "MassRepresentationSubsystem.h"
#include "MassUpdateISMProcessor.h"
#include "NiagaraFunctionLibrary.h"
#include "NiagaraSystem.h"

namespace
{
	/**
	 * Custom data of one instance, in the order the material reads it. The first four belong to the AnimToTexture material
	 * functions, the rest to the M_VillagerInstanced materials. Only floats, Mass copies this as a plain array.
	 */
	struct FVillagerInstanceData
	{
		float TimeOffset = 0.f;
		float PlayRate = 1.f;
		float StartFrame = 0.f;
		float EndFrame = 0.f;
		float SkinRandom = 0.f;
		float OutfitShift = 0.f;
		float HairRange = 0.f;
	};

	/** Where a bone is at one moment of a clip, relative to the mesh component. */
	FTransform GetBoneTransform(const UAnimSequence& Sequence, const FName BoneName, const float Time)
	{
		FTransform Result = FTransform::Identity;
		if (const USkeleton* Skeleton = Sequence.GetSkeleton())
		{
			const FReferenceSkeleton& Bones = Skeleton->GetReferenceSkeleton();
			for (int32 Bone = Bones.FindBoneIndex(BoneName); Bone != INDEX_NONE; Bone = Bones.GetParentIndex(Bone))
			{
				FTransform Local;
				Sequence.GetBoneTransform(Local, FSkeletonPoseBoneIndex(Bone), FAnimExtractContext(static_cast<double>(Time)), false);
				Result *= Local;
			}
		}
		return Result;
	}

	void CollectEvents(const UAnimSequence& Sequence, TArray<FCropoutClipEvent>& OutEvents)
	{
		for (const FAnimNotifyEvent& Notify : Sequence.Notifies)
		{
			FCropoutClipEvent Event;
			Event.Time = Notify.GetTriggerTime();
			if (const UAnimNotify_PlaySound* PlaySound = Cast<UAnimNotify_PlaySound>(Notify.Notify))
			{
				Event.Sound = PlaySound->Sound;
				Event.Volume = PlaySound->VolumeMultiplier;
				Event.Pitch = PlaySound->PitchMultiplier;
			}
			else if (const UAnimNotify_PlayNiagaraEffect* PlayEffect = Cast<UAnimNotify_PlayNiagaraEffect>(Notify.Notify))
			{
				Event.Effect = PlayEffect->Template;
				Event.EffectTransform = FTransform(PlayEffect->RotationOffset, PlayEffect->LocationOffset, PlayEffect->Scale)
					* GetBoneTransform(Sequence, PlayEffect->SocketName, Event.Time);
			}
			if (Event.Sound || Event.Effect)
			{
				OutEvents.Add(Event);
			}
		}
	}
}

int32 FCropoutInstancedLooks::FindJob(const FName Job) const
{
	return Jobs.IndexOfByPredicate([Job](const FCropoutBakedJob& Entry) { return Entry.Job == Job; });
}

UCropoutSilhouetteInstancesComponent::UCropoutSilhouetteInstancesComponent()
{
	bRenderCustomDepth = true;
}

UCropoutAccessoryInstancesComponent::UCropoutAccessoryInstancesComponent()
{
	CustomDepthStencilValue = 1;
}

const FCropoutBakedClip& FCropoutInstancedLooks::SelectClip(const int32 JobIndex, const FCropoutVillagerFragment& Villager,
	const ECropoutVillagerAction Action, const bool bMoving) const
{
	if (Action == ECropoutVillagerAction::Work && Jobs.IsValidIndex(JobIndex) && Jobs[JobIndex].Work.IsValid())
	{
		return Jobs[JobIndex].Work;
	}
	if (Action == ECropoutVillagerAction::Deliver && Deliver.IsValid())
	{
		return Deliver;
	}
	if (bMoving)
	{
		return Villager.CarriedQuantity > 0 && Carry.IsValid() ? Carry : Walk;
	}
	return Idle;
}

FCropoutBakedClip UCropoutInstancedAnimationTrait::FindClip(const UAnimSequence* Sequence) const
{
	FCropoutBakedClip Clip;
	Clip.Sequence = const_cast<UAnimSequence*>(Sequence);
	const int32 Index = BakedAnimations && Sequence ? BakedAnimations->GetIndexFromAnimSequence(Sequence) : INDEX_NONE;
	if (BakedAnimations && BakedAnimations->Animations.IsValidIndex(Index) && BakedAnimations->SampleRate > 0.f)
	{
		const FAnimToTextureAnimInfo& Info = BakedAnimations->Animations[Index];
		Clip.StartFrame = Info.StartFrame;
		Clip.EndFrame = Info.EndFrame;
		Clip.Length = (Info.EndFrame - Info.StartFrame + 1) / BakedAnimations->SampleRate;
		CollectEvents(*Sequence, Clip.Events);
	}
	else
	{
		UE_LOG(LogCropoutMass, Warning, TEXT("%s: animation %s is not in the bake %s"), *GetPathName(), *GetNameSafe(Sequence), *GetNameSafe(BakedAnimations));
	}
	return Clip;
}

void UCropoutInstancedAnimationTrait::BuildTemplate(FMassEntityTemplateBuildContext& BuildContext, const UWorld& World) const
{
	BuildContext.RequireFragment<FMassRepresentationFragment>();
	BuildContext.RequireFragment<FCropoutVillagerFragment>();
	BuildContext.AddFragment<FCropoutInstancedAnimationFragment>();

	FCropoutInstancedLooks Looks;
	Looks.Idle = FindClip(Idle);
	Looks.Walk = FindClip(Walk);
	Looks.Carry = FindClip(Carry);
	Looks.Deliver = FindClip(Deliver);
	Looks.Hair = Hair;
	Looks.CarriedLoad = CarriedLoad;
	Looks.AccessoryComponentClass = AccessoryComponentClass;
	Looks.LastLODWithEffects = LastLODWithEffects;
	for (const TPair<FName, FCropoutInstancedJobLook>& Entry : Jobs)
	{
		Looks.Jobs.Add({Entry.Key, FindClip(Entry.Value.WorkAnimation), Entry.Value.Hat, Entry.Value.Tool});
	}

	FMassEntityManager& EntityManager = UE::Mass::Utils::GetEntityManagerChecked(World);
	BuildContext.AddConstSharedFragment(EntityManager.GetOrCreateConstSharedFragment(Looks));
}

UCropoutInstancedAnimationProcessor::UCropoutInstancedAnimationProcessor()
	: InstanceQuery(*this)
{
	ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::Client | EProcessorExecutionFlags::Standalone);
	ExecutionOrder.ExecuteAfter.Add(UE::Mass::ProcessorGroupNames::Representation);
	// Mass collects transforms and custom data in two separate lists and pairs them by position. The engine processor
	// that adds the transforms also overwrites PrevLODSignificance, which decides about the number of entries. Running
	// before it, with the same filter, adds exactly one set of custom data for each transform.
	ExecutionOrder.ExecuteBefore.Add(UMassUpdateISMProcessor::StaticClass()->GetFName());
	bRequiresGameThreadExecution = true; // the representation subsystem may only be used there
}

void UCropoutInstancedAnimationProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager)
{
	InstanceQuery.AddRequirement<FMassRepresentationFragment>(EMassFragmentAccess::ReadWrite);
	InstanceQuery.AddRequirement<FMassRepresentationLODFragment>(EMassFragmentAccess::ReadOnly);
	InstanceQuery.AddRequirement<FTransformFragment>(EMassFragmentAccess::ReadOnly);
	InstanceQuery.AddRequirement<FMassMoveTargetFragment>(EMassFragmentAccess::ReadOnly);
	InstanceQuery.AddRequirement<FCropoutVillagerFragment>(EMassFragmentAccess::ReadOnly);
	InstanceQuery.AddRequirement<FCropoutVillagerVisualFragment>(EMassFragmentAccess::ReadOnly);
	InstanceQuery.AddRequirement<FCropoutInstancedAnimationFragment>(EMassFragmentAccess::ReadWrite);
	InstanceQuery.AddConstSharedRequirement<FCropoutInstancedLooks>();
	InstanceQuery.AddSharedRequirement<FMassRepresentationSubsystemSharedFragment>(EMassFragmentAccess::ReadWrite);
	InstanceQuery.AddSubsystemRequirement<UMassRepresentationSubsystem>(EMassFragmentAccess::ReadWrite);
	InstanceQuery.AddChunkRequirement<FMassVisualizationChunkFragment>(EMassFragmentAccess::ReadOnly);
	InstanceQuery.SetChunkFilter(&FMassVisualizationChunkFragment::AreAnyEntitiesVisibleInChunk);
	InstanceQuery.AddTagRequirement<FMassStaticRepresentationTag>(EMassFragmentPresence::None);
}

FStaticMeshInstanceVisualizationDescHandle UCropoutInstancedAnimationProcessor::FindOutfit(UMassRepresentationSubsystem& Subsystem,
	const FCropoutInstancedLooks& Looks, const int32 BodyDesc, const int32 HairIndex, const int32 JobIndex, const UStaticMesh* HandMesh)
{
	uint32 Key = HashCombine(GetTypeHash(BodyDesc), GetTypeHash(HairIndex));
	Key = HashCombine(HashCombine(Key, GetTypeHash(JobIndex)), GetTypeHash(HandMesh));
	if (const FOutfit* Known = Outfits.Find(Key))
	{
		return Known->CreatedFrame < GFrameCounter ? Known->Desc : FStaticMeshInstanceVisualizationDescHandle();
	}

	// The parts take the placement and shadow settings of the body, they were baked relative to the same origin.
	FStaticMeshInstanceVisualizationDesc Desc = Subsystem.GetMutableInstancedStaticMeshInfos()[BodyDesc].GetDesc();
	const FMassStaticMeshInstanceVisualizationMeshDesc Body = Desc.Meshes[0];
	auto AddPart = [&Desc, &Body](const UStaticMesh* Mesh, const TSubclassOf<UInstancedStaticMeshComponent> ComponentClass)
	{
		if (Mesh)
		{
			FMassStaticMeshInstanceVisualizationMeshDesc Part = Body;
			Part.Mesh = const_cast<UStaticMesh*>(Mesh);
			Part.MaterialOverrides.Reset();
			Part.ISMComponentClass = ComponentClass ? ComponentClass : Body.ISMComponentClass;
			Desc.Meshes.Add(Part);
		}
	};
	AddPart(Looks.Hair.IsValidIndex(HairIndex) ? Looks.Hair[HairIndex] : nullptr, Body.ISMComponentClass);
	AddPart(Looks.Jobs.IsValidIndex(JobIndex) ? Looks.Jobs[JobIndex].Hat : nullptr, Looks.AccessoryComponentClass);
	AddPart(HandMesh, Looks.AccessoryComponentClass);
	Outfits.Add(Key, {Subsystem.FindOrAddStaticMeshDesc(Desc), GFrameCounter});
	return FStaticMeshInstanceVisualizationDescHandle();
}

void UCropoutInstancedAnimationProcessor::Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context)
{
	const UWorld* World = EntityManager.GetWorld();
	if (!World)
	{
		return;
	}
	// The material animates with the game time, so the same clock is used here.
	const float Now = World->GetTimeSeconds();
	const float DeltaTime = World->GetDeltaSeconds();
	DueEvents.Reset();

	InstanceQuery.ForEachEntityChunk(Context, [this, Now, DeltaTime](FMassExecutionContext& ChunkContext)
	{
		UMassRepresentationSubsystem* Subsystem = ChunkContext.GetMutableSharedFragment<FMassRepresentationSubsystemSharedFragment>().GetRepresentationSubsystem();
		if (!Subsystem)
		{
			return;
		}
		const FCropoutInstancedLooks& Looks = ChunkContext.GetConstSharedFragment<FCropoutInstancedLooks>();
		const TArrayView<FMassRepresentationFragment> Representations = ChunkContext.GetMutableFragmentView<FMassRepresentationFragment>();
		const TConstArrayView<FMassRepresentationLODFragment> LODs = ChunkContext.GetFragmentView<FMassRepresentationLODFragment>();
		const TConstArrayView<FTransformFragment> Transforms = ChunkContext.GetFragmentView<FTransformFragment>();
		const TConstArrayView<FMassMoveTargetFragment> MoveTargets = ChunkContext.GetFragmentView<FMassMoveTargetFragment>();
		const TConstArrayView<FCropoutVillagerFragment> Villagers = ChunkContext.GetFragmentView<FCropoutVillagerFragment>();
		const TConstArrayView<FCropoutVillagerVisualFragment> Visuals = ChunkContext.GetFragmentView<FCropoutVillagerVisualFragment>();
		const TArrayView<FCropoutInstancedAnimationFragment> Animations = ChunkContext.GetMutableFragmentView<FCropoutInstancedAnimationFragment>();

		for (FMassExecutionContext::FEntityIterator It = ChunkContext.CreateEntityIterator(); It; ++It)
		{
			FMassRepresentationFragment& Representation = Representations[It];
			const bool bAvatar = Representation.CurrentRepresentation == EMassRepresentationType::HighResSpawnedActor
				|| Representation.CurrentRepresentation == EMassRepresentationType::LowResSpawnedActor;
			const bool bInstance = Representation.CurrentRepresentation == EMassRepresentationType::StaticMeshInstance;
			if (!Representation.StaticMeshDescHandle.IsValid() || (!bAvatar && !bInstance))
			{
				continue;
			}

			FCropoutInstancedAnimationFragment& Animation = Animations[It];
			if (Animation.BodyDesc == INDEX_NONE)
			{
				Animation.BodyDesc = Representation.StaticMeshDescHandle.ToIndex();
			}

			const FCropoutVillagerFragment& Villager = Villagers[It];
			const ECropoutVillagerAction Action = Visuals[It].Action;
			const int32 JobIndex = Looks.FindJob(Villager.Job);
			const bool bMoving = MoveTargets[It].GetCurrentAction() == EMassMovementAction::Move;
			const FCropoutBakedClip& Clip = Looks.SelectClip(JobIndex, Villager, Action, bMoving);
			// The same random numbers as BP_VillagerAvatar.OnVillagerAssigned, so a villager keeps its looks when it becomes an
			// avatar. The Blueprint creates the stream anew for every number, that is why all of them are the first one.
			const int32 Seed = Visuals[It].AppearanceSeed;
			const float Random = FRandomStream(Seed).FRand();
			const int32 HairIndex = Looks.Hair.IsEmpty() ? INDEX_NONE : FRandomStream(Seed).RandRange(0, Looks.Hair.Num() - 1);

			if (Clip.IsValid())
			{
				// The last baked frame is shown as long as all others, which makes the baked loop one frame longer.
				const float AvatarLength = Clip.Sequence->GetPlayLength();
				if (Animation.Clip != Clip.Sequence || (bAvatar && !Animation.bAvatar))
				{
					// An avatar always begins a clip at its first frame. Instances that walk or idle must not move in step.
					const bool bSpread = bInstance && Action == ECropoutVillagerAction::None;
					Animation.ClipStartTime = Now - (bSpread ? Random * Clip.Length : 0.f);
				}
				else if (bInstance && Animation.bAvatar)
				{
					// The avatar became an instance: go on at the same frame.
					Animation.ClipStartTime = Now - FMath::Fmod(Now - Animation.ClipStartTime, AvatarLength);
				}
				Animation.Clip = Clip.Sequence;
				Animation.bAvatar = bAvatar;

				if (LODs[It].LOD <= Looks.LastLODWithEffects)
				{
					const float LoopLength = bAvatar ? AvatarLength : Clip.Length;
					const float Played = Now - Animation.ClipStartTime;
					for (const FCropoutClipEvent& Event : Clip.Events)
					{
						// How many times the moment has passed, now and one frame ago.
						const int32 Passed = FMath::FloorToInt32((Played - Event.Time) / LoopLength);
						const bool bDue = Passed > FMath::FloorToInt32((Played - DeltaTime - Event.Time) / LoopLength);
						if (bDue && Passed >= 0 && (Passed == 0 || Clip.Sequence->bLoop))
						{
							const FTransform& Mesh = Subsystem->GetMutableInstancedStaticMeshInfos()[Animation.BodyDesc].GetDesc().Meshes[0].LocalTransform;
							DueEvents.Add({&Event, Mesh * Transforms[It].GetTransform()});
						}
					}
				}
			}
			if (bAvatar)
			{
				continue; // it dresses and animates itself
			}

			const UStaticMesh* HandMesh = nullptr;
			if (Action == ECropoutVillagerAction::Work)
			{
				HandMesh = Looks.Jobs.IsValidIndex(JobIndex) ? Looks.Jobs[JobIndex].Tool : nullptr;
			}
			else if (Villager.CarriedQuantity > 0)
			{
				HandMesh = Looks.CarriedLoad;
			}
			const FStaticMeshInstanceVisualizationDescHandle Outfit = FindOutfit(*Subsystem, Looks, Animation.BodyDesc, HairIndex, JobIndex, HandMesh);
			if (Outfit.IsValid())
			{
				// Instances that are not sent under the old description in this frame are removed by Mass.
				Representation.StaticMeshDescHandle = Outfit;
			}

			FVillagerInstanceData Data;
			Data.StartFrame = Clip.StartFrame;
			Data.EndFrame = Clip.EndFrame;
			Data.SkinRandom = Random;
			Data.OutfitShift = Random;
			Data.HairRange = Random;
			if (Clip.IsValid())
			{
				// The material plays frame (time + offset) modulo length and needs an offset >= 0.
				Data.TimeOffset = Clip.Length - FMath::Fmod(Animation.ClipStartTime, Clip.Length);
			}
			// Not kept in a variable: registering an outfit may move the array.
			FMassInstancedStaticMeshInfoArrayView MeshInfos = Subsystem->GetMutableInstancedStaticMeshInfos();
			MeshInfos[Representation.StaticMeshDescHandle.ToIndex()].AddBatchedCustomData(Data, LODs[It].LODSignificance, Representation.PrevLODSignificance);
		}
	});

	// After the loop: starting an effect creates components, which should not happen while fragments are being read.
	for (const FDueEvent& Due : DueEvents)
	{
		const FCropoutClipEvent& Event = *Due.Event;
		if (Event.Sound)
		{
			UGameplayStatics::PlaySoundAtLocation(World, Event.Sound, Due.MeshTransform.GetLocation(), Event.Volume, Event.Pitch);
		}
		if (Event.Effect)
		{
			const FTransform Where = Event.EffectTransform * Due.MeshTransform;
			UNiagaraFunctionLibrary::SpawnSystemAtLocation(World, Event.Effect, Where.GetLocation(), Where.Rotator(), Where.GetScale3D(),
				true, true, ENCPoolMethod::AutoRelease);
		}
	}
}
