#pragma once

// Villagers below ground. Steering, avoidance and the NavMesh only know the surface, so a villager that goes down an entrance
// gets a tag that takes it out of them, and follows points instead, like the mutants do.

#include "Mass/CropoutVillagerTasks.h"
#include "MassProcessor.h"
#include "Segments/CropoutSegmentSubsystem.h"
#include "CropoutSegmentVillagers.generated.h"

/** From the first step towards the ladder until it stands on the NavMesh again. */
USTRUCT()
struct FCropoutBelowGroundTag : public FMassTag
{
	GENERATED_BODY()
};

/** Where a villager is below ground and where it goes. */
USTRUCT()
struct FCropoutBelowGroundFragment : public FMassFragment
{
	GENERATED_BODY()

	/** Set at once, the tag follows when Mass allows it. */
	UPROPERTY()
	bool bBelow = false;

	/** The entrance it came in through. */
	UPROPERTY()
	int32 Entrance = INDEX_NONE;

	/** Where it would stand on the surface: used when the game is saved meanwhile. */
	UPROPERTY()
	FVector Surface = FVector::ZeroVector;

	/** The last point it has reached. New ways begin there, so that it never cuts through the earth. */
	FCropoutSegmentPoint Last;
	TArray<FCropoutSegmentPoint> Points;
	int32 Next = 0;

	/** Looks there while it stands. */
	UPROPERTY()
	FVector Facing = FVector::ForwardVector;

	UPROPERTY()
	float WalkSpeed = 0.f;

	UPROPERTY()
	float ClimbSpeed = 0.f;

	bool IsWalking() const { return Next < Points.Num(); }
	void Follow(TArray<FCropoutSegmentPoint>&& InPoints) { Points = MoveTemp(InPoints); Next = 0; }
};

// An array in a fragment: see "THE BUFFER" in CropoutWorkAccess.h.
template<>
struct TMassFragmentTraits<FCropoutBelowGroundFragment> final
{
	enum { AuthorAcceptsItsNotTriviallyCopyable = true };
};

/**
 * Moves villagers below ground along their points and wakes their StateTree at the end.
 * They queue at shafts: in the same direction they climb one above the other, and against it only when the shaft is free.
 */
UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutBelowGroundMoveProcessor : public UMassProcessor
{
	GENERATED_BODY()

public:
	UCropoutBelowGroundMoveProcessor();

protected:
	virtual void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
	virtual void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
	/** Someone on the ladders of a shaft or on the way to them. */
	struct FClimber
	{
		FMassEntityHandle Entity;
		FVector Location = FVector::ZeroVector;
		/** Sideways from here to the ladder. */
		double ToLadder = 0.0;
		/** How far along the way through the whole shaft, the same scale for all who climb in this direction. */
		double Along = 0.0;
		bool bDown = false;
		/** Has begun to climb and is let through to its floor. Everybody else waits for it if needed. */
		bool bInside = false;
	};

	/**
	 * Brings ShaftQueues up to date: who has left a shaft, was given another way or no longer exists is out, who comes near
	 * one is added at the end.
	 */
	void UpdateShaftQueues(FMassExecutionContext& Context);

	/**
	 * Finds out who has to stand still so that nobody climbs into another one.
	 *
	 * A shaft is used in one direction at a time. The first in the queue decides which; if others are still climbing against it,
	 * nobody else goes in, and it is its turn when they are out. In the same direction everybody keeps behind the one in front.
	 * There is always one who can go on: the one farthest along of those inside, or of those who are let in when it is empty.
	 */
	void UpdateWaiting();

	FMassEntityQuery VillagerQuery;

	/**
	 * By the X and Y of the shaft, in the order in which they came. All floors together: the end of one ladder is the beginning
	 * of the next.
	 */
	TMap<FIntPoint, TArray<FClimber>> ShaftQueues;
	TSet<FMassEntityHandle> Waiting;
};

USTRUCT()
struct FCropoutBelowGroundConditionInstanceData
{
	GENERATED_BODY()
};

/** The villager is in the tunnels, or on the way down or up. */
USTRUCT(meta = (DisplayName = "Cropout Is Below Ground"))
struct FCropoutBelowGroundCondition : public FMassStateTreeConditionBase
{
	GENERATED_BODY()

	using FInstanceDataType = FCropoutBelowGroundConditionInstanceData;

protected:
	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual bool Link(FStateTreeLinker& Linker) override;
	virtual void GetDependencies(UE::MassBehavior::FStateTreeDependencyBuilder& Builder) const override;
	virtual bool TestCondition(FStateTreeExecutionContext& Context) const override;

	TStateTreeExternalDataHandle<FCropoutBelowGroundFragment> BelowHandle;
};

UENUM()
enum class ECropoutDigStep : uint8
{
	/** Everything nearby is being dug by others. */
	Waiting,
	Walking,
	Digging,
	Leaving
};

USTRUCT()
struct FCropoutDigInstanceData
{
	GENERATED_BODY()

	/** Time between two steps of work. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.1", Units = "s"))
	float StepInterval = 1.f;

	/** How loud digging is: an entry of Work Radius in the mutant data. */
	UPROPERTY(EditAnywhere, Category = Parameter)
	FName NoiseLabel = TEXT("Dig");

	/** Job of those who dig. Everyone else who is below ground comes up. */
	UPROPERTY(EditAnywhere, Category = Parameter)
	FName Job = TEXT("Dig");

	UPROPERTY()
	ECropoutDigStep Step = ECropoutDigStep::Waiting;

	UPROPERTY()
	int32 Piece = INDEX_NONE;

	UPROPERTY()
	float Remaining = 0.f;
};

/**
 * Digs tunnels: goes down the entrance that is the work target, digs piece after piece as long as there is something to dig,
 * and comes up again. The first piece of a shaft is dug from the surface. Also used to bring a villager up that got another
 * job meanwhile. Succeeds on the surface.
 */
USTRUCT(meta = (DisplayName = "Cropout Dig Tunnels"))
struct FCropoutDigTask : public FCropoutVillagerTaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FCropoutDigInstanceData;

protected:
	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual bool Link(FStateTreeLinker& Linker) override;
	virtual void GetDependencies(UE::MassBehavior::FStateTreeDependencyBuilder& Builder) const override;
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const override;
	virtual void ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;

	/** Chooses what to do next. */
	EStateTreeRunStatus Decide(FStateTreeExecutionContext& Context) const;
	void StartStep(FStateTreeExecutionContext& Context) const;

	TStateTreeExternalDataHandle<FCropoutBelowGroundFragment> BelowHandle;
};
