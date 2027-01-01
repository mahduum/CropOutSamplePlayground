#pragma once

// The tunnels as points and links, and the rules by which they grow. Plain data without a world. The mesh is built from it by
// ACropoutTunnelActor, and the mutants will walk along the points. The villagers' NavMesh knows nothing of it.

#include "Mutants/CropoutTunnelTypes.h"

struct FCropoutLandMap;

enum class ECropoutDigResult : uint8
{
	Started,
	/** The best way branches off from a tunnel that is not dug that far yet. StartWaiting starts it. */
	Waits,
	/** A tunnel already ends there or passes by, or one is being dug to it. */
	AlreadyThere,
	/** As many places are being dug at as the settings allow. */
	TooManyDigs,
	/** No nest yet, or no land. */
	NoWay
};

/** What Advance changed. */
struct FCropoutDigChanges
{
	/** Points were added to tunnels that are still being dug. */
	bool bGrown = false;
	/** Ended in this step, at their target or by joining another tunnel. */
	TArray<FCropoutTunnelDig> Finished;
	/** Tunnels that joined another one before they were at their target. Dig on from there with DigTowards. */
	TArray<FVector> UnreachedTargets;
};

class CROPOUTSAMPLEPROJECT_API FCropoutTunnelNetwork
{
public:
	/** Seed: the same one gives the same swings of the tunnels. */
	void PlaceNest(const FVector& Location, int32 Seed);

	/** False if the record is empty or damaged: then there is no nest. */
	bool Load(const FCropoutTunnelRecord& InRecord);
	const FCropoutTunnelRecord& GetRecord() const { return Record; }

	//~ For tunnels that are planned elsewhere, see CropoutSegmentTypes.h. The first point is the nest.
	int32 AddPoint(const FVector& Location, const int32 Parent) { return AddNode(Location, Parent); }
	/** Two points that are connected although neither was dug from the other. */
	void Connect(int32 A, int32 B);

	bool HasNest() const { return !Record.Nodes.IsEmpty(); }
	bool IsDigging() const { return !Record.Digs.IsEmpty(); }

	/** Starts a tunnel from the point of the network with the shortest way to Target. */
	ECropoutDigResult DigTowards(const FVector& Target, const FCropoutLandMap& Land, const FCropoutTunnelSettings& Settings);

	/** Starts the tunnels that waited for another one, where that is dug far enough now. Call it when something has grown or ended. */
	void StartWaiting(const FCropoutLandMap& Land, const FCropoutTunnelSettings& Settings);

	/** Digs on for Length cm at every place. */
	void Advance(float Length, const FCropoutTunnelSettings& Settings, FCropoutDigChanges& OutChanges);

	/** Distance seen from above to the nearest tunnel or the nest. Negative if there is no nest. */
	double GetDistance2D(const FVector& Location) const;

	/** Shortest way through the tunnels from the nest to Node, both included. */
	void FindRoute(int32 Node, TArray<int32>& OutNodes) const;

	/** Points that Node is connected to. */
	TConstArrayView<int32> GetNeighbours(const int32 Node) const { return Neighbours[Node]; }

	/** Points of a dig that are already dug, from where it branched off. */
	void GetDugPoints(const FCropoutTunnelDig& Dig, TArray<int32>& OutNodes) const;

	/** Splits all tunnels that are not being dug into runs without branches, for the mesh. */
	void GetFinishedRuns(TArray<TArray<int32>>& OutRuns) const;

private:
	int32 AddNode(const FVector& Location, int32 Parent);
	void AddNeighbours(int32 A, int32 B);
	void PlanPath(int32 StartNode, TConstArrayView<int32> Cells, const FCropoutLandMap& Land, const FCropoutTunnelSettings& Settings, TArray<FVector>& OutPath) const;

	/** A point of another tunnel within the join distance of Node, or INDEX_NONE. */
	int32 FindPointToJoin(int32 Node, float JoinDistance) const;

	FCropoutTunnelRecord Record;
	/** For every point the points it is connected to. Not saved. */
	TArray<TArray<int32, TInlineAllocator<4>>> Neighbours;
};
