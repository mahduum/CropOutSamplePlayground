#pragma once

// The game mode (stock, villager spawning, end of game) and the game instance (saving) are still Blueprints, and C++
// cannot include a Blueprint. This file is the border between the two worlds: it is the only place that
// knows names of Blueprint functions. If one of them is later moved to C++, only this file has to change.

#include "CoreMinimal.h"

/**
 * The only place where C++ calls gameplay functions that are implemented in Blueprint
 * (BP_Interactable and BPI_Resource). Functions are looked up by name. Game thread only.
 * The bool functions return false when the object does not implement the function.
 */
namespace CropoutBlueprintBridge
{
	/** BP_Interactable.Interact: advances the actor and returns a duration or remaining time. */
	bool Interact(AActor& Interactable, double& OutValue);

	void PlayWobble(AActor& Interactable, const FVector& From);
	void EndWobble(AActor& Interactable);

	/** BPI_Resource.Remove Resource: takes one load from a resource or crop. */
	bool TakeResource(UObject& Source, uint8& OutResource, int32& OutQuantity);

	/** BPI_Resource.Add Resource. */
	bool AddResource(UObject& Target, uint8 Resource, int32 Quantity);

	/** BPI_Resource.Remove Target Resource. */
	bool ConsumeResource(UObject& Source, uint8 Resource, int32 Quantity);

	/** BP_GM.Spawn Villagers: a finished house brings its inhabitants. */
	void SpawnVillagers(UObject& GameMode, int32 Count);

	/** BP_GM.End Game: the monument is finished. */
	void EndGame(UObject& GameMode, bool bWin);

	/** BPI_GI.Update All Interactables: writes the save game. */
	void SaveInteractables(UObject& GameInstance);
}
