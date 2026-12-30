#pragma once

#include "Subsystems/WorldSubsystem.h"
#include "ZoneGraphRegionMassSubsystem.generated.h"

struct FZoneGraphRegionPublish;

/** What the last publish did to the agents. */
struct FZoneGraphRegionAgentStats
{
	/** Still on the same lane, only its handle changed. */
	int32 Kept = 0;

	/** Put on a lane again because their lane changed or was removed, or because they had none. */
	int32 Moved = 0;

	/** Without a lane: they stand still until a later publish brings one near them. */
	int32 Lost = 0;
};

/**
 * Keeps Mass agents on their lanes when regions are rebuilt. Agents need nothing special: everything that follows lanes with the fragments of the engine
 * is updated. An agent whose lane is gone goes to the nearest one its navigation trait allows within the query radius of that trait.
 */
UCLASS(MinimalAPI)
class UZoneGraphRegionMassSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	//~ Begin USubsystem interface
	ZONEGRAPHREGIONSMASS_API virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	ZONEGRAPHREGIONSMASS_API virtual void Deinitialize() override;
	//~ End USubsystem interface

	const FZoneGraphRegionAgentStats& GetLastStats() const { return LastStats; }

protected:
	ZONEGRAPHREGIONSMASS_API virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	void OnPrePublish();
	void OnPublished(const FZoneGraphRegionPublish& Publish);

	FZoneGraphRegionAgentStats LastStats;
	FDelegateHandle PrePublishHandle;
	FDelegateHandle PublishedHandle;
};
