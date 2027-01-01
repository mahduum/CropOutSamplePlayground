#pragma once

// A mutant as a Mass entity: its data, the trait for the entity config, and the processor that moves it. Behaviour is in
// CropoutMutantTasks (StateTree ST_Mutant), everything about all mutants together in CropoutMutantSubsystem.
//
// Mutants follow points: the tunnels, a hole, then the ground. They do not use the movement of the villagers, which needs a
// NavMesh under the feet. Nothing here is ever shown in the normal picture.

#include "Mass/EntityElementTypes.h"
#include "MassEntityQuery.h"
#include "MassEntityTraitBase.h"
#include "MassProcessor.h"
#include "Mutants/CropoutMutantTypes.h"
#include "CropoutMutantEntity.generated.h"

class UMassSignalSubsystem;

USTRUCT()
struct FCropoutMutantTag : public FMassTag
{
	GENERATED_BODY()
};

/** Where a mutant is. Decides how far it senses, and whether the attack view shows it. */
UENUM()
enum class ECropoutMutantPlace : uint8
{
	Nest,
	Tunnel,
	Surface
};

USTRUCT()
struct FCropoutMutantFragment : public FMassFragment
{
	GENERATED_BODY()

	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	ECropoutMutantPlace Place = ECropoutMutantPlace::Nest;

	/** Taking part in the attack that is going on. Set and cleared by UCropoutMutantSubsystem. */
	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	bool bRaiding = false;

	/** Position in the group: they leave the nest one after the other. */
	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	int32 RaidIndex = 0;

	/** The villager it is after. */
	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	FMassEntityHandle Target;

	/** Carries the villager described by Captive. */
	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	bool bCarrying = false;

	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	FCropoutVillagerRecord Captive;

	/** Looks of the captive, so that it keeps its hair. */
	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	int32 CaptiveSeed = 0;

	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	int32 AppearanceSeed = 0;
};

/** The points a mutant follows. */
USTRUCT()
struct FCropoutMutantPathFragment : public FMassFragment
{
	GENERATED_BODY()

	UPROPERTY()
	TArray<FVector> Points;

	/** The point it is walking to. */
	UPROPERTY()
	int32 Next = 0;

	/** On the line, without the step to the side. */
	UPROPERTY()
	FVector Location = FVector::ZeroVector;

	UPROPERTY()
	float Speed = 0.f;

	/** Stays this far to the right of the line, so that mutants coming the other way can pass. */
	UPROPERTY()
	float Lane = 0.f;

	/** Lane it has reached: it changes sideways slowly and not with a jump. */
	UPROPERTY()
	float CurrentLane = 0.f;

	/** Before it starts. */
	UPROPERTY()
	float Delay = 0.f;

	bool IsDone() const { return Next >= Points.Num(); }
	bool IsWalking() const { return !IsDone() && Delay <= 0.f; }

	/** Continues from where it is. */
	void Follow(TArray<FVector>&& InPoints, const float InSpeed, const float InLane, const float InDelay = 0.f)
	{
		Points = MoveTemp(InPoints);
		Next = 0;
		Speed = InSpeed;
		Lane = InLane;
		Delay = InDelay;
	}
};

// An array in a fragment: see "THE BUFFER" in CropoutWorkAccess.h.
template<>
struct TMassFragmentTraits<FCropoutMutantPathFragment> final
{
	enum { AuthorAcceptsItsNotTriviallyCopyable = true };
};

/** Settings shared by all mutants of one entity config. Edited on the Cropout Mutant trait. */
USTRUCT()
struct FCropoutMutantParameters : public FMassConstSharedFragment
{
	GENERATED_BODY()

	/** Size of a mutant. In a tunnel two of them pass side by side if the tunnel is wide enough. */
	UPROPERTY(EditAnywhere, Category = "Cropout|Mutant", meta = (ClampMin = "10", Units = "cm"))
	float Radius = 50.f;

	/** How fast it turns, in degrees per second. */
	UPROPERTY(EditAnywhere, Category = "Cropout|Mutant", meta = (ClampMin = "1"))
	float TurnSpeed = 540.f;
};

UCLASS(meta = (DisplayName = "Cropout Mutant"))
class CROPOUTSAMPLEPROJECT_API UCropoutMutantTrait : public UMassEntityTraitBase
{
	GENERATED_BODY()

protected:
	virtual void BuildTemplate(FMassEntityTemplateBuildContext& BuildContext, const UWorld& World) const override;

	UPROPERTY(EditAnywhere, Category = "Mutant", meta = (ShowOnlyInnerProperties))
	FCropoutMutantParameters Parameters;
};

/** Moves mutants along their points and wakes their StateTree at the end. */
UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutMutantMoveProcessor : public UMassProcessor
{
	GENERATED_BODY()

public:
	UCropoutMutantMoveProcessor();

protected:
	virtual void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
	virtual void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
	FMassEntityQuery MutantQuery;
};

/** Finds places where several villagers walk, and reports them to the mutants as noise. */
UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutFootstepProcessor : public UMassProcessor
{
	GENERATED_BODY()

public:
	UCropoutFootstepProcessor();

protected:
	virtual void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
	virtual void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
	FMassEntityQuery VillagerQuery;
};
