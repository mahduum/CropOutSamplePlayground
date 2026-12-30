#pragma once

#include "GameFramework/HUD.h"
#include "ZoneRoadConnection.h"
#include "ZoneRoadDemoHUD.generated.h"

/** Shows the options at both ends of the road that is drawn, and why something is not possible. */
UCLASS()
class ZONEGRAPHREGIONSDEMO_API AZoneRoadDemoHUD : public AHUD
{
	GENERATED_BODY()

public:
	//~ Begin AHUD interface
	virtual void DrawHUD() override;
	//~ End AHUD interface

	static FText GetText(const EZoneRoadConnectionType Type);
	static FText GetText(const EZoneRoadProblem Problem);

protected:
	UPROPERTY(EditDefaultsOnly, Category = Colors)
	FLinearColor TextColor = FLinearColor::White;

	UPROPERTY(EditDefaultsOnly, Category = Colors)
	FLinearColor SelectedColor = FLinearColor(0.2f, 1.0f, 0.35f);

	UPROPERTY(EditDefaultsOnly, Category = Colors)
	FLinearColor BlockedColor = FLinearColor(1.0f, 0.35f, 0.3f);

	UPROPERTY(EditDefaultsOnly, Category = Colors)
	FLinearColor PanelColor = FLinearColor(0.0f, 0.0f, 0.0f, 0.6f);

	UPROPERTY(EditDefaultsOnly, Category = Text, meta = (ClampMin = 0.5))
	float TextScale = 1.0f;

private:
	struct FLine
	{
		FString Text;
		FLinearColor Color;
	};

	void AddChoice(const FText& Title, const FZoneRoadConnectionChoice& Choice, TArray<FLine>& OutLines) const;
	void DrawMarkers(const FZoneRoadConnectionChoice& Choice);
	void DrawPanel(const TArray<FLine>& Lines, const FVector2D& Position);
};
