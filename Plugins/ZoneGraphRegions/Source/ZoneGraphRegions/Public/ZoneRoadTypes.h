#pragma once

#include "CoreMinimal.h"
#include "ZoneGraphTypes.h"
#include "ZoneRoadTypes.generated.h"

ZONEGRAPHREGIONS_API DECLARE_LOG_CATEGORY_EXTERN(LogZoneGraphRegions, Log, All);

/** Permanent identity of a road or junction. Never used again after the road is destroyed. */
USTRUCT(BlueprintType)
struct FZoneRoadId
{
	GENERATED_BODY()

	FZoneRoadId() = default;
	explicit FZoneRoadId(const int64 InValue) : Value(InValue) {}

	bool IsValid() const { return Value > 0; }

	bool operator==(const FZoneRoadId& Other) const { return Value == Other.Value; }
	bool operator!=(const FZoneRoadId& Other) const { return Value != Other.Value; }
	bool operator<(const FZoneRoadId& Other) const { return Value < Other.Value; }
	friend uint32 GetTypeHash(const FZoneRoadId& Id) { return GetTypeHash(Id.Value); }

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = ZoneRoad)
	int64 Value = 0;
};

UENUM(BlueprintType)
enum class EZoneRoadType : uint8
{
	Road,		// Lanes along a curve.
	Junction,	// Lanes between the ends of roads.
};

/** The two ends of a road. The values are the entry ids of its lanes. */
UENUM(BlueprintType)
enum class EZoneRoadEnd : uint8
{
	Start = 0,
	End = 1,
};

/** A point of the curve of a road. The curve is a cubic Bezier: the controls are offsets from the position, zero makes a sharp corner. */
USTRUCT(BlueprintType)
struct FZoneRoadPoint
{
	GENERATED_BODY()

	FZoneRoadPoint() = default;
	FZoneRoadPoint(const FVector& InPosition, const FVector& InInControl, const FVector& InOutControl, const FVector& InUp = FVector::UpVector)
		: Position(InPosition), InControl(InInControl), OutControl(InOutControl), Up(InUp)
	{
	}

	bool operator==(const FZoneRoadPoint& Other) const
	{
		return Position == Other.Position && InControl == Other.InControl && OutControl == Other.OutControl && Up == Other.Up;
	}

	UPROPERTY(EditAnywhere, BlueprintReadWrite, SaveGame, Category = ZoneRoad)
	FVector Position = FVector::ZeroVector;

	/** Control point of the curve that arrives here. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, SaveGame, Category = ZoneRoad)
	FVector InControl = FVector::ZeroVector;

	/** Control point of the curve that leaves here. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, SaveGame, Category = ZoneRoad)
	FVector OutControl = FVector::ZeroVector;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, SaveGame, Category = ZoneRoad)
	FVector Up = FVector::UpVector;
};

/** One end of one road. */
USTRUCT(BlueprintType)
struct FZoneRoadEndRef
{
	GENERATED_BODY()

	FZoneRoadEndRef() = default;
	FZoneRoadEndRef(const FZoneRoadId InRoad, const EZoneRoadEnd InEnd) : Road(InRoad), End(InEnd) {}

	bool operator==(const FZoneRoadEndRef& Other) const { return Road == Other.Road && End == Other.End; }

	UPROPERTY(EditAnywhere, BlueprintReadWrite, SaveGame, Category = ZoneRoad)
	FZoneRoadId Road;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, SaveGame, Category = ZoneRoad)
	EZoneRoadEnd End = EZoneRoadEnd::Start;
};

/** Where a road comes into a junction. */
USTRUCT(BlueprintType)
struct FZoneRoadJunctionEntry
{
	GENERATED_BODY()

	bool operator==(const FZoneRoadJunctionEntry& Other) const
	{
		return Id == Other.Id && Road == Other.Road && Position == Other.Position && Forward == Other.Forward && Up == Other.Up && Profile == Other.Profile
			&& bReverseProfile == Other.bReverseProfile && Restrictions == Other.Restrictions && InnerTurnRadius == Other.InnerTurnRadius;
	}

	/** Permanent within the junction. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = ZoneRoad)
	int32 Id = INDEX_NONE;

	/** The road end this entry belongs to. It moves with that road. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = ZoneRoad)
	FZoneRoadEndRef Road;

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = ZoneRoad)
	FVector Position = FVector::ZeroVector;

	/** Into the junction. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = ZoneRoad)
	FVector Forward = FVector::ForwardVector;

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = ZoneRoad)
	FVector Up = FVector::UpVector;

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = ZoneRoad)
	FZoneLaneProfileRef Profile;

	/** True where the road starts at the junction: its profile is then seen from behind. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = ZoneRoad)
	bool bReverseProfile = false;

	/** Turns that are not allowed from this entry. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = ZoneRoad, meta = (Bitmask, BitmaskEnum = "/Script/ZoneGraph.EZoneShapeLaneConnectionRestrictions"))
	int32 Restrictions = 0;

	/** Only used with arc routing. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = ZoneRoad)
	float InnerTurnRadius = 100.0f;
};

/** A road or junction as the player built it. */
USTRUCT(BlueprintType)
struct ZONEGRAPHREGIONS_API FZoneRoad
{
	GENERATED_BODY()

