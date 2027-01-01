#pragma once

// The world of the mutants: nest and tunnels. Keeps the tunnel network, lets it grow and shows it with ACropoutTunnelActor.
// The game mode calls StartGame when the island and the town center are there. Maps that are not listed in the mutant data
// asset have no underground.

#include "Mutants/CropoutLandMap.h"
#include "Mutants/CropoutTunnelNetwork.h"
#include "Mutants/CropoutTunnelTypes.h"
#include "Subsystems/WorldSubsystem.h"
#include "CropoutUndergroundSubsystem.generated.h"

class ACropoutTunnelActor;
class UCropoutMutantData;
class UCropoutSegmentSubsystem;
struct FCropoutTunnelTriangles;

UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutUndergroundSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	/** A new game: places a nest away from the town center and starts the first day. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Mutants")
	void StartNewGame(FVector TownCenter);

	/** Continues a saved game. Places a nest if the save has none, because it is older than the mutants. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Mutants")
	void LoadGame(FVector TownCenter, const FCropoutMutantRecord& Record);

	/** For saving. Returns Previous as long as the game has not started, so that saving early does not erase anything. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Mutants")
	FCropoutMutantRecord GetRecord(const FCropoutMutantRecord& Previous) const;

	/** Lets the mutants dig from the nearest tunnel towards Target, or as close to it as there is land. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Mutants")
	bool DigTowards(FVector Target);

	UFUNCTION(BlueprintPure, Category = "Cropout|Mutants")
	bool IsStarted() const { return Network.HasNest(); }

	UFUNCTION(BlueprintPure, Category = "Cropout|Mutants")
	int32 GetTunnelTriangleCount() const;

	/** Digs for this many seconds at once. For tests. */
	UFUNCTION(BlueprintCallable, Category = "Cropout|Mutants")
	void SkipDigging(float Seconds);

	const FCropoutTunnelNetwork& GetNetwork() const { return Network; }

	/** Fewer places are being dug at than the settings allow. */
	bool CanDigMore() const;

	/** How far the feet of someone who walks this far beside the middle are below the points of the network. */
	double GetFloorDepth(double ToTheSide) const;

	/** The ground straight above. */
	FVector GetGroundAbove(const FVector& Location) const;

	//~ The way up during an attack. Only the attack view shows it.
	void OpenHole(int32 Node, const FVector& Location);
	void CloseHole();
	const FCropoutTunnelHole& GetHole() const { return Hole; }

	/** Marks the tunnels for the attack view (custom depth). Off at all other times, so that nothing gives them away. */
	void SetMarkedForSenses(bool bMarked);

	//~ The tunnel mesh, for its distance field. Version 0: there is no mesh.
	int32 GetMeshVersion() const;
	void CollectTriangles(const FBox& Box, FCropoutTunnelTriangles& Out) const;

	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	bool BuildLandMap();
	/** A random place that is far enough from the town center, on the ground. Not set if there is no land. */
	TOptional<FVector> FindNestPlace(const FVector& TownCenter, int32 Seed) const;
	void PlaceNest(const FVector& TownCenter);
	/** With segments: makes points of the finished cells the mutants can reach. */
	void FollowSegments();
	void ShowTunnels();
	void Dig(float Seconds);
	void UpdateDebugView();

	/** Null in maps without mutants. */
	UPROPERTY(Transient)
	TObjectPtr<const UCropoutMutantData> Data;

	/** Weak: the level owns it and destroys it when it ends. None if the project settings want no tunnel mesh. */
	TWeakObjectPtr<ACropoutTunnelActor> TunnelActor;

	/** Null if the map has smooth tunnels. Then the network is dug here, otherwise it only repeats what is dug there. */
	UPROPERTY(Transient)
	TObjectPtr<UCropoutSegmentSubsystem> Segments;

	/** The point of the network for each cell of the segments. */
	TMap<int32, int32> CellNodes;

	FCropoutLandMap Land;
	FCropoutTunnelNetwork Network;
	FCropoutTunnelHole Hole;
	bool bMeshShownForDebug = false;
};
