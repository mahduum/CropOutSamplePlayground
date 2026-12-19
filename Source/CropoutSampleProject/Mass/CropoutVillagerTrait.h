#pragma once

// A trait is a building block of an entity config asset. The asset is a list of traits, and the sum of what they add is
// the entity TEMPLATE from which villagers are spawned. DA_VillagerEntityConfig has eight:
//
//   Cropout Villager        our own data (this class)
//   Movement                velocity and forces, maximum speed
//   Steering                turns "go there" (FMassMoveTargetFragment) into a velocity, also while standing
//   Smooth Orientation      turns the villager
//   NavMesh Navigation      path data for walking on the NavMesh
//   LOD Collector           distance to the camera
//   Movable Visualization   which actor represents the entity at which distance
//   StateTree               the behaviour asset, ST_VillagerMass
//
// Traits mostly add DATA only. What happens with it is up to processors, which find their entities by that data. This is
// the main difference to components: adding Steering does not add code to the villager, it makes the villager match the
// query of a steering processor that is running anyway.

#include "MassEntityTraitBase.h"
#include "Mass/CropoutMassTypes.h"
#include "CropoutVillagerTrait.generated.h"

/** Makes an entity a Cropout villager: job, carried resource, hunger, avatar state. */
UCLASS(meta = (DisplayName = "Cropout Villager"))
class CROPOUTSAMPLEPROJECT_API UCropoutVillagerTrait : public UMassEntityTraitBase
{
	GENERATED_BODY()

protected:
	virtual void BuildTemplate(FMassEntityTemplateBuildContext& BuildContext, const UWorld& World) const override;

	UPROPERTY(EditAnywhere, Category = "Cropout", meta = (ShowOnlyInnerProperties))
	FCropoutVillagerParameters Parameters;
};
