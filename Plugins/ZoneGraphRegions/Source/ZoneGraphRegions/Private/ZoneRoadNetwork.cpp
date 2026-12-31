#include "ZoneRoadNetwork.h"
#include "ZoneGraphSettings.h"
#include "ZoneRoadCurve.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(ZoneRoadNetwork)

bool FZoneRoadNetwork::Serialize(FArchive& Ar)
{
	const bool bSaveGame = Ar.ArIsSaveGame;
	Ar.ArIsSaveGame = false;
	StaticStruct()->SerializeTaggedProperties(Ar, reinterpret_cast<uint8*>(this), StaticStruct(), nullptr);
	Ar.ArIsSaveGame = bSaveGame;
	return true;
}

/** Removes the entries of roads that are gone. Those the level designer made stay as openings. @return true if there were any. */
template <typename PredicateType>
static bool ReleaseEntries(FZoneRoad& Junction, PredicateType&& Predicate)
{
	bool bAny = false;
	Junction.Entries.RemoveAll([&](FZoneRoadJunctionEntry& Entry)
	{
		if (!Predicate(Entry))
		{
			return false;
		}
		bAny = true;
		Entry.Road = FZoneRoadEndRef();
		return !Entry.bOpening;
	});
	return bAny;
}

FZoneRoadId FZoneRoadNetwork::AddRoad(FZoneRoad Road)
{
	if (Road.Type == EZoneRoadType::Road && !UE::ZoneGraphRegions::IsValidCurve(Road.Points))
	{
		return FZoneRoadId();
	}
	const FZoneRoadId Id(++LastRoadId);
	Roads.Add(Id, MoveTemp(Road));
	Changed.Add(Id);
	return Id;
}

FGuid FZoneRoadNetwork::GetPlacedSource(const FGuid& Source, const FTransform& LevelTransform)
{
	// One level can be loaded several times at different places. To 10 cm, so that rounding cannot make another road of it.
	constexpr double Precision = 10.0;
	const FVector Place = LevelTransform.GetLocation() / Precision;
	const FIntVector Cell(FMath::RoundToInt32(Place.X), FMath::RoundToInt32(Place.Y), FMath::RoundToInt32(Place.Z));
	return Cell == FIntVector::ZeroValue ? Source : FGuid::NewDeterministicGuid(Source.ToString() + Cell.ToString());
}

int32 FZoneRoadNetwork::AddLevelRoads(const FZoneRoadNetwork& Level, const FTransform& LevelTransform, const FGuid& LevelId)
{
	bool bKnown = false;
	KnownLevels.Add(LevelId, &bKnown);
	if (bKnown)
	{
		return 0; // from now on only the players change it
	}

	Profiles.Append(Level.Profiles);
	TArray<FZoneRoadId> LevelIds;
	Level.Roads.GetKeys(LevelIds);
	LevelIds.Sort(); // the same ids on every machine

	TMap<FZoneRoadId, FZoneRoadId> Added;
	for (const FZoneRoadId OldId : LevelIds)
	{
		FZoneRoad Road = Level.Roads[OldId];
		Road.Source = GetPlacedSource(Road.Source, LevelTransform);
		for (FZoneRoadPoint& Point : Road.Points)
		{
			Point.Position = LevelTransform.TransformPosition(Point.Position);
			Point.InControl = LevelTransform.TransformVector(Point.InControl);
			Point.OutControl = LevelTransform.TransformVector(Point.OutControl);
			Point.Up = LevelTransform.TransformVectorNoScale(Point.Up);
		}
		for (FZoneRoadJunctionEntry& Entry : Road.Entries)
		{
			Entry.Position = LevelTransform.TransformPosition(Entry.Position);
			Entry.Forward = LevelTransform.TransformVectorNoScale(Entry.Forward);
			Entry.Up = LevelTransform.TransformVectorNoScale(Entry.Up);
		}
		if (Road.bHasRegionAnchor)
		{
			Road.RegionAnchor = LevelTransform.TransformPosition(Road.RegionAnchor);
		}
		const FZoneRoadId Id = AddRoad(MoveTemp(Road));
		if (Id.IsValid())
		{
			Added.Add(OldId, Id);
		}
	}

	for (const TPair<FZoneRoadId, FZoneRoadId>& Road : Added)
	{
		ReleaseEntries(Roads[Road.Value], [&Added](FZoneRoadJunctionEntry& Entry)
		{
			const FZoneRoadId* Id = Added.Find(Entry.Road.Road);
			Entry.Road.Road = Id ? *Id : FZoneRoadId();
			return !Id;
		});

		// Exactly at the end of its road, so that it cannot snap to another road beside it
		ReleaseEntries(Roads[Road.Value], [this](FZoneRoadJunctionEntry& Entry)
		{
			return Entry.Road.Road.IsValid() && !UpdateEntry(Entry);
		});
	}
	return Added.Num();
}

