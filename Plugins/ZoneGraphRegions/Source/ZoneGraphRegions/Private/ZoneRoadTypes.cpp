#include "ZoneRoadTypes.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(ZoneRoadTypes)

bool FZoneRoad::operator==(const FZoneRoad& Other) const
{
	return Type == Other.Type && Tags == Other.Tags && Profile == Other.Profile && Points == Other.Points && Entries == Other.Entries && Routing == Other.Routing
		&& bHasRegionAnchor == Other.bHasRegionAnchor && (!bHasRegionAnchor || RegionAnchor == Other.RegionAnchor);
}

FVector FZoneRoad::GetForward(const EZoneRoadEnd End) const
{
	check(Points.Num() >= 2);
	const bool bStart = End == EZoneRoadEnd::Start;
	const FZoneRoadPoint& Point = bStart ? Points[0] : Points.Last();
	const FZoneRoadPoint& Next = bStart ? Points[1] : Points[Points.Num() - 2];

	// The own control point, else the one of the neighbour, else the neighbour itself
	FVector Offset = bStart ? Point.OutControl : Point.InControl;
	if (Offset.IsNearlyZero())
	{
		Offset = Next.Position + (bStart ? Next.InControl : Next.OutControl) - Point.Position;
	}
	if (Offset.IsNearlyZero())
	{
		Offset = Next.Position - Point.Position;
	}
	const FVector Direction = Offset.GetSafeNormal(UE_SMALL_NUMBER, FVector::ForwardVector);
	return bStart ? Direction : -Direction;
}

namespace UE::ZoneGraphRegions
{
static EZoneLaneDirection MirrorDirection(const EZoneLaneDirection Direction)
{
	switch (Direction)
	{
	case EZoneLaneDirection::Forward:
		return EZoneLaneDirection::Backward;
	case EZoneLaneDirection::Backward:
		return EZoneLaneDirection::Forward;
	default:
		return Direction;
	}
}

FZoneLaneProfile MirrorProfile(const FZoneLaneProfile& Profile)
{
	FZoneLaneProfile Result = Profile;
	const int32 Last = Profile.Lanes.Num() - 1;
	for (int32 Index = 0; Index <= Last; ++Index)
	{
		Result.Lanes[Index] = Profile.Lanes[Last - Index];
		Result.Lanes[Index].Direction = MirrorDirection(Result.Lanes[Index].Direction);
	}
	return Result;
}

bool HaveSameLanes(const FGuid& A, const FZoneLaneProfile* LanesA, const FGuid& B, const FZoneLaneProfile* LanesB, TFunctionRef<bool(const FGuid&)> IsMade)
{
	return A == B || (LanesA && LanesB && (IsMade(A) || IsMade(B)) && LanesA->Lanes == LanesB->Lanes);
}

bool IsMirrorSymmetrical(const FZoneLaneProfile& Profile)
{
	const int32 Last = Profile.Lanes.Num() - 1;
	for (int32 Index = 0; Index <= Last; ++Index)
	{
		const FZoneLaneDesc& Lane = Profile.Lanes[Index];
		const FZoneLaneDesc& Opposite = Profile.Lanes[Last - Index];
		if (Lane.Direction != MirrorDirection(Opposite.Direction) || Lane.Tags != Opposite.Tags || !FMath::IsNearlyEqual(Lane.Width, Opposite.Width))
		{
			return false;
		}
	}
	return true;
}
}
