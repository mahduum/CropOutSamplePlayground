#pragma once

#include "ZoneGraphTypes.h"
#include "ZoneShapeUtilities.h"

namespace UE::ZoneGraphRegions
{
/** Appends tessellated lanes that are not linked yet. Only the indices change. */
void AppendStorage(const FZoneGraphStorage& Source, TConstArrayView<FZoneShapeLaneInternalLink> SourceLinks, FZoneGraphStorage& Target, TArray<FZoneShapeLaneInternalLink>& TargetLinks);

/** Appends a copy of the first or last part of a lane as a zone of its own. @return distance along the lane where the copy begins. */
float AppendLanePart(const FZoneGraphStorage& Source, const int32 SourceLane, const bool bFromStart, const double Length, FZoneGraphStorage& Target);

/** Links all lanes with the code of the ZoneGraph plugin. Only once for each storage. */
void ConnectLanes(FZoneGraphStorage& Storage, TArray<FZoneShapeLaneInternalLink>& InternalLinks);

/** Computes the bounds and the tree over the zones. */
void BuildBounds(FZoneGraphStorage& Storage);
}