TArray<FZoneRoadId> FZoneRoadNetwork::FindRoadsOfSource(const FGuid& Source) const
{
	TArray<FZoneRoadId> Result;
	if (Source.IsValid())
	{
		for (const TPair<FZoneRoadId, FZoneRoad>& Road : Roads)
		{
			if (Road.Value.Source == Source)
			{
				Result.Add(Road.Key);
			}
		}
		Result.Sort();
	}
	return Result;
}

FZoneRoadId FZoneRoadNetwork::CreateRoad(const FZoneLaneProfileRef& Profile, TConstArrayView<FZoneRoadPoint> Points, const FZoneGraphTagMask Tags)
{
	if (!UE::ZoneGraphRegions::IsValidCurve(Points))
	{
		return FZoneRoadId();
	}
	const FZoneRoadId Id(++LastRoadId);
	FZoneRoad& Road = Roads.Add(Id);
	Road.Type = EZoneRoadType::Road;
	Road.Profile = Profile;
	Road.Points = Points;
	Road.Tags = Tags;
	Changed.Add(Id);
	return Id;
}

bool FZoneRoadNetwork::DestroyRoad(const FZoneRoadId Id)
{
	if (Roads.Remove(Id) == 0)
	{
		return false;
	}
	LaneTags.Remove(Id);
	Changed.Add(Id);
	UpdateJunctionsOf(Id);
	return true;
}

bool FZoneRoadNetwork::SetRoadPoints(const FZoneRoadId Id, TConstArrayView<FZoneRoadPoint> Points)
{
	FZoneRoad* Road = Roads.Find(Id);
	if (!Road || Road->Type != EZoneRoadType::Road || !UE::ZoneGraphRegions::IsValidCurve(Points))
	{
		return false;
	}
	Road->Points = Points;
	Changed.Add(Id);
	UpdateJunctionsOf(Id);
	return true;
}

bool FZoneRoadNetwork::SetRoadProfile(const FZoneRoadId Id, const FZoneLaneProfileRef& Profile)
{
	FZoneRoad* Road = Roads.Find(Id);
	if (!Road || Road->Type != EZoneRoadType::Road)
	{
		return false;
	}
	if (!(Road->Profile == Profile))
	{
		Road->Profile = Profile;
		LaneTags.Remove(Id);
		Changed.Add(Id);
		UpdateJunctionsOf(Id);
	}
	return true;
}

const FZoneLaneProfile* FZoneRoadNetwork::FindProfile(const FZoneLaneProfileRef& Profile) const
{
	const FZoneRoadProfile* Made = Profiles.Find(Profile.ID);
	return Made ? &Made->Profile : GetDefault<UZoneGraphSettings>()->GetLaneProfileByRef(Profile);
}

bool FZoneRoadNetwork::HaveSameLanes(const FZoneLaneProfileRef& A, const FZoneLaneProfileRef& B) const
{
	return UE::ZoneGraphRegions::HaveSameLanes(A.ID, FindProfile(A), B.ID, FindProfile(B), [this](const FGuid& Id) { return Profiles.Contains(Id); });
}

/** The same lanes get the same id on every machine. */
static FGuid GetContentId(const FZoneRoadProfile& Lanes)
{
	FString Content = Lanes.Profile.ID.ToString();
	for (int32 Index = 0; Index < Lanes.LaneIds.Num(); ++Index)
	{
		const FZoneLaneDesc& Desc = Lanes.Profile.Lanes[Index];
		Content += FString::Printf(TEXT(";%d,%.4f,%d,%u"), Lanes.LaneIds[Index], Desc.Width, static_cast<int32>(Desc.Direction), Desc.Tags.GetValue());
	}
	return FGuid::NewDeterministicGuid(Content);
}

FZoneLaneProfileRef FZoneRoadNetwork::AddProfile(const FZoneLaneProfile& Lanes)
{
	const UZoneGraphSettings& Settings = *GetDefault<UZoneGraphSettings>();
	const FZoneLaneProfile* Original = Settings.GetLaneProfileByID(Lanes.ID);
	if (!Original || Original->Lanes != Lanes.Lanes)
	{
		Original = Settings.GetLaneProfiles().FindByPredicate([&Lanes](const FZoneLaneProfile& Other) { return Other.Lanes == Lanes.Lanes; });
	}
	if (Original)
	{
		return FZoneLaneProfileRef(*Original);
	}
	FZoneRoadProfile Made;
	Made.Profile = Lanes;
	for (int32 Index = 0; Index < Lanes.Lanes.Num(); ++Index)
	{
		Made.LaneIds.Add(Index);
	}
	FZoneLaneProfileRef Result(Lanes);
	Result.ID = GetContentId(Made);
	Profiles.Add(Result.ID, MoveTemp(Made));
	return Result;
}

