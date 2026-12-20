#pragma once

#include "MassLODCollectorProcessor.h"
#include "MassRepresentationProcessor.h"
#include "MassVisualizationLODProcessor.h"
#include "CropoutVillagerVisualization.generated.h"

//~ Who decides when a villager has an avatar? Three engine processors, one after the other:
//~
//~   1. LOD collector   measures for every entity: how far from the camera, is it in view?
//~   2. LOD             turns that into a level: High, Medium, Low or Off. Distances and the maximum number per level are
//~                      set on the Movable Visualization trait of DA_VillagerEntityConfig.
//~   3. Visualization   shows what the trait lists for that level. For villagers: the avatar actor for High, Medium and
//~                      Low, nothing for Off. Actors are taken from a pool and returned to it.
//~
//~ The engine ships these classes as templates that are switched off (bAutoRegisterWithProcessingPhases = false). The
//~ traits of the config only add the data, so without the classes below villagers walk around but are never visible, and
//~ no error is logged. Every kind of agent derives its own set, switches it on and limits it to its tag. That way
//~ villagers and, say, animals can have different settings. MassCrowd in the engine does the same for its pedestrians.
//~
//~ A level can also list "Static Mesh Instance": then there is no actor and CropoutInstancedAnimation animates the
//~ instance. Distances and representation per level are set per entity type, on the same trait.

/** Distance and visibility of villagers for the viewers. */
UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutVillagerLODCollectorProcessor : public UMassLODCollectorProcessor
{
	GENERATED_BODY()

public:
	UCropoutVillagerLODCollectorProcessor();

protected:
	virtual void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
};

/** Visual level of detail of villagers. */
UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutVillagerVisualizationLODProcessor : public UMassVisualizationLODProcessor
{
	GENERATED_BODY()

public:
	UCropoutVillagerVisualizationLODProcessor();

protected:
	virtual void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
	virtual void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
	/** Raises villagers near the cursor to the High level. */
	FMassEntityQuery CursorQuery;
};

/** Spawns and releases the avatars of villagers. */
UCLASS()
class CROPOUTSAMPLEPROJECT_API UCropoutVillagerVisualizationProcessor : public UMassVisualizationProcessor
{
	GENERATED_BODY()

public:
	UCropoutVillagerVisualizationProcessor();

protected:
	virtual void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
};
