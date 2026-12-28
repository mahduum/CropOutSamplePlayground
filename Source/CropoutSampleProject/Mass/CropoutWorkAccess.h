#pragma once

// Who may work where, and who waits: work slots around trees, stones, crops, sites and the drop-off, and the waiting line.
//
//   SLOTS   FCropoutWorkSlotsFragment on the TARGET entity: a buffer of the slots taken right now, each a circle as large as a
//           villager. A villager fits if its circle can be squeezed between the others in the first row. Only there it can
//           work. Every slot has a facing, and whoever takes it is turned to it.
//             dynamic   found around the target when a villager comes, facing the target. Freed slots vanish.
//             authored  the Blueprint has UCropoutAccessPointComponents: exactly those, with their rotation, for good. Then no
//                       dynamic slot is ever made. Such types carry FCropoutAccessPointsFragment, so they are archetypes of
//                       their own.
//   LINE    FCropoutWaitLineFragment on the same entity: spots one behind the other. The first is in the second row, as near
//           as possible to where that villager came from. The next ones continue the line from the target through the
//           first spot, a little to the left or right, and bend where the ground ends.
//   TREE    the state Wait In Line of ST_VillagerMass: join the line, stand, go to Walk when a slot was given.
//   LINES   UCropoutWaitLineProcessor visits only targets with a line (FCropoutWaitLineTag): gives a free slot to the first
//           in line and lets the others move up, one after the other.
//
// THE BUFFER. Unity's DynamicBuffer<T> with an internal capacity is a TArray<T, TInlineAllocator<N>> in a fragment here: the
// first N elements lie in the chunk, more go to the heap. Mass wants fragments to be trivially copyable and has to be told that
// this one is not, on purpose (TMassFragmentTraits). It is safe: Mass moves entities between chunks bytewise, which such an
// array survives (it has no pointer to itself), and calls the destructor when the entity dies.
//
// Everything here runs on the game thread, like UCropoutWorldSubsystem.

#include "Mass/CropoutInteractableTypes.h"
#include "Mass/CropoutMassTypes.h"
#include "MassEntityQuery.h"
#include "MassEntityTypes.h"
#include "MassProcessor.h"
#include "MassSubsystemBase.h"
#include "StructUtils/SharedStruct.h"
#include "CropoutWorkAccess.generated.h"

class ANavigationData;
class UCropoutVillagerSubsystem;
class UCropoutWorldSubsystem;
class UMassSignalSubsystem;
class UNavigationSystemV1;
struct FCropoutPathRequestFragment;
struct FMassEntityManager;

/** Where to stand next to a target. */
USTRUCT()
struct FCropoutApproachSettings
{
	GENERATED_BODY()

	/** Measure Distance from the edge of the target's footprint (buildings) instead of its center (trees, crops). */
	UPROPERTY(EditAnywhere, Category = Parameter)
	bool bFromBounds = false;

	/** Of the first row. Where the target itself is in the way, the row is at its edge instead. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0", Units = "cm"))
	float Distance = 100.f;

	/** Directions tried when only asking whether the target can be reached. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "1", ClampMax = "32"))
	int32 NumDirections = 8;
};

// ---------------------------------------------------------------------------------------------------------------------
// On the target
// ---------------------------------------------------------------------------------------------------------------------

/** One place of a designer, relative to the target. */
USTRUCT()
struct FCropoutAccessPoint
{
	GENERATED_BODY()

	UPROPERTY()
	FVector Location = FVector::ZeroVector;

	/** Where the villager looks, degrees around Z. */
	UPROPERTY()
	float Yaw = 0.f;
};

/**
 * The places designers put into the Blueprint of a type, read once from its UCropoutAccessPointComponents. Shared by all
 * entities of the type (Unity: a BlobAssetReference or ISharedComponentData made by a Baker). Types without points do not have
 * it: "authored or dynamic" is a question to the archetype.
 */
USTRUCT()
struct FCropoutAccessPointsFragment : public FMassConstSharedFragment
{
	GENERATED_BODY()

