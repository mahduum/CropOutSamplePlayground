#pragma once

// Chooses where the mutants come out. Plain rules without a world.

#include "Mutants/CropoutMutantTypes.h"

class FCropoutTunnelNetwork;

struct FCropoutRaidPlan
{
	/** Point of the tunnel network the hole is dug up from. INDEX_NONE: no plan. */
	int32 ExitNode = INDEX_NONE;
	/** Where they come out. */
	FVector Hole = FVector::ZeroVector;

	bool IsSet() const { return ExitNode != INDEX_NONE; }
};

namespace CropoutRaidPlanner
{
	/**
	 * The point of the tunnels with the most villagers around it.
	 * @param CanOpen  finds the ground above a point. False if there can be no hole, e.g. because of a building.
	 */
	CROPOUTSAMPLEPROJECT_API FCropoutRaidPlan ChooseExit(const FCropoutTunnelNetwork& Network, TConstArrayView<FVector> Villagers, double HuntRadius,
		TFunctionRef<bool(const FVector& Above, FVector& OutHole)> CanOpen);

	/** How many mutants go. 0: it is not worth it, or too few villagers would be left. */
	CROPOUTSAMPLEPROJECT_API int32 GetRaiderCount(const FCropoutRaidSettings& Settings, int32 MutantsAtHome, int32 VillagersInReach, int32 AllVillagers);
}
