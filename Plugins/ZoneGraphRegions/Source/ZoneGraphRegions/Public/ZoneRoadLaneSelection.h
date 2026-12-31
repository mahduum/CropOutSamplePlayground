#pragma once

#include "ZoneRoadTypes.h"
#include "ZoneRoadLaneSelection.generated.h"

/** What the player chose for one place across a road. */
UENUM(BlueprintType)
enum class EZoneRoadLaneChoice : uint8
{
	None,		// Offered, but not part of the road.
	Forward,	// In the direction in which the road is drawn.
	Backward,
};

/**
 * The lanes a player chose for new roads, as columns from left to right, seen in the direction in which the road is drawn. Each column offers both directions.
 * It starts with a single free column. As soon as a lane is chosen there is a free one on both sides to choose more. Two free columns are never next to each
 * other: they become one. Plain data and rules only, without interface.
 */
USTRUCT(BlueprintType)
struct FZoneRoadLaneSelection
{
	GENERATED_BODY()

	/** Chooses a direction for a column. The same direction again frees it, the other one replaces it. */
	ZONEGRAPHREGIONS_API void Click(const int32 Column, const EZoneRoadLaneChoice Direction);

	/** Lanes that were chosen. Free columns do not count. */
	ZONEGRAPHREGIONS_API int32 GetNumLanes() const;

	/**
	 * @param Template its lanes say how wide the lanes are and which tags they have: the first one in each direction, or the other one if there is none.
	 * @return the chosen lanes, without the free columns. Empty if none was chosen or the template has no lanes.
	 */
	ZONEGRAPHREGIONS_API FZoneLaneProfile MakeProfile(const FZoneLaneProfile& Template) const;

	const TArray<EZoneRoadLaneChoice>& GetColumns() const { return Columns; }

private:
	void Normalize();

	UPROPERTY(BlueprintReadOnly, Category = ZoneRoad, meta = (AllowPrivateAccess = "true"))
	TArray<EZoneRoadLaneChoice> Columns = {EZoneRoadLaneChoice::None};
};
