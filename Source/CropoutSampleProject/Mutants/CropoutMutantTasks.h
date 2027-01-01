#pragma once

// What a mutant does: nodes of the StateTree ST_Mutant. The order in the tree is Rest > Go To Hole > Hunt > Go Home > Rest.
// As with the villagers a tree only ticks when the entity is signalled, see CropoutVillagerTasks.h.

#include "MassStateTreeTypes.h"
#include "Mutants/CropoutMutantEntity.h"
#include "CropoutMutantTasks.generated.h"

class UCropoutMutantSubsystem;
struct FTransformFragment;

USTRUCT(meta = (Hidden))
struct FCropoutMutantTaskBase : public FMassStateTreeTaskBase
{
	GENERATED_BODY()

protected:
	virtual bool Link(FStateTreeLinker& Linker) override;
	virtual void GetDependencies(UE::MassBehavior::FStateTreeDependencyBuilder& Builder) const override;

	void WakeAfter(FStateTreeExecutionContext& Context, float Delay) const;

	/** Returns Status and makes sure that the tree is ticked again. */
	EStateTreeRunStatus Finish(FStateTreeExecutionContext& Context, EStateTreeRunStatus Status) const;

	/** Distance to the right of the line where two of its size pass each other. */
	float GetLane(FStateTreeExecutionContext& Context) const;

	TStateTreeExternalDataHandle<FCropoutMutantFragment> MutantHandle;
	TStateTreeExternalDataHandle<FCropoutMutantPathFragment> PathHandle;
	TStateTreeExternalDataHandle<FTransformFragment> TransformHandle;
	TStateTreeExternalDataHandle<FCropoutMutantParameters> ParametersHandle;
	TStateTreeExternalDataHandle<UMassSignalSubsystem> SignalSubsystemHandle;
	TStateTreeExternalDataHandle<UCropoutMutantSubsystem> MutantSubsystemHandle;
};

USTRUCT()
struct FCropoutMutantRestInstanceData
{
	GENERATED_BODY()
};

/** In the nest. Succeeds when the mutant is called to an attack. */
USTRUCT(meta = (DisplayName = "Cropout Mutant Rest"))
struct FCropoutMutantRestTask : public FCropoutMutantTaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FCropoutMutantRestInstanceData;

protected:
	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, float DeltaTime) const override;
};

USTRUCT()
struct FCropoutMutantGoToHoleInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "10", Units = "cm/s"))
	float Speed = 350.f;

	/** Time between two mutants leaving the nest. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0", Units = "s"))
	float Spacing = 0.7f;
};

/** From the nest through the tunnels and up through the hole. */
USTRUCT(meta = (DisplayName = "Cropout Mutant Go To Hole"))
struct FCropoutMutantGoToHoleTask : public FCropoutMutantTaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FCropoutMutantGoToHoleInstanceData;

protected:
	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, float DeltaTime) const override;
};

USTRUCT()
struct FCropoutMutantHuntInstanceData
{
	GENERATED_BODY()

	/** Faster than a walking villager (300 cm/s), or it never catches one. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "10", Units = "cm/s"))
	float Speed = 450.f;

	/** Close enough to grab the villager. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "10", Units = "cm"))
	float GrabDistance = 110.f;

	/** How often it looks where the villager has gone. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.05", Units = "s"))
	float LookInterval = 0.25f;

	/** Path is searched again when the villager has gone this far. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "10", Units = "cm"))
	float RepathDistance = 100.f;

	UPROPERTY()
	float TimeLeft = 0.f;

	/** Where the villager was when the path was made. */
	UPROPERTY()
	FVector PathEnd = FVector::ZeroVector;
};

/** Runs after the nearest villager and grabs it. Succeeds with a villager, fails when there is none or the time is up. */
USTRUCT(meta = (DisplayName = "Cropout Mutant Hunt"))
struct FCropoutMutantHuntTask : public FCropoutMutantTaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FCropoutMutantHuntInstanceData;

protected:
	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, float DeltaTime) const override;
	virtual void ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
};

USTRUCT()
struct FCropoutMutantGoHomeInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "10", Units = "cm/s"))
	float Speed = 350.f;

	/** In the tunnel. Before that it is on its way to the hole. */
	UPROPERTY()
	bool bInTunnel = false;
};

/** Back to the hole and to the nest, with or without a villager. */
USTRUCT(meta = (DisplayName = "Cropout Mutant Go Home"))
struct FCropoutMutantGoHomeTask : public FCropoutMutantTaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FCropoutMutantGoHomeInstanceData;

protected:
	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, float DeltaTime) const override;
};
