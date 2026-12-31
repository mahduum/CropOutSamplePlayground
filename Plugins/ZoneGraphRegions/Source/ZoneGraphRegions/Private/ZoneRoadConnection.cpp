#include "ZoneRoadConnection.h"
#include "ZoneGraphSettings.h"
#include "ZoneRoadCurve.h"
#include "ZoneRoadNetwork.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(ZoneRoadConnection)

bool FZoneRoadConnection::IsSameAs(const FZoneRoadConnection& Other) const
{
	constexpr double MaxStep = 1000.0;
	return Type == EZoneRoadConnectionType::AddLane ? Other.Type == Type : Type == Other.Type && Road == Other.Road && End == Other.End && Entry == Other.Entry
		&& (Type != EZoneRoadConnectionType::RoadMiddle || FVector::DistSquared(Position, Other.Position) < FMath::Square(MaxStep));
}

static int32 FindSameOption(TConstArrayView<FZoneRoadConnection> Options, const FZoneRoadConnection& Option)
{
	int32 Best = INDEX_NONE;
	for (int32 Index = 0; Index < Options.Num(); ++Index)
	{
		if (Options[Index].IsSameAs(Option)
			&& (Best == INDEX_NONE || FVector::DistSquared(Options[Index].Position, Option.Position) < FVector::DistSquared(Options[Best].Position, Option.Position)))
		{
			Best = Index;
		}
	}
	return Best;
}

void FZoneRoadConnectionChoice::Reset()
{
	Options.Reset();
	Selected = INDEX_NONE;
	bSelectedByPlayer = false;
}

void FZoneRoadConnectionChoice::Update(TArray<FZoneRoadConnection> Found, const double MaxDistance)
{
	const FZoneRoadConnection Old = GetSelected();
	TArray<FZoneRoadConnection> Next;
	if (bSelectedByPlayer)
	{
		for (const FZoneRoadConnection& Option : Options)
		{
			const int32 Same = FindSameOption(Found, Option);
			if (Same != INDEX_NONE && (Found[Same].Distance <= MaxDistance || Option.IsSameAs(Old)))
			{
				Next.Add(Found[Same]);
				Found.RemoveAt(Same);
			}
		}
	}
	for (const FZoneRoadConnection& Option : Found)
	{
		if (Option.Distance <= MaxDistance)
		{
			Next.Add(Option);
		}
	}
	Options = MoveTemp(Next);

	Selected = bSelectedByPlayer ? FindSameOption(Options, Old) : INDEX_NONE;
	if (Selected == INDEX_NONE)
	{
		bSelectedByPlayer = false;
		Selected = Options.IndexOfByPredicate([](const FZoneRoadConnection& Option) { return Option.Problem == EZoneRoadProblem::None; });
		if (Selected == INDEX_NONE && !Options.IsEmpty())
		{
			Selected = 0;
		}
	}
}

void FZoneRoadConnectionChoice::SelectNext()
{
	for (int32 Step = 1; Step < Options.Num(); ++Step)
	{
		const int32 Next = (Selected + Step) % Options.Num();
		if (Options[Next].Problem == EZoneRoadProblem::None)
		{
			Select(Next);
			return;
		}
	}
}

void FZoneRoadConnectionChoice::Select(const int32 Index)
{
	if (Options.IsValidIndex(Index))
	{
		Selected = Index;
		bSelectedByPlayer = true;
	}
}

namespace UE::ZoneGraphRegions
{
double GetWidth(const FZoneRoadNetwork& Network, const FZoneLaneProfileRef& Ref)
{
	const FZoneLaneProfile* Profile = Network.FindProfile(Ref);
	return Profile ? Profile->GetLanesTotalWidth() : 0.0;
}

double GetAngle(const FVector& A, const FVector& B)
{
	return FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(A.GetSafeNormal(), B.GetSafeNormal()), -1.0, 1.0)));
}

FVector GetOutward(const FZoneRoad& Road, const EZoneRoadEnd End)
{
	return End == EZoneRoadEnd::Start ? -Road.GetForward(End) : Road.GetForward(End);
}

FVector GetLanePlace(const FZoneRoad& Road, const EZoneRoadEnd End, const FZoneLaneProfile& Profile, const int32 First, const int32 Num)
{
	// Lanes are listed from the right edge to the left one
	double FromRight = 0.0;
	for (int32 Index = 0; Index < First + Num; ++Index)
	{
		FromRight += Profile.Lanes[Index].Width * (Index < First ? 1.0 : 0.5);
	}
	const FZoneRoadPoint& Point = Road.GetEndPoint(End);
	const FVector Right = FVector::CrossProduct(Point.Up, Road.GetForward(End)).GetSafeNormal();
	return Point.Position + Right * (Profile.GetLanesTotalWidth() * 0.5 - FromRight);
}

bool FitsOpening(const FZoneRoadNetwork& Network, const FZoneLaneProfileRef& Ref, const EZoneRoadEnd End, const FZoneRoadJunctionEntry& Entry)
{
	const FZoneLaneProfile* Profile = Network.FindProfile(Ref);
	return Profile && Network.HaveSameLanes(Ref, Entry.Profile) && (Entry.bReverseProfile == (End == EZoneRoadEnd::Start) || IsMirrorSymmetrical(*Profile));
}

