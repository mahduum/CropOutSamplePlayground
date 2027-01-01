#include "Segments/CropoutSegmentData.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/StaticMesh.h"
#include "InputAction.h"
#include "InputMappingContext.h"
#include "Materials/MaterialInterface.h"
#include "Segments/CropoutSegmentLayout.h"
#if WITH_EDITOR
#include "Misc/DataValidation.h"
#endif

#define LOCTEXT_NAMESPACE "CropoutSegmentData"

#if WITH_EDITOR
EDataValidationResult UCropoutSegmentData::IsDataValid(FDataValidationContext& Context) const
{
	const EDataValidationResult Result = Super::IsDataValid(Context);
	for (const FName Name : CropoutSegmentLayout::GetAllNames())
	{
		const TSoftObjectPtr<UStaticMesh>* Piece = Pieces.Find(Name);
		if (!Piece || Piece->IsNull())
		{
			Context.AddError(FText::Format(LOCTEXT("NoPiece", "Pieces has no mesh for {0}."), FText::FromName(Name)));
		}
	}
	if (HologramMaterial.IsNull())
	{
		Context.AddWarning(LOCTEXT("NoHologram", "HologramMaterial is empty: planned pieces are not shown."));
	}
	if (Input.ViewContext.IsNull() || Input.DrawContext.IsNull())
	{
		Context.AddWarning(LOCTEXT("NoInput", "Input has no mapping contexts: the player cannot dig or look below ground."));
	}
	return Context.GetNumErrors() > 0 ? EDataValidationResult::Invalid : Result;
}
#endif

#undef LOCTEXT_NAMESPACE