	UPROPERTY()
	TArray<FCropoutAccessPoint> Points;
};

/** A place in the first row. World space, float: exact to a millimeter on this island. */
struct FCropoutWorkSlot
{
	/** Not set: free (authored slots only, dynamic ones are removed). */
	FMassEntityHandle Villager;
	FVector3f Location = FVector3f::ZeroVector;
	/** Where the villager looks while it works. Unit length. */
	FVector2f Facing = FVector2f(1.f, 0.f);
	/** Work is done, but the villager still stands here: free as soon as it has walked away. */
	bool bLeaving = false;
};

/** The buffer of work slots of a target. */
USTRUCT()
struct FCropoutWorkSlotsFragment : public FMassFragment
{
	GENERATED_BODY()

	static constexpr int32 InternalCapacity = 4;
	TArray<FCropoutWorkSlot, TInlineAllocator<InternalCapacity>> Slots;
	/** World time until which it is known that nothing fits any more. Saves NavMesh queries while many look for a target. */
	double FullUntil = 0.0;
};

template<>
struct TMassFragmentTraits<FCropoutWorkSlotsFragment> final
{
	enum { AuthorAcceptsItsNotTriviallyCopyable = true };
};

/** A place in the waiting line. */
struct FCropoutWaitSpot
{
	FMassEntityHandle Villager;
	/** Who was here last. The next one waits until it has left the circle. */
	FMassEntityHandle Leaver;
	FVector Location = FVector::ZeroVector;
	/** The same without the sideways variation: the line continues from here, so it does not drift. */
	FVector Anchor = FVector::ZeroVector;
	/** Away from the target, along the line. */
	FVector Direction = FVector::ForwardVector;
	/** World time at which the next one starts to walk here. 0: not decided yet. */
	double StartTime = 0.0;
};

/** The waiting line of a target. No internal capacity: few targets have one. */
USTRUCT()
struct FCropoutWaitLineFragment : public FMassFragment
{
	GENERATED_BODY()

	TArray<FCropoutWaitSpot> Spots;
	/** Villagers that have to wait here, but are still on the way to the line. */
	TArray<FMassEntityHandle> Approaching;
	/** Copied from the first one that waits, to find its slot. */
	FCropoutApproachSettings Approach;
	/** Looking for a slot costs NavMesh queries, so not every frame. */
	double NextTry = 0.0;
};

template<>
struct TMassFragmentTraits<FCropoutWaitLineFragment> final
{
	enum { AuthorAcceptsItsNotTriviallyCopyable = true };
};

/** Somebody waits here. */
USTRUCT()
struct FCropoutWaitLineTag : public FMassTag
{
	GENERATED_BODY()
};

/** An entity that only holds the slots and the line of a target that is still an actor (the town center). */
USTRUCT()
struct FCropoutActorSiteTag : public FMassTag
{
	GENERATED_BODY()
};

// ---------------------------------------------------------------------------------------------------------------------
// On the villager
// ---------------------------------------------------------------------------------------------------------------------

UENUM()
enum class ECropoutAccessState : uint8
{
	None,
	/** No slot was free: the tree goes to Wait In Line. */
	MustWait,
	/** Has a spot in the line. */
	InLine,
	/** Was first in line and got a slot: the tree goes to Walk. */
	Granted,
	/** On the way to its slot, or working there. */
	HasSlot
};

/** Could a villager start to work at a target now? */
enum class ECropoutSlotForecast : uint8
{
	/** A slot is free and nobody waits. */
	Free,
	/** It would have to wait. */
	Wait,
	/** No place at the target can be reached. */
	Unreachable
};

/** The villager's side: which target it has a slot or a spot at. The slots themselves are on the target. */
USTRUCT()
struct FCropoutAccessFragment : public FMassFragment
{
	GENERATED_BODY()

	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	FMassEntityHandle Site;

	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	ECropoutAccessState State = ECropoutAccessState::None;

	/** The slot, or the spot in the line. */
	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	FVector Place = FVector::ZeroVector;

	/** Where to look there. */
	UPROPERTY(VisibleAnywhere, Category = "Cropout")
	FVector Facing = FVector::ForwardVector;