TArray<FZoneRoadId> FZoneRoadNetwork::FindRoadsOfLanes(const FZoneRoadEndRef& End) const
{
	using namespace UE::ZoneGraphRegions;
	const FZoneRoad* Road = Roads.Find(End.Road);
	const FZoneLaneProfile* Profile = Road && Road->Type == EZoneRoadType::Road ? FindProfile(Road->Profile) : nullptr;
	TArray<FZoneRoadId> Result;
	if (!Profile)
	{
		return Result;
	}
	Result.SetNum(Profile->Lanes.Num());
	const double SnapDistance = GetDefault<UZoneGraphSettings>()->GetBuildSettings().ConnectionSnapDistance;
	const FVector& Place = Road->GetEndPoint(End.End).Position;
	for (const TPair<FZoneRoadId, FZoneRoad>& Other : Roads)
	{
		const FZoneLaneProfile* OtherProfile = Other.Value.Type == EZoneRoadType::Road ? FindProfile(Other.Value.Profile) : nullptr;
		for (const EZoneRoadEnd OtherEnd : {EZoneRoadEnd::Start, EZoneRoadEnd::End})
		{
			if (!OtherProfile || FZoneRoadEndRef(Other.Key, OtherEnd) == End)
			{
				continue;
			}
			const double Distance = FVector::Dist(Other.Value.GetEndPoint(OtherEnd).Position, Place);
			if (Distance > (Profile->GetLanesTotalWidth() + OtherProfile->GetLanesTotalWidth()) * 0.5)
			{
				continue;
			}
			if (Distance <= SnapDistance && HaveSameLanes(Road->Profile, Other.Value.Profile))
			{
				Result.Init(Other.Key, Result.Num()); // the ends snap to each other
				return Result;
			}
			for (int32 Lane = 0; Lane < Profile->Lanes.Num(); ++Lane)
			{
				for (int32 OtherLane = 0; OtherLane < OtherProfile->Lanes.Num(); ++OtherLane)
				{
					if (Profile->Lanes[Lane].Direction != EZoneLaneDirection::None && OtherProfile->Lanes[OtherLane].Direction != EZoneLaneDirection::None
						&& FVector::DistSquared(GetLanePlace(*Road, End.End, *Profile, Lane), GetLanePlace(Other.Value, OtherEnd, *OtherProfile, OtherLane)) < FMath::Square(LaneLinkDistance))
					{
						Result[Lane] = Other.Key;
					}
				}
			}
		}
	}
	return Result;
}

bool FZoneRoadNetwork::AddLane(const FZoneRoadId Id, const int32 Lane, const EZoneRoadSide Side)
{
	const FZoneRoad* Road = Roads.Find(Id);
	const FZoneLaneProfile* Old = Road && Road->Type == EZoneRoadType::Road ? FindProfile(Road->Profile) : nullptr;
	if (!Old || !Old->Lanes.IsValidIndex(Lane) || Old->Lanes[Lane].Direction == EZoneLaneDirection::None)
	{
		return false;
	}
	const FZoneLaneDesc Added = Old->Lanes[Lane];
	FZoneRoadProfile Wider = GetEditableProfile(Road->Profile);
	const int32 NewId = FMath::Max(Wider.LaneIds) + 1;
	if (NewId > MAX_int16)
	{
		return false; // keys of junction lanes have 16 bits for each road
	}

	// Lanes are listed from the right edge to the left one
	const bool bRight = Side == EZoneRoadSide::Right;
	Wider.Profile.Lanes.Insert(Added, bRight ? Lane : Lane + 1);
	Wider.LaneIds.Insert(NewId, bRight ? Lane : Lane + 1);
	return SetLanes(Id, MoveTemp(Wider), Added.Width * (bRight ? 0.5 : -0.5));
}