/** The same test as the builder makes for two connectors. */
static bool IsLinkedWithOpening(const FZoneRoadNetwork& Network, const FZoneRoad& Road, const EZoneRoadEnd End, const FZoneRoadJunctionEntry& Entry)
{
	const FZoneGraphBuildSettings& Build = GetDefault<UZoneGraphSettings>()->GetBuildSettings();
	return FVector::Dist(Road.GetEndPoint(End).Position, Entry.Position) <= Build.ConnectionSnapDistance && FitsOpening(Network, Road.Profile, End, Entry)
		&& GetAngle(GetOutward(Road, End), Entry.Forward) <= Build.ConnectionSnapAngle;
}
}

FZoneRoadId FZoneRoadNetwork::FindJunctionOf(const FZoneRoadEndRef& End) const
{
	for (const TPair<FZoneRoadId, FZoneRoad>& Road : Roads)
	{
		if (Road.Value.Entries.ContainsByPredicate([&End](const FZoneRoadJunctionEntry& Entry) { return Entry.Road == End; }))
		{
			return Road.Key;
		}
	}
	return FZoneRoadId();
}

bool FZoneRoadNetwork::IsAtJunction(const FZoneRoadEndRef& End) const
{
	const FZoneRoad* Road = Roads.Find(End.Road);
	if (!Road || Road->Type != EZoneRoadType::Road)
	{
		return false;
	}
	for (const TPair<FZoneRoadId, FZoneRoad>& Junction : Roads)
	{
		for (const FZoneRoadJunctionEntry& Entry : Junction.Value.Entries)
		{
			if (Entry.IsOpen() ? UE::ZoneGraphRegions::IsLinkedWithOpening(*this, *Road, End.End, Entry) : Entry.Road == End)
			{
				return true;
			}
		}
	}
	return false;
}

TArray<FZoneRoadEndRef> FZoneRoadNetwork::FindLooseEnds(const FVector& Position) const
{
	const double SnapSquared = FMath::Square(GetDefault<UZoneGraphSettings>()->GetBuildSettings().ConnectionSnapDistance);
	TArray<FZoneRoadEndRef> Ends;
	for (const TPair<FZoneRoadId, FZoneRoad>& Road : Roads)
	{
		if (Road.Value.Type != EZoneRoadType::Road)
		{
			continue;
		}
		for (const EZoneRoadEnd End : {EZoneRoadEnd::Start, EZoneRoadEnd::End})
		{
			const FZoneRoadEndRef Ref(Road.Key, End);
			if (FVector::DistSquared(Road.Value.GetEndPoint(End).Position, Position) <= SnapSquared && !IsAtJunction(Ref))
			{
				Ends.Add(Ref);
			}
		}
	}
	Ends.Sort([](const FZoneRoadEndRef& A, const FZoneRoadEndRef& B) { return A.Road == B.Road ? A.End < B.End : A.Road < B.Road; });
	return Ends;
}

bool FZoneRoadNetwork::IsOpeningFree(const FZoneRoadId Junction, const FZoneRoadJunctionEntry& Entry) const
{
	if (!Entry.IsOpen())
	{
		return false;
	}
	const FZoneGraphBuildSettings& Build = GetDefault<UZoneGraphSettings>()->GetBuildSettings();
	for (const TPair<FZoneRoadId, FZoneRoad>& Road : Roads)
	{
		if (Road.Value.Type == EZoneRoadType::Road)
		{
			for (const EZoneRoadEnd End : {EZoneRoadEnd::Start, EZoneRoadEnd::End})
			{
				if (UE::ZoneGraphRegions::IsLinkedWithOpening(*this, Road.Value, End, Entry))
				{
					return false;
				}
			}
		}
		else if (Road.Key != Junction && Road.Value.Entries.ContainsByPredicate([&](const FZoneRoadJunctionEntry& Other)
			{ return FVector::Dist(Other.Position, Entry.Position) <= Build.ConnectionSnapDistance; }))
		{
			return false; // two crossings, opening to opening
		}
	}
	return true;
}

bool FZoneRoadNetwork::UseOpening(const FZoneRoadId Junction, const int32 EntryId, const FZoneRoadEndRef& End)
{
	FZoneRoad* Road = Roads.Find(Junction);
	FZoneRoadJunctionEntry* Entry = Road ? Road->Entries.FindByPredicate([EntryId](const FZoneRoadJunctionEntry& Other) { return Other.Id == EntryId; }) : nullptr;
	if (!Entry || !Entry->IsOpen() || !Roads.Contains(End.Road) || FindJunctionOf(End).IsValid())
	{
		return false;
	}
	Entry->Road = End;
	if (!UpdateEntry(*Entry))
	{
		Entry->Road = FZoneRoadEndRef();
		return false;
	}
	Changed.Add(Junction);
	return true;
}