	bool operator==(const FZoneRoad& Other) const;

	/** @return direction of travel at an end of a road, always from its start towards its end. */
	FVector GetForward(const EZoneRoadEnd End) const;

	const FZoneRoadPoint& GetEndPoint(const EZoneRoadEnd End) const { return End == EZoneRoadEnd::Start ? Points[0] : Points.Last(); }

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = ZoneRoad)
	EZoneRoadType Type = EZoneRoadType::Road;

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = ZoneRoad)
	FZoneGraphTagMask Tags = FZoneGraphTagMask::None;

	/** Lanes of a road. Junctions use the profiles of their entries. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = ZoneRoad)
	FZoneLaneProfileRef Profile;

	/** Curve of a road. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = ZoneRoad)
	TArray<FZoneRoadPoint> Points;

	/** Entries of a junction. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = ZoneRoad)
	TArray<FZoneRoadJunctionEntry> Entries;

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = ZoneRoad)
	EZoneShapePolygonRoutingType Routing = EZoneShapePolygonRoutingType::Bezier;

	/**
	 * Roads normally belong to the region their centre lies in. With an anchor it is the region of that place: give a crossing with waiting areas and the
	 * pavements that lead to it the same anchor, because MassCrowd only knows the waiting agents of its own graph data.
	 */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = ZoneRoad)
	bool bHasRegionAnchor = false;

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = ZoneRoad)
	FVector RegionAnchor = FVector::ZeroVector;

	UPROPERTY(SaveGame)
	int32 NextEntryId = 0;
};

/** Permanent identity of a lane. Lane handles change with every rebuild, keys do not: save these. */
USTRUCT(BlueprintType)
struct FZoneLaneKey
{
	GENERATED_BODY()

	bool IsValid() const { return Road.IsValid(); }

	bool operator==(const FZoneLaneKey& Other) const
	{
		return Road == Other.Road && StartEntry == Other.StartEntry && EndEntry == Other.EndEntry && Lane == Other.Lane;
	}
	bool operator!=(const FZoneLaneKey& Other) const { return !(*this == Other); }
	friend uint32 GetTypeHash(const FZoneLaneKey& Key)
	{
		return HashCombineFast(HashCombineFast(GetTypeHash(Key.Road), GetTypeHash(Key.StartEntry)), HashCombineFast(GetTypeHash(Key.EndEntry), GetTypeHash(Key.Lane)));
	}

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = ZoneRoad)
	FZoneRoadId Road;

	/** Where the lane starts: an EZoneRoadEnd, or the entry id in a junction. */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = ZoneRoad)
	int32 StartEntry = 0;

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = ZoneRoad)
	int32 EndEntry = 0;

	/** Index of the lane in the profile. In a junction the index in the profile it comes from (high 16 bits) and in the one it goes to (low 16 bits). */
	UPROPERTY(BlueprintReadOnly, SaveGame, Category = ZoneRoad)
	int32 Lane = 0;
};

/** Tags the game put on a single lane, or took away. */
USTRUCT(BlueprintType)
struct FZoneLaneTagChange
{
	GENERATED_BODY()

	bool operator==(const FZoneLaneTagChange& Other) const { return Added == Other.Added && Removed == Other.Removed; }
	bool IsEmpty() const { return Added == FZoneGraphTagMask::None && Removed == FZoneGraphTagMask::None; }
	FZoneGraphTagMask Apply(const FZoneGraphTagMask Tags) const { return (Tags & ~Removed) | Added; }

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = ZoneRoad)
	FZoneGraphTagMask Added = FZoneGraphTagMask::None;

	UPROPERTY(BlueprintReadOnly, SaveGame, Category = ZoneRoad)
	FZoneGraphTagMask Removed = FZoneGraphTagMask::None;
};

namespace UE::ZoneGraphRegions
{
/** The profile as seen from the other end. Unlike FZoneLaneProfile::ReverseLanes() it keeps spacers as spacers. */
ZONEGRAPHREGIONS_API FZoneLaneProfile MirrorProfile(const FZoneLaneProfile& Profile);

/** @return true if the profile is the same seen from both ends. Unlike FZoneLaneProfile::IsSymmetrical() it accepts spacers. */
ZONEGRAPHREGIONS_API bool IsMirrorSymmetrical(const FZoneLaneProfile& Profile);
}
