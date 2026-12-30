#include "Editor.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "Modules/ModuleManager.h"
#include "ZoneGraphDelegates.h"
#include "ZoneGraphRegionsSettings.h"
#include "ZoneRoadLevelCapture.h"

/** Keeps the roads that levels carry for the game up to date with their zone shapes. */
class FZoneGraphRegionsEditorModule final : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		BuildDoneHandle = UE::ZoneGraphDelegates::OnZoneGraphDataBuildDone.AddStatic(&FZoneGraphRegionsEditorModule::OnBuildDone);
		PreBeginPIEHandle = FEditorDelegates::PreBeginPIE.AddStatic(&FZoneGraphRegionsEditorModule::OnPreBeginPIE);
	}

	virtual void ShutdownModule() override
	{
		UE::ZoneGraphDelegates::OnZoneGraphDataBuildDone.Remove(BuildDoneHandle);
		FEditorDelegates::PreBeginPIE.Remove(PreBeginPIEHandle);
	}

private:
	/** Shapes of hidden levels are not registered, so only visible levels can be read. */
	template <typename FunctionType>
	static void ForEachEditedLevel(FunctionType&& Function)
	{
		const UWorld* World = GEditor && GetDefault<UZoneGraphRegionsSettings>()->bUseLevelRoads ? GEditor->GetEditorWorldContext().World() : nullptr;
		if (World)
		{
			for (ULevel* Level : World->GetLevels())
			{
				if (Level && Level->bIsVisible)
				{
					Function(*Level);
				}
			}
		}
	}

	static void OnBuildDone(const FZoneGraphBuildData& BuildData)
	{
		ForEachEditedLevel([](ULevel& Level) { UE::ZoneGraphRegions::UpdateLevelData(Level); });
	}

	/** Play always starts with the shapes as they are now, also if ZoneGraph was not built since. The worlds for play are copied after this. */
	static void OnPreBeginPIE(const bool bIsSimulating)
	{
		ForEachEditedLevel([](ULevel& Level) { UE::ZoneGraphRegions::UpdateLevelData(Level); });
	}

	FDelegateHandle BuildDoneHandle;
	FDelegateHandle PreBeginPIEHandle;
};

IMPLEMENT_MODULE(FZoneGraphRegionsEditorModule, ZoneGraphRegionsEditor)