	/** Has a place of its own that nobody may push it away from. */
	bool HasPlace() const { return OwnsSlot() || State == ECropoutAccessState::InLine; }
	bool OwnsSlot() const { return State == ECropoutAccessState::Granted || State == ECropoutAccessState::HasSlot; }
};

// ---------------------------------------------------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------------------------------------------------

/** Footprint of a target: an interactable entity or an actor. */
struct FCropoutTargetShape
{
	FVector Center = FVector::ZeroVector;
	FVector2D HalfSize = FVector2D::ZeroVector;
	float Yaw = 0.f;
	/** Bridge pieces: may only be approached from this side (towards the finished part). */
	TOptional<FVector> OnlyFrom;

	static bool Get(const UCropoutWorldSubsystem& World, const FCropoutTargetRef& Target, FCropoutTargetShape& Out);

	/** From the center to the edge of the footprint. */
	double GetEdge(const FVector& Direction) const;
};

/**
 * NavMesh queries for one villager. "Reachable" is answered by the NavMesh regions of UCropoutWorldSubsystem, which costs a
 * polygon lookup instead of a path search.
 */
struct FCropoutVillagerNav
{
	FCropoutVillagerNav(UWorld* World, const UCropoutWorldSubsystem& InRegions, const FVector& InLocation, float Radius, float Height);

	bool Project(const FVector& Point, FVector& OutPoint) const;
	bool ProjectReachable(const FVector& Point, FVector& OutPoint) const;
	/** ProjectReachable, but only if there is ground at Point itself, not somewhere near it. */
	bool IsReachableGround(const FVector& Point, FVector& OutPoint) const;
	/** A villager can walk straight from one point to the other. */
	bool HasStraightWay(const FVector& From, const FVector& To) const;
	/** Any reachable point at the target. */
	bool FindApproach(const FCropoutTargetShape& Target, const FCropoutApproachSettings& Settings, FVector& OutPoint) const;
	/** The point of the first row in Direction: at the row's distance, or at the edge of what stands there. */
	bool FindRowPoint(const FCropoutTargetShape& Target, const FCropoutApproachSettings& Settings, const FVector& Direction, FVector& OutPoint) const;