bool FZoneRoadNetwork::RemoveLane(const FZoneRoadId Id, const int32 Lane)
{
	const FZoneRoad* Road = Roads.Find(Id);
	const FZoneLaneProfile* Old = Road && Road->Type == EZoneRoadType::Road ? FindProfile(Road->Profile) : nullptr;
	if (!Old || !Old->Lanes.IsValidIndex(Lane) || Old->Lanes[Lane].Direction == EZoneLaneDirection::None)
	{
		return false;
	}
	double FromRight = Old->Lanes[Lane].Width * 0.5;
	bool bOthers = false;
	for (int32 Index = 0; Index < Old->Lanes.Num(); ++Index)
	{
		FromRight += Index < Lane ? Old->Lanes[Index].Width : 0.0;
		bOthers |= Index != Lane && Old->Lanes[Index].Direction != EZoneLaneDirection::None;
	}
	if (!bOthers)
	{
		return false;
	}
	const bool bRight = FromRight <= Old->GetLanesTotalWidth() * 0.5;
	FZoneRoadProfile Narrower = GetEditableProfile(Road->Profile);
	TArray<FZoneLaneDesc>& Lanes = Narrower.Profile.Lanes;
	const int32 RemovedId = Narrower.LaneIds[Lane];
	double Width = 0.0;
	const auto Remove = [&](const int32 Index)
	{
		Width += Lanes[Index].Width;
		Lanes.RemoveAt(Index);
		Narrower.LaneIds.RemoveAt(Index);
	};

	// A gap beside an outer lane goes with it
	const bool bFirst = Lane == 0;
	const bool bLast = Lane == Lanes.Num() - 1;
	Remove(Lane);
	while (bFirst && Lanes[0].Direction == EZoneLaneDirection::None)
	{
		Remove(0);
	}
	while (bLast && Lanes.Last().Direction == EZoneLaneDirection::None)
	{
		Remove(Lanes.Num() - 1);
	}
	if (!SetLanes(Id, MoveTemp(Narrower), Width * (bRight ? -0.5 : 0.5)))
	{
		return false;
	}

	// Another lane may get this id later
	const auto RemoveTags = [this](const FZoneRoadId TaggedRoad, auto&& Predicate)
	{
		if (FZoneRoadLaneTags* Tags = LaneTags.Find(TaggedRoad))
		{
			for (auto It = Tags->Lanes.CreateIterator(); It; ++It)
			{
				if (Predicate(It.Key()))
				{
					It.RemoveCurrent();
				}
			}
			if (Tags->Lanes.IsEmpty())
			{
				LaneTags.Remove(TaggedRoad);
			}
		}
	};
	RemoveTags(Id, [RemovedId](const FZoneLaneKey& Key) { return Key.Lane == RemovedId; });
	for (const TPair<FZoneRoadId, FZoneRoad>& Junction : Roads)
	{
		for (const FZoneRoadJunctionEntry& Entry : Junction.Value.Entries)
		{
			if (Entry.Road.Road == Id)
			{
				RemoveTags(Junction.Key, [&](const FZoneLaneKey& Key)
					{ return (Key.StartEntry == Entry.Id && Key.Lane >> 16 == RemovedId) || (Key.EndEntry == Entry.Id && (Key.Lane & 0xffff) == RemovedId); });
			}
		}
	}
	return true;
}

int32 FZoneRoadNetwork::GetLaneId(const FZoneLaneProfileRef& Profile, const int32 Lane) const
{
	const FZoneLaneProfile* Lanes = FindProfile(Profile);
	const FZoneRoadProfile* Made = Profiles.Find(Profile.ID);
	return !Lanes || !Lanes->Lanes.IsValidIndex(Lane) ? INDEX_NONE : Made ? Made->LaneIds[Lane] : Lane;
}

int32 FZoneRoadNetwork::FindLaneIndex(const FZoneLaneProfileRef& Profile, const int32 LaneId) const
{
	const FZoneLaneProfile* Lanes = FindProfile(Profile);
	const FZoneRoadProfile* Made = Profiles.Find(Profile.ID);
	return Made ? Made->LaneIds.Find(LaneId) : Lanes && Lanes->Lanes.IsValidIndex(LaneId) ? LaneId : INDEX_NONE;
}

FZoneRoadProfile FZoneRoadNetwork::GetEditableProfile(const FZoneLaneProfileRef& Profile) const
{
	if (const FZoneRoadProfile* Made = Profiles.Find(Profile.ID))
	{
		return *Made;
	}
	FZoneRoadProfile Result;
	Result.Profile = *FindProfile(Profile);
	for (int32 Index = 0; Index < Result.Profile.Lanes.Num(); ++Index)
	{
		Result.LaneIds.Add(Index);
	}
	return Result;
}

