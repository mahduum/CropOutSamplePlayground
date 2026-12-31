#pragma once

#include "UObject/Object.h"
#include "ZoneRoadLaneSelection.h"
#include "ZoneRoadPlanner.h"
#include "ZoneRoadTool.generated.h"

class UZoneGraphRegionSubsystem;

UENUM(BlueprintType)
enum class EZoneRoadToolMode : uint8
{
	Build,
	Remove,
};

/** What is removed under the cursor. */
UENUM(BlueprintType)
enum class EZoneRoadRemovalTarget : uint8
{
	Road,
	Lane,	// Only one lane. The road gets narrower.
};

/**
 * What a player does with roads, without input, interface and visuals: the game calls the functions and shows what the properties say.
 * Each frame: set the cursor with Refresh, then act (Click and so on) on what it found, which is what the player sees.
 */
UCLASS(MinimalAPI, BlueprintType)
class UZoneRoadTool : public UObject
{
	GENERATED_BODY()

public:
	/** Finds out what is under the cursor and what would be built or removed. Call it every frame: the roads may change at any time. */
	UFUNCTION(BlueprintCallable, Category = "Zone Road Tool")
	ZONEGRAPHREGIONS_API void Refresh(const FVector& Cursor);

	UFUNCTION(BlueprintCallable, Category = "Zone Road Tool")
	ZONEGRAPHREGIONS_API void SetMode(EZoneRoadToolMode NewMode);

	/** Forgets the road that is being drawn or the part that is being marked. */
	UFUNCTION(BlueprintCallable, Category = "Zone Road Tool")
	ZONEGRAPHREGIONS_API void Cancel();

	/** The first call sets the start of a road, the next one builds it. @return false if that is not possible, see Plan. */
	UFUNCTION(BlueprintCallable, Category = "Zone Road Tool")
	ZONEGRAPHREGIONS_API bool PlaceStartOrBuild();

	/** The road goes through the cursor and on from there. */
	UFUNCTION(BlueprintCallable, Category = "Zone Road Tool")
	ZONEGRAPHREGIONS_API bool AddBend();

	/** Next option for the end at the cursor. When removing: the road or only one lane. */
	UFUNCTION(BlueprintCallable, Category = "Zone Road Tool")
	ZONEGRAPHREGIONS_API void SelectNext();

	/** Next option for the start, once it is set. */
	UFUNCTION(BlueprintCallable, Category = "Zone Road Tool")
	ZONEGRAPHREGIONS_API void SelectNextStart();

	/** Starts to mark the part of a road that will be removed. */
	UFUNCTION(BlueprintCallable, Category = "Zone Road Tool")
	ZONEGRAPHREGIONS_API bool BeginRemoval();

	/** Removes the marked part, or the whole length of the road if the cursor has hardly moved since. */
	UFUNCTION(BlueprintCallable, Category = "Zone Road Tool")
	ZONEGRAPHREGIONS_API bool EndRemoval();

	/** Chooses the lanes of new roads, see FZoneRoadLaneSelection. Works at any time, also while a road is drawn. */
	UFUNCTION(BlueprintCallable, Category = "Zone Road Tool")
	void ClickLane(const int32 Column, const EZoneRoadLaneChoice Direction) { Lanes.Click(Column, Direction); }

	/** @return false as long as the player has to choose a lane first. */
	UFUNCTION(BlueprintPure, Category = "Zone Road Tool")
	bool HasLanes() const { return !bPlayerChoosesLanes || Lanes.GetNumLanes() > 0; }

	UFUNCTION(BlueprintPure, Category = "Zone Road Tool")
	bool HasStart() const { return !Places.IsEmpty(); }

	/** @return true if a click would build the road that is shown. */
	UFUNCTION(BlueprintPure, Category = "Zone Road Tool")
	bool CanBuild() const { return Mode == EZoneRoadToolMode::Build && HasStart() && Plan.IsPossible(); }

	UFUNCTION(BlueprintPure, Category = "Zone Road Tool")
	EZoneRoadToolMode GetMode() const { return Mode; }

	UFUNCTION(BlueprintPure, Category = "Zone Road Tool")
	bool HasRoadToRemove() const { return RemovedRoad.IsValid(); }

	/** New roads have the lanes that were chosen in Lanes. Otherwise they have those of the profile. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Zone Road Tool")
	bool bPlayerChoosesLanes = false;

	UPROPERTY(BlueprintReadOnly, Category = "Zone Road Tool")
	FZoneRoadLaneSelection Lanes;

	/** Lanes of the road that is drawn. If the player chooses the lanes, it says how wide a lane is in each direction and which tags it has. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Zone Road Tool")
	FZoneLaneProfileRef Profile;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Zone Road Tool")
	FZoneGraphTagMask Tags = FZoneGraphTagMask::None;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Zone Road Tool")
	FZoneRoadConnectOptions Options;

	/** The cursor has to move this far to remove only a part of a road. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Zone Road Tool", meta = (ClampMin = 0, ForceUnits = "cm"))
	double MinRemovalDrag = 200.0;

	/** Options at the start of the road. Before the start is set they follow the cursor. */
	UPROPERTY(BlueprintReadOnly, Category = "Zone Road Tool")
	FZoneRoadConnectionChoice Start;

	UPROPERTY(BlueprintReadOnly, Category = "Zone Road Tool")
	FZoneRoadConnectionChoice End;

	/** What a click would do, with a preview of the lanes. In a removal the preview is what will be gone. */
	UPROPERTY(BlueprintReadOnly, Category = "Zone Road Tool")
	FZoneRoadPlan Plan;

	/** The road as it is drawn, before it is connected. */
	UPROPERTY(BlueprintReadOnly, Category = "Zone Road Tool")
	FZoneRoadDrawing Drawing;

	/** False if only a part of its length is marked. */
	UPROPERTY(BlueprintReadOnly, Category = "Zone Road Tool")
	bool bRemovesWholeRoad = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Zone Road Tool")
	EZoneRoadRemovalTarget RemovalTarget = EZoneRoadRemovalTarget::Road;

private:
	void RefreshDrawing(const FZoneRoadNetwork& Network);
	void RefreshRemoval(const FZoneRoadNetwork& Network);
	UZoneGraphRegionSubsystem* GetRoads() const;

	EZoneRoadToolMode Mode = EZoneRoadToolMode::Build;
	FVector LastCursor = FVector::ZeroVector;

	/** Places clicked so far, the first one is the start. */
	TArray<FVector> Places;
	FZoneRoadId RemovedRoad;
	int32 RemovedLane = INDEX_NONE;
	double Along = 0.0;
	double DragStart = 0.0;
	bool bDragging = false;
};
