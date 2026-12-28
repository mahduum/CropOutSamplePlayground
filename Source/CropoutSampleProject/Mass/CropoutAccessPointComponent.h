#pragma once

#include "Components/ArrowComponent.h"
#include "CropoutAccessPointComponent.generated.h"

/**
 * A place where one villager works at (or delivers to) the Blueprint it is added to. Move it to where the villager stands and
 * turn it so that the arrow points where the villager looks: exactly that rotation is used.
 *
 * With at least one of these, villagers use only these places. Without any, places around the object are found while playing.
 *
 * Only a design-time marker for interactables: they are entities, their Blueprint is never spawned. When the game starts, the
 * points are read from the class into FCropoutAccessPointsFragment, and from there into the work slots of every entity of the
 * type (see CropoutWorkAccess.h). Attach it to the root component, or to a component that is attached to it.
 */
UCLASS(ClassGroup = (Cropout), meta = (BlueprintSpawnableComponent, DisplayName = "Cropout Access Point"))
class CROPOUTSAMPLEPROJECT_API UCropoutAccessPointComponent : public UArrowComponent
{
	GENERATED_BODY()

public:
	UCropoutAccessPointComponent();
};