bool FZoneRoadNetwork::SetLanes(const FZoneRoadId Id, FZoneRoadProfile&& Lanes, const double MoveRight)
{
	FZoneRoad& Road = Roads[Id];
	TArray<FZoneRoadPoint> Points = UE::ZoneGraphRegions::MoveSideways(Road.Points, MoveRight);
	if (!UE::ZoneGraphRegions::IsValidCurve(Points))
	{
		return false;
	}
	Road.Points = MoveTemp(Points);
	Road.Profile = FZoneLaneProfileRef(Lanes.Profile);

	// Exactly the lanes of the designer again?
	const FZoneLaneProfile* Original = GetDefault<UZoneGraphSettings>()->GetLaneProfileByRef(Road.Profile);
	bool bOriginal = Original && Original->Lanes == Lanes.Profile.Lanes;
	for (int32 Index = 0; Index < Lanes.LaneIds.Num(); ++Index)
	{
		bOriginal &= Lanes.LaneIds[Index] == Index;
	}
	if (!bOriginal)
	{
		Road.Profile.ID = GetContentId(Lanes);
		Profiles.Add(Road.Profile.ID, MoveTemp(Lanes));
	}
	Changed.Add(Id);

	// An opening of the designer that has other lanes now would fit no other road later. When this road goes, it goes too.
	for (TPair<FZoneRoadId, FZoneRoad>& Junction : Roads)
	{
		for (FZoneRoadJunctionEntry& Entry : Junction.Value.Entries)
		{
			Entry.bOpening &= Entry.Road.Road != Id;
		}
	}
	UpdateJunctionsOf(Id);
	return true;
}

bool FZoneRoadNetwork::SetRoadTags(const FZoneRoadId Id, const FZoneGraphTagMask Tags)
{
	FZoneRoad* Road = Roads.Find(Id);
	if (!Road)
	{
		return false;
	}
	Road->Tags = Tags;
	Changed.Add(Id);
	return true;
}

bool FZoneRoadNetwork::SetRegionAnchor(const FZoneRoadId Id, const FVector& Anchor)
{
	FZoneRoad* Road = Roads.Find(Id);
	if (!Road || Anchor.ContainsNaN())
	{
		return false;
	}
	Road->bHasRegionAnchor = true;
	Road->RegionAnchor = Anchor;
	Changed.Add(Id);
	return true;
}

bool FZoneRoadNetwork::ClearRegionAnchor(const FZoneRoadId Id)
{
	FZoneRoad* Road = Roads.Find(Id);
	if (!Road)
	{
		return false;
	}
	Road->bHasRegionAnchor = false;
	Changed.Add(Id);
	return true;
}

FZoneRoadId FZoneRoadNetwork::SplitRoad(const FZoneRoadId Id, const int32 Segment, const float Time, const float Setback)
{
	const FZoneRoad* Road = Roads.Find(Id);
	if (!Road || Road->Type != EZoneRoadType::Road || Segment < 0 || Segment + 1 >= Road->Points.Num() || !FMath::IsFinite(Time) || !FMath::IsFinite(Setback))
	{
		return FZoneRoadId();
	}

	TArray<FZoneRoadPoint> Before, After;
	UE::ZoneGraphRegions::Cut(Road->Points, Segment, FMath::Clamp(Time, 0.0f, 1.0f), Before, After);
	if (Before.Num() < 2 || After.Num() < 2
		|| !UE::ZoneGraphRegions::Trim(Before, Setback, EZoneRoadEnd::End) || !UE::ZoneGraphRegions::Trim(After, Setback, EZoneRoadEnd::Start))
	{
		return FZoneRoadId();
	}

	FZoneRoad SecondRoad = *Road;
	SecondRoad.Points = MoveTemp(After);
	const FZoneRoadId Second(++LastRoadId);
	Roads.Add(Second, MoveTemp(SecondRoad)); // moves the roads in memory
	Roads[Id].Points = MoveTemp(Before);

	if (const FZoneRoadLaneTags* Tags = LaneTags.Find(Id))
	{
		FZoneRoadLaneTags SecondTags;
		for (const TPair<FZoneLaneKey, FZoneLaneTagChange>& Tag : Tags->Lanes)
		{
			FZoneLaneKey Key = Tag.Key;
			Key.Road = Second;
			SecondTags.Lanes.Add(Key, Tag.Value);
		}
		LaneTags.Add(Second, MoveTemp(SecondTags));
	}

	Changed.Add(Id);
	Changed.Add(Second);
	ReplaceEnd(FZoneRoadEndRef(Id, EZoneRoadEnd::End), FZoneRoadEndRef(Second, EZoneRoadEnd::End));
	UpdateJunctionsOf(Second);
	return Second;
}

