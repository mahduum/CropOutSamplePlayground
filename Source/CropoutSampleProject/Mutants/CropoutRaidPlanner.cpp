#include "Mutants/CropoutRaidPlanner.h"
#include "Mutants/CropoutTunnelNetwork.h"

FCropoutRaidPlan CropoutRaidPlanner::ChooseExit(const FCropoutTunnelNetwork& Network, const TConstArrayView<FVector> Villagers, const double HuntRadius,
	const TFunctionRef<bool(const FVector& Above, FVector& OutHole)> CanOpen)
{
	struct FCandidate
	{
		int32 Node = INDEX_NONE;
		int32 Villagers = 0;
		/** Of all villagers in reach together. */
		double Distance = 0.0;
	};
	TArray<FCandidate> Candidates;
	const TArray<FCropoutTunnelNode>& Nodes = Network.GetRecord().Nodes;
	for (int32 Node = 0; Node < Nodes.Num(); ++Node)
	{
		FCandidate Candidate;
		Candidate.Node = Node;
		for (const FVector& Villager : Villagers)
		{
			const double Distance = FVector::Dist2D(Villager, Nodes[Node].Location);
			if (Distance <= HuntRadius)
			{
				++Candidate.Villagers;
				Candidate.Distance += Distance;
			}
		}
		if (Candidate.Villagers > 0)
		{
			Candidates.Add(Candidate);
		}
	}
	Candidates.Sort([](const FCandidate& A, const FCandidate& B)
	{
		return A.Villagers != B.Villagers ? A.Villagers > B.Villagers : A.Distance < B.Distance;
	});

	FCropoutRaidPlan Plan;
	for (const FCandidate& Candidate : Candidates)
	{
		if (CanOpen(Nodes[Candidate.Node].Location, Plan.Hole))
		{
			Plan.ExitNode = Candidate.Node;
			break;
		}
	}
	return Plan;
}

int32 CropoutRaidPlanner::GetRaiderCount(const FCropoutRaidSettings& Settings, const int32 MutantsAtHome, const int32 VillagersInReach, const int32 AllVillagers)
{
	return FMath::Max(0, FMath::Min(FMath::Min(Settings.MaxRaiders, MutantsAtHome), FMath::Min(VillagersInReach, AllVillagers - Settings.VillagersLeftAlone)));
}
