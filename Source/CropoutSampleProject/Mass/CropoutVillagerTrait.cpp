#include "Mass/CropoutVillagerTrait.h"
#include "Mass/CropoutNavigation.h"
#include "Mass/CropoutVillagerProcessors.h"
#include "Mass/CropoutWorkAccess.h"
#include "Mass/EntityFragments.h"
#include "Segments/CropoutSegmentVillagers.h"
#include "MassActorSubsystem.h"
#include "MassEntityTemplateRegistry.h"
#include "MassEntityUtils.h"

// Runs once per config and world when the template is built, not for every villager.
void UCropoutVillagerTrait::BuildTemplate(FMassEntityTemplateBuildContext& BuildContext, const UWorld& World) const
{
	FMassEntityManager& EntityManager = UE::Mass::Utils::GetEntityManagerChecked(World);

	// The transform and the link to the actor are engine fragments that other traits of the config need but do not add
	// themselves. Adding a fragment that another trait also adds is fine, the entity still gets only one.
	BuildContext.AddTag<FCropoutVillagerTag>();
	BuildContext.AddFragment<FTransformFragment>();
	BuildContext.AddFragment<FMassActorFragment>();
	BuildContext.AddFragment<FCropoutVillagerVisualFragment>();
	// Where it wants to walk. Answered by UCropoutPathRequestProcessor, see CropoutNavigation.h.
	BuildContext.AddFragment<FCropoutPathRequestFragment>();
	// Its work slot or its spot in a waiting line, see CropoutWorkAccess.h.
	BuildContext.AddFragment<FCropoutAccessFragment>();
	// Its place in the grid the player selects villagers with.
	BuildContext.AddFragment<FCropoutVillagerGridCellFragment>();

	// Its way through the tunnels while it is below ground.
	BuildContext.AddFragment<FCropoutBelowGroundFragment>();

	// Values written here are the start values that every new villager is created with. Values that differ from villager to
	// villager (position, saved job) are set after spawning, in UCropoutVillagerSubsystem::SpawnNow.
	FCropoutVillagerFragment& Villager = BuildContext.AddFragment_GetRef<FCropoutVillagerFragment>();
	Villager.Job = Parameters.DefaultJob;
	Villager.TimeToNextMeal = Parameters.EatInterval;

	// "Get or create": identical values result in the same object, so all villagers of this config share one copy.
	BuildContext.AddConstSharedFragment(EntityManager.GetOrCreateConstSharedFragment(Parameters));
}
