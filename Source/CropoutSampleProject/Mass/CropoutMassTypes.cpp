#include "Mass/CropoutMassTypes.h"

DEFINE_LOG_CATEGORY(LogCropoutMass);

namespace CropoutTags
{
	// A native tag: defined in code, so code and the StateTree asset (event transition on the Root state) cannot disagree
	// about it and it needs no entry in the config files.
	UE_DEFINE_GAMEPLAY_TAG_COMMENT(Villager_JobChanged, "Cropout.Villager.JobChanged", "A villager got a new job or a new target from the player.");
}
