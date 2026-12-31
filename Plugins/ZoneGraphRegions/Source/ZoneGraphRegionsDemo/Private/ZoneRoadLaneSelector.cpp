#include "ZoneRoadLaneSelector.h"
#include "Rendering/DrawElements.h"
#include "Styling/CoreStyle.h"
#include "Widgets/SLeafWidget.h"
#include "ZoneRoadTool.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(ZoneRoadLaneSelector)

/** Draws the buttons and finds the one under the mouse. The arrows are lines, so it needs no textures. */
class SZoneRoadLaneSelector : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SZoneRoadLaneSelector) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		// The number of columns changes with the tool
		ForceVolatile(true);
	}

	void SetTool(UZoneRoadTool* NewTool) { Tool = NewTool; }
	void SetStyle(const FZoneRoadLaneSelectorStyle& NewStyle) { Style = NewStyle; }

	virtual FVector2D ComputeDesiredSize(float) const override
	{
		return GetPanelSize();
	}

	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect& CullingRect, FSlateWindowElementList& Elements, int32 Layer,
		const FWidgetStyle& WidgetStyle, bool bParentEnabled) const override
	{
		const UZoneRoadTool* Shown = Tool.Get();
		if (!Shown)
		{
			return Layer;
		}
		const TOptional<FButton> Hovered = IsHovered() ? FindButton(MousePosition) : TOptional<FButton>();
		const FVector2D Size = GetPanelSize();
		FSlateDrawElement::MakeBox(Elements, Layer, Geometry.ToPaintGeometry(), FCoreStyle::Get().GetBrush("WhiteBrush"), ESlateDrawEffect::None, Style.Panel);
		DrawLines(Elements, Layer + 1, Geometry, {FVector2D::ZeroVector, FVector2D(Size.X, 0.0), Size, FVector2D(0.0, Size.Y), FVector2D::ZeroVector}, Style.Frame, 2.0f);

		const TArray<EZoneRoadLaneChoice>& Columns = Shown->Lanes.GetColumns();
		for (int32 Column = 0; Column < Columns.Num(); ++Column)
		{
			for (const EZoneRoadLaneChoice Direction : {EZoneRoadLaneChoice::Forward, EZoneRoadLaneChoice::Backward})
			{
				const FLinearColor& Color = Columns[Column] == Direction ? Style.Chosen : Columns[Column] == EZoneRoadLaneChoice::None ? Style.Free : Style.Other;
				const bool bHovered = Hovered && Hovered->Column == Column && Hovered->Direction == Direction;
				const FVector2D Half = Style.ButtonSize * 0.38 * FVector2D(1.0, Direction == EZoneRoadLaneChoice::Forward ? 1.0 : -1.0);
				TArray<FVector2D> Points;
				for (const FVector2D& Corner : {FVector2D(0, -1), FVector2D(1, 0), FVector2D(0.45, 0), FVector2D(0.45, 1), FVector2D(-0.45, 1), FVector2D(-0.45, 0), FVector2D(-1, 0), FVector2D(0, -1)})
				{
					Points.Add(GetArrowPosition(Column, Direction) + Corner * Half);
				}
				DrawLines(Elements, Layer + 1, Geometry, Points, Color, Style.LineThickness * (bHovered ? 1.8f : 1.0f));
			}
		}

		return Layer + 1;
	}

	virtual FReply OnMouseMove(const FGeometry& Geometry, const FPointerEvent& Event) override
	{
		MousePosition = Geometry.AbsoluteToLocal(Event.GetScreenSpacePosition());
		return FReply::Unhandled();
	}

	virtual FReply OnMouseButtonDown(const FGeometry& Geometry, const FPointerEvent& Event) override
	{
		UZoneRoadTool* Changed = Tool.Get();
		const TOptional<FButton> Button = FindButton(Geometry.AbsoluteToLocal(Event.GetScreenSpacePosition()));
		if (Changed && Button && Event.GetEffectingButton() == EKeys::LeftMouseButton)
		{
			Changed->ClickLane(Button->Column, Button->Direction);
		}
		return FReply::Handled(); // no road behind the panel
	}

	virtual FReply OnMouseButtonDoubleClick(const FGeometry& Geometry, const FPointerEvent& Event) override
	{
		return OnMouseButtonDown(Geometry, Event); // two quick clicks are two clicks
	}

	FVector2D GetArrowPosition(const int32 Column, const EZoneRoadLaneChoice Direction) const
	{
		return FVector2D(Margin + (Column + 0.5) * Style.ButtonSize.X, Margin + Style.ButtonSize.Y * (Direction == EZoneRoadLaneChoice::Forward ? 0.5 : 1.5));
	}

private:
	static constexpr double Margin = 10.0;

	struct FButton
	{
		int32 Column = INDEX_NONE;
		EZoneRoadLaneChoice Direction = EZoneRoadLaneChoice::None;
	};

	static void DrawLines(FSlateWindowElementList& Elements, const int32 Layer, const FGeometry& Geometry, const TArray<FVector2D>& Points, const FLinearColor& Color, const float Thickness)
	{
		TArray<FVector2f> Places;
		for (const FVector2D& Point : Points)
		{
			Places.Add(FVector2f(Point));
		}
		FSlateDrawElement::MakeLines(Elements, Layer, Geometry.ToPaintGeometry(), MoveTemp(Places), ESlateDrawEffect::None, Color, true, Thickness);
	}

	int32 GetNumColumns() const { return Tool.IsValid() ? Tool->Lanes.GetColumns().Num() : 1; }
	FVector2D GetPanelSize() const { return FVector2D(GetNumColumns() * Style.ButtonSize.X, Style.ButtonSize.Y * 2.0) + FVector2D(Margin * 2.0); }

	TOptional<FButton> FindButton(const FVector2D& Position) const
	{
		for (const EZoneRoadLaneChoice Direction : {EZoneRoadLaneChoice::Forward, EZoneRoadLaneChoice::Backward})
		{
			for (int32 Column = 0; Column < GetNumColumns(); ++Column)
			{
				const FVector2D Offset = (Position - GetArrowPosition(Column, Direction)).GetAbs();
				if (Offset.X <= Style.ButtonSize.X * 0.5 && Offset.Y <= Style.ButtonSize.Y * 0.5)
				{
					return FButton{Column, Direction};
				}
			}
		}
		return TOptional<FButton>();
	}

	TWeakObjectPtr<UZoneRoadTool> Tool;
	FZoneRoadLaneSelectorStyle Style;
	FVector2D MousePosition = FVector2D::ZeroVector;
};

void UZoneRoadLaneSelector::SetTool(UZoneRoadTool* NewTool)
{
	Tool = NewTool;
	if (Buttons)
	{
		Buttons->SetTool(NewTool);
	}
}

TSharedRef<SWidget> UZoneRoadLaneSelector::RebuildWidget()
{
	Buttons = SNew(SZoneRoadLaneSelector);
	Buttons->SetTool(Tool.Get());
	return Buttons.ToSharedRef();
}

void UZoneRoadLaneSelector::SynchronizeProperties()
{
	Super::SynchronizeProperties();
	if (Buttons)
	{
		Buttons->SetStyle(Style);
	}
}

void UZoneRoadLaneSelector::ReleaseSlateResources(const bool bReleaseChildren)
{
	Super::ReleaseSlateResources(bReleaseChildren);
	Buttons.Reset();
}

FVector2D UZoneRoadLaneSelector::GetArrowPosition(const int32 Column, const EZoneRoadLaneChoice Direction) const
{
	return Buttons ? Buttons->GetArrowPosition(Column, Direction) : FVector2D::ZeroVector;
}