bool FZoneRoadNetwork::MergeRoads(const FZoneRoadId Id, const FZoneRoadId Other)
{
	using namespace UE::ZoneGraphRegions;

	const FZoneRoad* A = Roads.Find(Id);
	const FZoneRoad* B = Roads.Find(Other);
	if (!A || !B || Id == Other || A->Type != EZoneRoadType::Road || B->Type != EZoneRoadType::Road || A->Tags != B->Tags || !(A->Profile == B->Profile))
	{
		return false;
	}

	bool bAppend = true;
	bool bReversed = false;
	if (Meet(A->Points.Last(), B->Points[0]))
	{
		// `Other` goes on where this road ends
	}
	else if (Meet(A->Points.Last(), B->Points.Last()))
	{
		bReversed = true;
	}
	else if (Meet(B->Points.Last(), A->Points[0]))
	{
		bAppend = false;
	}
	else if (Meet(B->Points[0], A->Points[0]))
	{
		bAppend = false;
		bReversed = true;
	}
	else
	{
		return false;
	}

	int32 NumLanes = 0;
	const FZoneRoadProfile* Made = Profiles.Find(A->Profile.ID);
	if (bReversed)
	{
		const FZoneLaneProfile* Profile = FindProfile(A->Profile);
		if (!Profile || !IsMirrorSymmetrical(*Profile))
		{
			return false;
		}
		NumLanes = Profile->Lanes.Num();
	}

	// The tag changes must be the same on both sides of the joint
	const FZoneRoadLaneTags* TagsA = LaneTags.Find(Id);
	const FZoneRoadLaneTags* TagsB = LaneTags.Find(Other);
	if ((TagsA ? TagsA->Lanes.Num() : 0) != (TagsB ? TagsB->Lanes.Num() : 0))
	{
		return false;
	}
	if (TagsB)
	{
		for (const TPair<FZoneLaneKey, FZoneLaneTagChange>& Tag : TagsB->Lanes)
		{
			FZoneLaneKey Key = Tag.Key;
			Key.Road = Id;
			if (bReversed)
			{
				Swap(Key.StartEntry, Key.EndEntry);
				const int32 Opposite = NumLanes - 1 - (Made ? Made->LaneIds.Find(Key.Lane) : Key.Lane);
				Key.Lane = Made && Made->LaneIds.IsValidIndex(Opposite) ? Made->LaneIds[Opposite] : Opposite;
			}
			const FZoneLaneTagChange* Same = TagsA->Lanes.Find(Key);
			if (!Same || !(*Same == Tag.Value))
			{
				return false;
			}
		}
	}

	TArray<FZoneRoadPoint> Added = B->Points;
	if (bReversed)
	{
		ReversePoints(Added);
	}
	TArray<FZoneRoadPoint> Points = bAppend ? A->Points : Added;
	const TArray<FZoneRoadPoint>& Rest = bAppend ? Added : A->Points;
	Points.Last() = JoinPoints(Points.Last(), Rest[0]);
	Points.Append(Rest.GetData() + 1, Rest.Num() - 1);
	if (Meet(Points[0], Points.Last()) && Points.Num() > 2)
	{
		// The other ends meet as well: a ring. Its two ends never snap, so they have to be the same.
		Points[0].Position = Points.Last().Position = (Points[0].Position + Points.Last().Position) * 0.5;
	}

	// What was connected to the far end of `Other` is now connected to this road
	const EZoneRoadEnd FarEnd = (bAppend != bReversed) ? EZoneRoadEnd::End : EZoneRoadEnd::Start;
	const FZoneRoadEndRef JoinedEnd(Id, bAppend ? EZoneRoadEnd::End : EZoneRoadEnd::Start);
	for (TPair<FZoneRoadId, FZoneRoad>& Junction : Roads)
	{
		// The joint is no end any more
		if (ReleaseEntries(Junction.Value, [&JoinedEnd](const FZoneRoadJunctionEntry& Entry) { return Entry.Road == JoinedEnd; }))
		{
			Changed.Add(Junction.Key);
		}
	}
	ReplaceEnd(FZoneRoadEndRef(Other, FarEnd), JoinedEnd);

	Roads[Id].Points = MoveTemp(Points);
	Changed.Add(Id);
	UpdateJunctionsOf(Id);
	return DestroyRoad(Other);
}

FZoneRoadId FZoneRoadNetwork::CreateJunction(TConstArrayView<FZoneRoadEndRef> Ends, const FZoneGraphTagMask Tags, const EZoneShapePolygonRoutingType Routing)
{
	const FZoneRoadId Id(++LastRoadId);
	FZoneRoad& Junction = Roads.Add(Id);
	Junction.Type = EZoneRoadType::Junction;
	Junction.Tags = Tags;
	Junction.Routing = Routing;
	SetJunctionEnds(Id, Ends);
	return Id;
}

