#include "ZoneRoadLaneSelection.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(ZoneRoadLaneSelection)

void FZoneRoadLaneSelection::Click(const int32 Column, const EZoneRoadLaneChoice Direction)
{
	if (Columns.IsValidIndex(Column) && Direction != EZoneRoadLaneChoice::None)
	{
		Columns[Column] = Columns[Column] == Direction ? EZoneRoadLaneChoice::None : Direction;
		Normalize();
	}
}

int32 FZoneRoadLaneSelection::GetNumLanes() const
{
	int32 Count = 0;
	for (const EZoneRoadLaneChoice Column : Columns)
	{
		Count += Column != EZoneRoadLaneChoice::None ? 1 : 0;
	}
	return Count;
}

FZoneLaneProfile FZoneRoadLaneSelection::MakeProfile(const FZoneLaneProfile& Template) const
{
	FZoneLaneProfile Result = Template;
	Result.Lanes.Reset();
	for (int32 Index = Columns.Num() - 1; Index >= 0; --Index) // a profile lists its lanes from the right edge to the left one
	{
		if (Columns[Index] == EZoneRoadLaneChoice::None)
		{
			continue;
		}
		const EZoneLaneDirection Direction = Columns[Index] == EZoneRoadLaneChoice::Forward ? EZoneLaneDirection::Forward : EZoneLaneDirection::Backward;
		const FZoneLaneDesc* Lane = Template.Lanes.FindByPredicate([Direction](const FZoneLaneDesc& Other) { return Other.Direction == Direction; });
		if (!Lane)
		{
			Lane = Template.Lanes.FindByPredicate([](const FZoneLaneDesc& Other) { return Other.Direction != EZoneLaneDirection::None; });
		}
		if (Lane)
		{
			Result.Lanes.Add_GetRef(*Lane).Direction = Direction;
		}
	}
	return Result;
}

void FZoneRoadLaneSelection::Normalize()
{
	// A free column at both edges and at most one between two lanes. Without any lane this leaves a single one.
	TArray<EZoneRoadLaneChoice> Result = {EZoneRoadLaneChoice::None};
	for (const EZoneRoadLaneChoice Column : Columns)
	{
		if (Column != EZoneRoadLaneChoice::None || Result.Last() != EZoneRoadLaneChoice::None)
		{
			Result.Add(Column);
		}
	}
	if (Result.Last() != EZoneRoadLaneChoice::None)
	{
		Result.Add(EZoneRoadLaneChoice::None);
	}
	Columns = MoveTemp(Result);
}
