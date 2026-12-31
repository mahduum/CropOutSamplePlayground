#pragma once

#include "Components/Widget.h"
#include "ZoneRoadLaneSelection.h"
#include "ZoneRoadLaneSelector.generated.h"

class SZoneRoadLaneSelector;
class UZoneRoadTool;

/** Colors and sizes of the buttons. */
USTRUCT(BlueprintType)
struct FZoneRoadLaneSelectorStyle
{
	GENERATED_BODY()

	/** A direction that can be chosen. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = Style)
	FLinearColor Free = FLinearColor(0.25f, 0.70f, 0.90f);

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = Style)
	FLinearColor Chosen = FLinearColor(0.05f, 0.65f, 0.15f);

	/** The other direction of a lane that was chosen. A click changes to it. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = Style)
	FLinearColor Other = FLinearColor(0.45f, 0.45f, 0.45f);

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = Style)
	FLinearColor Frame = FLinearColor(0.55f, 0.50f, 0.80f);

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = Style)
	FLinearColor Panel = FLinearColor(0.02f, 0.02f, 0.02f, 0.85f);

	/** Of one arrow, with the space around it. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = Style, meta = (ClampMin = 16))
	FVector2D ButtonSize = FVector2D(56.0, 60.0);

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = Style, meta = (ClampMin = 1))
	float LineThickness = 3.0f;
};

/**
 * Lets the player choose the lanes of new roads: a column for each lane, with an arrow for each direction. It shows and changes the lanes of a road tool. Can be placed in any widget Blueprint.
 */
UCLASS(Blueprintable)
class ZONEGRAPHREGIONSDEMO_API UZoneRoadLaneSelector : public UWidget
{
	GENERATED_BODY()

public:
	UFUNCTION(BlueprintCallable, Category = "Zone Road Tool")
	void SetTool(UZoneRoadTool* NewTool);

	//~ Begin UWidget interface
	virtual void SynchronizeProperties() override;
	//~ End UWidget interface

	//~ Begin UVisual interface
	virtual void ReleaseSlateResources(bool bReleaseChildren) override;
	//~ End UVisual interface

	/** @return middle of an arrow in the space of the widget. */
	FVector2D GetArrowPosition(const int32 Column, const EZoneRoadLaneChoice Direction) const;

protected:
	//~ Begin UWidget interface
	virtual TSharedRef<SWidget> RebuildWidget() override;
	//~ End UWidget interface

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = Appearance)
	FZoneRoadLaneSelectorStyle Style;

private:
	TWeakObjectPtr<UZoneRoadTool> Tool;
	TSharedPtr<SZoneRoadLaneSelector> Buttons;
};