bool FZoneRoadNetwork::SetJunctionEnds(const FZoneRoadId Junction, TConstArrayView<FZoneRoadEndRef> Ends)
{
	FZoneRoad* Road = Roads.Find(Junction);
	if (!Road || Road->Type != EZoneRoadType::Junction)
	{
		return false;
	}

	TArray<FZoneRoadJunctionEntry> Entries;
	for (const FZoneRoadEndRef& End : Ends)
	{
		if (Entries.ContainsByPredicate([&End](const FZoneRoadJunctionEntry& Entry) { return Entry.Road == End; }))
		{
			continue;
		}
		FZoneRoadJunctionEntry Entry;
		if (const FZoneRoadJunctionEntry* Known = Road->Entries.FindByPredicate([&End](const FZoneRoadJunctionEntry& Old) { return Old.Road == End; }))
		{
			Entry = *Known;
		}
		else
		{
			Entry.Road = End;
			Entry.Id = Road->NextEntryId++;
		}
		if (UpdateEntry(Entry))
		{
			Entries.Add(Entry);
		}
	}
	for (const FZoneRoadJunctionEntry& Old : Road->Entries)
	{
		if (Old.bOpening && !Entries.ContainsByPredicate([&Old](const FZoneRoadJunctionEntry& Entry) { return Entry.Id == Old.Id; }))
		{
			Entries.Add_GetRef(Old).Road = FZoneRoadEndRef();
		}
	}
	Road->Entries = MoveTemp(Entries);
	Changed.Add(Junction);
	return true;
}

bool FZoneRoadNetwork::SetTurnRestrictions(const FZoneRoadId Junction, const FZoneRoadEndRef& End, const EZoneShapeLaneConnectionRestrictions Restrictions, const float InnerTurnRadius)
{
	FZoneRoad* Road = Roads.Find(Junction);
	FZoneRoadJunctionEntry* Entry = Road ? Road->Entries.FindByPredicate([&End](const FZoneRoadJunctionEntry& Other) { return Other.Road == End; }) : nullptr;
	if (!Entry || !FMath::IsFinite(InnerTurnRadius))
	{
		return false;
	}
	Entry->Restrictions = static_cast<int32>(Restrictions);
	Entry->InnerTurnRadius = FMath::Max(0.0f, InnerTurnRadius);
	Changed.Add(Junction);
	return true;
}

void FZoneRoadNetwork::SetLaneTags(const FZoneLaneKey& Lane, const FZoneLaneTagChange& Change)
{
	if (!Roads.Contains(Lane.Road) || GetLaneTags(Lane) == Change)
	{
		return;
	}
	FZoneRoadLaneTags& Tags = LaneTags.FindOrAdd(Lane.Road);
	if (Change.IsEmpty())
	{
		Tags.Lanes.Remove(Lane);
		if (Tags.Lanes.IsEmpty())
		{
			LaneTags.Remove(Lane.Road);
		}
	}
	else
	{
		Tags.Lanes.Add(Lane, Change);
	}
	Changed.Add(Lane.Road);
}

FZoneLaneTagChange FZoneRoadNetwork::GetLaneTags(const FZoneLaneKey& Lane) const
{
	const FZoneRoadLaneTags* Tags = LaneTags.Find(Lane.Road);
	const FZoneLaneTagChange* Change = Tags ? Tags->Lanes.Find(Lane) : nullptr;
	return Change ? *Change : FZoneLaneTagChange();
}

const TMap<FZoneLaneKey, FZoneLaneTagChange>* FZoneRoadNetwork::FindLaneTags(const FZoneRoadId Id) const
{
	const FZoneRoadLaneTags* Tags = LaneTags.Find(Id);
	return Tags ? &Tags->Lanes : nullptr;
}

bool FZoneRoadNetwork::FindNearestRoad(const FVector& Position, const double MaxDistance, FZoneRoadId& OutRoad, int32& OutSegment, float& OutTime, FVector& OutPosition,
	const FZoneRoadId Ignore) const
{
	double BestSquared = FMath::Square(MaxDistance);
	bool bFound = false;
	for (const TPair<FZoneRoadId, FZoneRoad>& Road : Roads)
	{
		if (Road.Key == Ignore)
		{
			continue;
		}
		for (int32 Segment = 0; Segment + 1 < Road.Value.Points.Num(); ++Segment)
		{
			// The curve lies within its control points
			const UE::ZoneGraphRegions::FCurve Curve(Road.Value.Points[Segment], Road.Value.Points[Segment + 1]);
			const FVector Controls[] = {Curve.P0, Curve.P1, Curve.P2, Curve.P3};
			if (FBox(Controls, UE_ARRAY_COUNT(Controls)).ComputeSquaredDistanceToPoint(Position) > BestSquared)
			{
				continue;
			}
			FVector Closest;
			float Time = 0.0f;
			UE::CubicBezier::ClosestPointApproximate(Position, Curve.P0, Curve.P1, Curve.P2, Curve.P3, Closest, Time);
			const double Squared = FVector::DistSquared(Position, Closest);
			if (Squared <= BestSquared)
			{
				BestSquared = Squared;
				OutRoad = Road.Key;
				OutSegment = Segment;
				OutTime = Time;
				OutPosition = Closest;
				bFound = true;
			}
		}
	}
	return bFound;
}