void FZoneRoadNetwork::BindOpenings(const FZoneRoadId Junction)
{
	FZoneRoad* Found = Roads.Find(Junction);
	for (int32 Index = 0; Found && Index < Found->Entries.Num(); ++Index)
	{
		for (const TPair<FZoneRoadId, FZoneRoad>& Road : Roads)
		{
			for (const EZoneRoadEnd End : {EZoneRoadEnd::Start, EZoneRoadEnd::End})
			{
				if (Road.Value.Type == EZoneRoadType::Road && Found->Entries[Index].IsOpen() && UE::ZoneGraphRegions::IsLinkedWithOpening(*this, Road.Value, End, Found->Entries[Index]))
				{
					UseOpening(Junction, Found->Entries[Index].Id, FZoneRoadEndRef(Road.Key, End));
				}
			}
		}
	}
}

FZoneRoadNetwork FZoneRoadNetwork::CopyNearby(const FBox& Box) const
{
	TSet<FZoneRoadId> Nearby;
	for (const TPair<FZoneRoadId, FZoneRoad>& Road : Roads)
	{
		FBox Bounds(ForceInit);
		for (const FZoneRoadPoint& Point : Road.Value.Points)
		{
			// The curve lies within its control points
			Bounds += Point.Position;
			Bounds += Point.Position + Point.InControl;
			Bounds += Point.Position + Point.OutControl;
		}
		for (const FZoneRoadJunctionEntry& Entry : Road.Value.Entries)
		{
			Bounds += Entry.Position;
		}
		if (Bounds.IsValid && Bounds.Intersect(Box))
		{
			Nearby.Add(Road.Key);
		}
	}
	return CopyRoads(MoveTemp(Nearby));
}

FZoneRoadNetwork FZoneRoadNetwork::CopyRoads(TSet<FZoneRoadId> Ids) const
{
	// The junctions of these roads, and then all roads of those junctions: otherwise their entries would be dropped
	TArray<FZoneRoadId> Neighbours;
	for (const TPair<FZoneRoadId, FZoneRoad>& Junction : Roads)
	{
		if (Junction.Value.Type == EZoneRoadType::Junction
			&& (Ids.Contains(Junction.Key) || Junction.Value.Entries.ContainsByPredicate([&Ids](const FZoneRoadJunctionEntry& Entry) { return Ids.Contains(Entry.Road.Road); })))
		{
			Neighbours.Add(Junction.Key);
			for (const FZoneRoadJunctionEntry& Entry : Junction.Value.Entries)
			{
				Neighbours.Add(Entry.Road.Road);
			}
		}
	}
	Ids.Append(Neighbours);

	FZoneRoadNetwork Copy;
	Copy.LastRoadId = LastRoadId;
	Copy.Profiles = Profiles;
	for (const FZoneRoadId Id : Ids)
	{
		if (const FZoneRoad* Road = Roads.Find(Id))
		{
			Copy.Roads.Add(Id, *Road);
			if (const FZoneRoadLaneTags* Tags = LaneTags.Find(Id))
			{
				Copy.LaneTags.Add(Id, *Tags);
			}
		}
	}
	return Copy;
}

bool FZoneRoadNetwork::ApplyChanges(const FZoneRoadNetwork& Before, const FZoneRoadNetwork& After)
{
	const auto IsSame = [](const auto* A, const auto* B, auto&& Compare) { return A && B ? Compare(*A, *B) : !A && !B; };
	if (LastRoadId != Before.LastRoadId)
	{
		return false;
	}
	for (const FZoneRoadId Id : After.Changed)
	{
		if (!IsSame(Roads.Find(Id), Before.Roads.Find(Id), [](const FZoneRoad& A, const FZoneRoad& B) { return FZoneRoad::StaticStruct()->CompareScriptStruct(&A, &B, PPF_None); })
			|| !IsSame(LaneTags.Find(Id), Before.LaneTags.Find(Id), [](const FZoneRoadLaneTags& A, const FZoneRoadLaneTags& B) { return A.Lanes.OrderIndependentCompareEqual(B.Lanes); }))
		{
			return false;
		}
	}
	for (const FZoneRoadId Id : After.Changed)
	{
		if (const FZoneRoad* Road = After.Roads.Find(Id))
		{
			Roads.Add(Id, *Road);
		}
		else
		{
			Roads.Remove(Id);
		}
		if (const FZoneRoadLaneTags* Tags = After.LaneTags.Find(Id))
		{
			LaneTags.Add(Id, *Tags);
		}
		else
		{
			LaneTags.Remove(Id);
		}
	}
	// Only lanes that are used: a plan also tries others
	const auto AddUsedProfile = [this, &After](const FZoneLaneProfileRef& Profile)
	{
		if (const FZoneRoadProfile* Made = After.Profiles.Find(Profile.ID))
		{
			Profiles.Add(Profile.ID, *Made);
		}
	};
	for (const FZoneRoadId Id : After.Changed)
	{
		if (const FZoneRoad* Road = Roads.Find(Id))
		{
			AddUsedProfile(Road->Profile);
			for (const FZoneRoadJunctionEntry& Entry : Road->Entries)
			{
				AddUsedProfile(Entry.Profile);
			}
		}
	}
	LastRoadId = After.LastRoadId;
	Changed.Append(After.Changed);
	return true;
}