	const FVector& GetLocation() const { return Location; }

private:
	const UCropoutWorldSubsystem& Regions;
	UNavigationSystemV1* System = nullptr;
	const ANavigationData* Data = nullptr;
	FVector Location;
	FVector Start;
	FVector Extent;
};

// ---------------------------------------------------------------------------------------------------------------------
// Subsystem
// ---------------------------------------------------------------------------------------------------------------------

/** Gives out slots and spots. Called by the villager tasks and by UCropoutWaitLineProcessor. */
UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutWorkAccessSubsystem : public UMassTickableSubsystemBase
{
	GENERATED_BODY()

public:
	/**
	 * Gives Villager a slot at Target, or marks it MustWait. False without MustWait: there is no way to work there (target gone,
	 * nothing reachable). Who waits in line goes first: with a line, everybody else must wait.
	 */
	bool TakeSlot(FMassEntityHandle Villager, const FCropoutTargetRef& Target, const FCropoutApproachSettings& Approach);

	/**
	 * What TakeSlot would say, without taking anything. For villagers that look for a target.
	 * OutWaiting: how many are already waiting there or on the way to the line.
	 */
	ECropoutSlotForecast GetForecast(FMassEntityHandle Villager, const FCropoutTargetRef& Target, const FCropoutTargetShape& Shape,
		const FCropoutApproachSettings& Approach, const FCropoutVillagerNav& Nav, int32& OutWaiting);

	/** Where to walk to join the line of the villager's target: the last one in it, or the first spot. */
	bool FindLineEnd(FMassEntityHandle Villager, const FCropoutTargetRef& Target, const FCropoutApproachSettings& Approach, FVector& OutLocation);

	/** Puts Villager at the end of the line. Its spot is in its FCropoutAccessFragment. */
	bool JoinLine(FMassEntityHandle Villager, const FCropoutTargetRef& Target, const FCropoutApproachSettings& Approach);

	/** Gives back the villager's slot or spot, if it has one. The place stays blocked until it has walked away. */
	void Leave(FMassEntityHandle Villager);

	/** False if nobody can work there any more: removed, finished, or a crop that has to grow. */
	bool IsWorkable(const FCropoutTargetRef& Target) const;

	/** One step of the line of Site. See UCropoutWaitLineProcessor. */
	void UpdateLine(FMassEntityHandle Site, UMassSignalSubsystem& Signals);

	/** The designer's places of an actor class, as a shared fragment. Not set if it has none. */
	FConstSharedStruct FindAccessPoints(const UClass* ActorClass);

	/** Fills the buffer of a new entity with its authored slots, if its type has any. */
	static void InitializeSlots(const FMassEntityManager& EntityManager, FMassEntityHandle Site, const FTransform& Transform);

	/** For tests and debugging: every target with slots or a line, one per line of text. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Debug")
	FString DescribeSites() const;

	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	struct FActorSite
	{
		TWeakObjectPtr<AActor> Actor;
		FMassEntityHandle Entity;
	};

	FMassEntityManager* GetEntityManager() const;
	/** The entity that holds the slots of Target: itself, or the site of an actor. Not set until the next tick for a new actor. */
	FMassEntityHandle GetSite(const FCropoutTargetRef& Target);
	FCropoutTargetRef GetTarget(FMassEntityHandle Site) const;
	FCropoutVillagerNav MakeNav(const FMassEntityManager& EntityManager, FMassEntityHandle Villager) const;

	/** Drops slots whose villager is gone or has walked away. */
	void PruneSlots(const FMassEntityManager& EntityManager, FMassEntityHandle Site, FCropoutWorkSlotsFragment& Slots) const;
	struct FFoundSlot
	{
		FVector Place = FVector::ZeroVector;
		FVector Facing = FVector::ForwardVector;
		/** Index in the buffer for authored slots, INDEX_NONE for a new dynamic one. */
		int32 AuthoredIndex = INDEX_NONE;
	};

	/** Only looks. False with bOutFull: only other villagers are in the way. */
	bool SearchSlot(const FMassEntityManager& EntityManager, FMassEntityHandle Villager, FMassEntityHandle Site, const FCropoutTargetShape& Shape,
		const FCropoutApproachSettings& Approach, const FCropoutVillagerNav& Nav, FFoundSlot& OutSlot, bool& bOutFull) const;
	/** Looks and takes. */
	bool FindSlot(const FMassEntityManager& EntityManager, FMassEntityHandle Villager, FMassEntityHandle Site, const FCropoutTargetShape& Shape,
		const FCropoutApproachSettings& Approach, const FCropoutVillagerNav& Nav, bool& bOutFull);
	bool FindFirstSpot(FMassEntityHandle Villager, const FCropoutTargetShape& Shape, const FCropoutApproachSettings& Approach,
		const FCropoutWorkSlotsFragment& Slots, bool bAuthored, const FCropoutVillagerNav& Nav, FCropoutWaitSpot& OutSpot) const;
	bool FindNextSpot(FMassEntityHandle Villager, const FCropoutWaitLineFragment& Line, const FCropoutWorkSlotsFragment& Slots,
		const FCropoutVillagerNav& Nav, FCropoutWaitSpot& OutSpot) const;
	/** Sends a villager to its new spot. */
	void MoveToSpot(const FMassEntityManager& EntityManager, FMassEntityHandle Villager, FMassEntityHandle Site, const FCropoutWaitSpot& Spot) const;
	void SyncLineTag(FMassEntityHandle Site) const;
	void DrawDebug() const;

	TArray<FActorSite> ActorSites;
	TArray<TWeakObjectPtr<AActor>> PendingActors;
	TMap<TObjectKey<UClass>, FConstSharedStruct> AccessPointsByClass;
};

/** Moves the waiting lines on. Visits only targets that have one. */
UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutWaitLineProcessor : public UMassProcessor
{
	GENERATED_BODY()

public:
	UCropoutWaitLineProcessor();

protected:
	virtual void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
	virtual void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
	FMassEntityQuery LineQuery;
	/** Never iterated: tells Mass that the villagers' fragments are changed too, so nobody else uses them meanwhile. */
	FMassEntityQuery VillagerQuery;
};

/**
 * Keeps standing villagers on their slot or spot. The engine lets everybody who stands step aside for others (standing
 * avoidance): it moves a "ghost" away and the villager follows it. Good for idle ones, but who works or waits has a place.
 */
UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutHoldPlaceProcessor : public UMassProcessor
{
	GENERATED_BODY()

public:
	UCropoutHoldPlaceProcessor();

protected:
	virtual void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
	virtual void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
	FMassEntityQuery Query;
};
