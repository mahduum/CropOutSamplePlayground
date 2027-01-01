#include "Mutants/CropoutMutantData.h"
#include "DynamicMeshActor.h"
#include "Engine/World.h"
#include "Mass/CropoutMassSettings.h"
#include "MassEntityConfigAsset.h"
#include "Materials/MaterialInterface.h"
#if WITH_EDITOR
#include "Misc/DataValidation.h"
#endif

#define LOCTEXT_NAMESPACE "CropoutMutantData"

const UCropoutMutantData* UCropoutMutantData::FindFor(const UWorld& World)
{
	TArray<TSoftObjectPtr<UCropoutMutantData>> Candidates = GetDefault<UCropoutMassSettings>()->OtherMutantData;
	Candidates.Insert(GetDefault<UCropoutMassSettings>()->MutantData, 0);
	// In the editor the game runs in a copy of the map with a prefix in its name.
	const FString Package = UWorld::RemovePIEPrefix(World.GetOutermost()->GetName());
	for (const TSoftObjectPtr<UCropoutMutantData>& Candidate : Candidates)
	{
		const UCropoutMutantData* Data = Candidate.LoadSynchronous();
		if (Data && Data->Maps.ContainsByPredicate([&Package](const TSoftObjectPtr<UWorld>& Map) { return Map.GetLongPackageName() == Package; }))
		{
			return Data;
		}
	}
	return nullptr;
}

FString UCropoutMutantData::GetSaveSlotForMap(const UObject* WorldContext)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	const UCropoutMutantData* Data = World ? FindFor(*World) : nullptr;
	return (Data ? Data : GetDefault<UCropoutMutantData>())->SaveSlot;
}

#if WITH_EDITOR
EDataValidationResult UCropoutMutantData::IsDataValid(FDataValidationContext& Context) const
{
	const EDataValidationResult Result = Super::IsDataValid(Context);
	if (Maps.IsEmpty())
	{
		Context.AddWarning(LOCTEXT("NoMaps", "Maps is empty: there will be no night and no mutants."));
	}
	if (IslandClass.IsNull())
	{
		Context.AddError(LOCTEXT("NoIsland", "Island Class is not set: tunnels need to know where land is."));
	}
	if (Day.NightStartHour <= Day.DayStartHour)
	{
		Context.AddError(LOCTEXT("NightBeforeDay", "Night Start Hour must be later than Day Start Hour."));
	}
	if (Tunnels.JoinDistance < Tunnels.GetRadius())
	{
		Context.AddWarning(LOCTEXT("JoinTooSmall", "Join Distance is smaller than the tunnel radius: tunnels can cut through each other."));
	}
	if (MutantConfig.IsNull())
	{
		Context.AddError(LOCTEXT("NoMutants", "Mutant Config is not set: the nest will be empty."));
	}
	if (!View.EchoMaterials.Contains(View.VillagerSense))
	{
		Context.AddError(LOCTEXT("NoEcho", "Echo Materials has none for Villager Sense: during an attack the player would see the normal picture."));
	}
	return Context.GetNumErrors() > 0 ? EDataValidationResult::Invalid : Result;
}
#endif

#undef LOCTEXT_NAMESPACE