TArray<FZoneRoadId> FZoneRoadNetwork::TakeChanges()
{
	TArray<FZoneRoadId> Result = Changed.Array();
	Result.Sort();
	Changed.Reset();
	return Result;
}

void FZoneRoadNetwork::MarkAllChanged()
{
	for (const TPair<FZoneRoadId, FZoneRoad>& Road : Roads)
	{
		Changed.Add(Road.Key);
	}
}

float FZoneRoadNetwork::GetSetback(const float Width, const float NextWidth, const float Angle, const float Radius)
{
	constexpr float MinAngle = 20.0f;
	constexpr float MaxCornerAngle = 160.0f; // nearly parallel edges meet far away or never
	const float Radians = FMath::DegreesToRadians(FMath::Clamp(Angle, MinAngle, 180.0f));
	const float Corner = Radians < FMath::DegreesToRadians(MaxCornerAngle) ? (NextWidth + Width * FMath::Cos(Radians)) * 0.5f / FMath::Sin(Radians) : 0.0f;
	return FMath::Max(0.0f, Corner + Radius / FMath::Tan(Radians * 0.5f));
}

TArray<FZoneRoadPoint> FZoneRoadNetwork::MakeSmoothPoints(TConstArrayView<FVector> Positions)
{
	TArray<FZoneRoadPoint> Points;
	for (const FVector& Position : Positions)
	{
		Points.Emplace_GetRef().Position = Position;
	}
	for (int32 Index = 1; Index + 1 < Points.Num(); ++Index)
	{
		const FVector Direction = (Positions[Index + 1] - Positions[Index - 1]).GetSafeNormal();
		Points[Index].InControl = -Direction * FVector::Dist(Positions[Index - 1], Positions[Index]) / 3.0;
		Points[Index].OutControl = Direction * FVector::Dist(Positions[Index], Positions[Index + 1]) / 3.0;
	}
	if (Points.Num() >= 2)
	{
		const int32 Last = Points.Num() - 1;
		Points[0].OutControl = (Points[1].Position + Points[1].InControl - Points[0].Position) * 0.5;
		Points[Last].InControl = (Points[Last - 1].Position + Points[Last - 1].OutControl - Points[Last].Position) * 0.5;
	}
	return Points;
}

bool FZoneRoadNetwork::UpdateEntry(FZoneRoadJunctionEntry& Entry) const
{
	const FZoneRoad* Road = Roads.Find(Entry.Road.Road);
	if (!Road || Road->Type != EZoneRoadType::Road)
	{
		return false;
	}
	const bool bStart = Entry.Road.End == EZoneRoadEnd::Start;
	const FZoneRoadPoint& Point = Road->GetEndPoint(Entry.Road.End);
	Entry.Position = Point.Position;
	Entry.Forward = bStart ? -Road->GetForward(Entry.Road.End) : Road->GetForward(Entry.Road.End);
	Entry.Up = Point.Up;
	Entry.Profile = Road->Profile;
	Entry.bReverseProfile = bStart;
	return true;
}

void FZoneRoadNetwork::UpdateJunctionsOf(const FZoneRoadId Road)
{
	for (TPair<FZoneRoadId, FZoneRoad>& Junction : Roads)
	{
		TArray<FZoneRoadJunctionEntry>& Entries = Junction.Value.Entries;
		if (!Entries.ContainsByPredicate([Road](const FZoneRoadJunctionEntry& Entry) { return Entry.Road.Road == Road; }))
		{
			continue;
		}
		ReleaseEntries(Junction.Value, [this, Road](FZoneRoadJunctionEntry& Entry) { return Entry.Road.Road == Road && !UpdateEntry(Entry); });
		Changed.Add(Junction.Key);
	}
}

void FZoneRoadNetwork::ReplaceEnd(const FZoneRoadEndRef& From, const FZoneRoadEndRef& To)
{
	for (TPair<FZoneRoadId, FZoneRoad>& Junction : Roads)
	{
		for (FZoneRoadJunctionEntry& Entry : Junction.Value.Entries)
		{
			if (Entry.Road == From)
			{
				Entry.Road = To;
				Changed.Add(Junction.Key);
			}
		}
	}
}
