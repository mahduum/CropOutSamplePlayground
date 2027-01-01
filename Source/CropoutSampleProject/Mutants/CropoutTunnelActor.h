#pragma once

#include "GameFramework/Actor.h"
#include "CropoutTunnelActor.generated.h"

class FCropoutSegmentNetwork;
class FCropoutTunnelNetwork;
class UDynamicMesh;
class UDynamicMeshComponent;
class UMaterialInterface;
struct FCropoutTunnelDig;
struct FCropoutTunnelSettings;
struct FCropoutTunnelTriangles;

/**
 * The shape of the tunnels, made with Geometry Script: a circle swept along the points, with spheres where tunnels meet or end.
 * Texture coordinate V is the distance to the nest in meters.
 *
 * Never part of the normal picture, without collision, shadow or influence on the NavMesh. Spawned by
 * UCropoutUndergroundSubsystem.
 */
UCLASS(NotBlueprintable, Transient)
class CROPOUTSAMPLEPROJECT_API ACropoutTunnelActor : public AActor
{
	GENERATED_BODY()

public:
	ACropoutTunnelActor();

	void SetMaterial(UMaterialInterface* Material);

	/** Builds everything new: at the start and after loading. */
	void Rebuild(const FCropoutTunnelNetwork& Network, const FCropoutTunnelSettings& Settings);

	/** Builds only the tunnels that are being dug. */
	void UpdateGrowing(const FCropoutTunnelNetwork& Network, const FCropoutTunnelSettings& Settings);

	/** Rooms with flat floors, walls and ceilings instead of tubes, for tunnels made of pieces. */
	void SetFlat(const FCropoutSegmentNetwork& Segments, const TMap<int32, int32>& CellNodes, const FCropoutTunnelNetwork& Network);

	/** Adds a tunnel whose digging has ended to the finished ones. */
	void AddFinished(const FCropoutTunnelNetwork& Network, const FCropoutTunnelDig& Dig, const FCropoutTunnelSettings& Settings);

	/** The way up to the surface, only during an attack. */
	void SetHole(const FVector& From, const FVector& To, const FCropoutTunnelSettings& Settings);
	void ClearHole();

	/** Draws the tunnels into custom depth with their layer (CropoutSenses.h). */
	void SetMarkedForSenses(bool bMarked);

	/** For debugging only: shows the tunnels in the normal picture. */
	void SetShownInMainPass(bool bShown);

	int32 GetTriangleCount() const;

	/** Everything that touches Box. */
	void CollectTriangles(const FBox& Box, FCropoutTunnelTriangles& Out) const;

	/** Changes with every change of the mesh. */
	int32 GetMeshVersion() const { return MeshVersion; }

private:
	UDynamicMesh* ResetScratch();
	void AppendRun(UDynamicMesh* Mesh, const FCropoutTunnelNetwork& Network, TConstArrayView<int32> Nodes, const FCropoutTunnelSettings& Settings) const;
	/** @param Distance  from the nest to the first point */
	static void AppendTube(UDynamicMesh* Mesh, TConstArrayView<FVector> Points, float Distance, const FCropoutTunnelSettings& Settings);

	UPROPERTY(VisibleAnywhere, Category = "Tunnels")
	TObjectPtr<UDynamicMeshComponent> Finished;

	/** Separate, so that a new point does not rebuild all tunnels. */
	UPROPERTY(VisibleAnywhere, Category = "Tunnels")
	TObjectPtr<UDynamicMeshComponent> Growing;

	UPROPERTY(VisibleAnywhere, Category = "Tunnels")
	TObjectPtr<UDynamicMeshComponent> Hole;

	/** Meshes are put together here and given to a component in one piece: one update instead of one per part. */
	UPROPERTY(Transient)
	TObjectPtr<UDynamicMesh> Scratch;

	int32 MeshVersion = 0;
};
