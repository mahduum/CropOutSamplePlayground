#pragma once

// The tunnels of a level made of pieces: keeps the network, lets mutants and villagers dig, and knows the ways below ground.
// Started by UCropoutUndergroundSubsystem in maps whose mutant data has segments, otherwise it does nothing.
//
// Villagers reach an entrance over the NavMesh like any other work. From there on they follow points that come from here
// (CropoutSegmentVillagers.h), because the NavMesh ends at the surface.

#include "Mass/EntityHandle.h"
#include "Mutants/CropoutLandMap.h"
#include "Segments/CropoutSegmentPlanner.h"
#include "Subsystems/WorldSubsystem.h"
#include "CropoutSegmentSubsystem.generated.h"

class ACropoutSegmentActor;
class ACropoutTunnelEntrance;
class UCropoutSegmentData;
class UTextureRenderTarget2D;
struct FMassEntityManager;

/** A point of a way below ground. */
struct FCropoutSegmentPoint
{
	FVector Location = FVector::ZeroVector;
	/** The cell it belongs to. INDEX_NONE: on the surface, at an entrance. */
	int32 Cell = INDEX_NONE;
};

UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutSegmentSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	/** Shows the saved tunnels. If there are none, makes the chamber of the mutants at NestPlace, on the ground. */
	void Begin(const UCropoutSegmentData& InData, const FCropoutLandMap& InLand, const FCropoutSegmentRecord& Record, const TOptional<FVector>& NestPlace, float InMutantPiecesPerSecond);

	bool IsStarted() const { return Data != nullptr; }
	const UCropoutSegmentData* GetData() const { return Data; }
	const FCropoutSegmentNetwork& GetNetwork() const { return Network; }

	/** A chamber on the ground location would stay dry. */
	static bool IsNestDry(const UCropoutSegmentData& InData, const FCropoutLandMap& InLand, const FVector& Location);

	//~ Building

	FCropoutSegmentPlan Plan(const FCropoutSegmentDrawing& Drawing) const;
	bool Build(const FCropoutSegmentPlan& Plan);

	/** Draws and builds at once, for tests and Blueprints. From and To are cells, Z is the floor: 0 is the ground, -1 the first one below. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Tunnels")
	bool BuildRun(ECropoutSegmentKind Kind, FIntVector From, FIntVector To);

	/** The player may see the cell. */
	bool IsKnown(int32 Cell) const { return Known.IsValidIndex(Cell) && Known[Cell]; }

	//~ Mutants

	/** Plans corridors from the chamber to below Target. False if there is a tunnel already, or no way. */
	bool DigTowards(const FVector& Target);
	/** Places where mutants dig now. */
	int32 GetMutantDigs() const;
	/** Cells were finished. */
	FSimpleMulticastDelegate OnDug;

	//~ Villagers

	/**
	 * Reserves the nearest piece to dig for a villager and gives back the one it had.
	 * @param Cell  where it is
	 * @param bOnSurface  it stands outside at the entrance of Cell
	 */
	int32 Claim(FMassEntityHandle Villager, int32 Cell, bool bOnSurface);
	void Release(FMassEntityHandle Villager);
	/** There is something to dig that can be reached through this entrance, even if others have reserved it. */
	bool HasWork(int32 Entrance) const;
	/** One villager has worked on a piece for some time. */
	void Work(int32 Piece, float Seconds);

	/** Where the villager stands to dig the piece, and what it looks at. Dug from below ground only. */
	void GetDigPlace(FMassEntityHandle Villager, int32 Piece, FCropoutSegmentPoint& OutPlace, FVector& OutFace) const;

	/**
	 * Way for a villager. From.Cell INDEX_NONE: it is on the surface at Entrance. To INDEX_NONE: out to the surface.
	 * @return false if there is none
	 */
	bool FindWay(const FCropoutSegmentPoint& From, int32 Entrance, int32 To, TArray<FCropoutSegmentPoint>& OutPoints) const;
	/** On the NavMesh beside an entrance. */
	FVector GetExit(int32 Entrance) const;

	/** Takes a villager out of everything that belongs to the surface, or back. Done in the next tick, outside of Mass processing. */
	void SetBelowGround(FMassEntityHandle Villager, bool bBelow) { PendingMoves.Add(Villager, bBelow); }

	//~ Looking below ground, see UCropoutSegmentViewSubsystem

	/** Whether the tunnels are seen from the surface through the holes at the entrances. */
	void SetSeenThroughHoles(bool bSeen);

	/** The floor the player looks at, GroundFloor for the surface. */
	void SetViewFloor(int32 Floor);

	ACropoutSegmentActor* GetActor() const { return Actor.Get(); }

	/** For tests: digs everything that can be dug. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Tunnels")
	void DigEverything(ECropoutDigger Digger);

	/** For tests: pieces that are not dug yet. */
	UFUNCTION(BlueprintPure, Category = "Cropout|Tunnels")
	int32 GetNumUndug(ECropoutDigger Digger) const;

	UFUNCTION(BlueprintPure, Category = "Cropout|Tunnels")
	FCropoutSegmentRecord GetRecord() const { return Network.GetRecord(); }

	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	static bool IsFlooded(const UCropoutSegmentData& InData, const FCropoutLandMap& InLand, const FIntVector& Place);
	bool IsFreeForEntrance(const FIntVector& Place) const;
	FCropoutSegmentGround GetGround(ECropoutDigger Digger) const;
	void NoteChanged(int32 Cell);
	void DigMutants(float DeltaTime);
	/** After cells were added or finished: entrances, what is known, what is shown. */
	void UpdateAll();
	void UpdateEntrances();
	/** Writes where the ground is cut, see UCropoutSegmentData::HoleTarget. */
	void DrawHoles();
	/** The sea bed goes on below the island. Removes its stones and plants from the cells, for this game only. */
	void ClearFoliage(TConstArrayView<FBox> Cells) const;
	void MoveVillagers();
	int32 CountDiggers(int32 Piece) const;
	FMassEntityManager* GetEntityManager() const;

	/** Null in maps without segments. */
	UPROPERTY(Transient)
	TObjectPtr<const UCropoutSegmentData> Data;

	UPROPERTY(Transient)
	TObjectPtr<UTextureRenderTarget2D> HoleTarget;

	//~ Weak: the level owns them.
	TWeakObjectPtr<ACropoutSegmentActor> Actor;
	TMap<int32, TWeakObjectPtr<ACropoutTunnelEntrance>> Entrances;

	FCropoutLandMap Land;
	FCropoutSegmentNetwork Network;
	TBitArray<> Known;
	/** Which piece each villager digs. */
	TMap<FMassEntityHandle, int32> Claims;
	TSet<FMassEntityHandle> OnTheRight;
	TMap<FMassEntityHandle, bool> PendingMoves;
	float TimeToCheck = 0.f;
	float MutantPiecesPerSecond = 0.f;
	bool bDug = false;
	bool bHolesChanged = false;
	/** Cells without foliage, so that each is searched once. */
	TSet<int32> Cleared;
	bool bSeenThroughHoles = true;
	int32 ViewFloor = CropoutSegments::GroundFloor;
};
