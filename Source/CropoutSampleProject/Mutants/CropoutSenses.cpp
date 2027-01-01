#include "Mutants/CropoutSenses.h"
#include "Components/PrimitiveComponent.h"

int32 CropoutSenses::GetStencilValue(const ECropoutSenseLayer Layer)
{
	switch (Layer)
	{
	case ECropoutSenseLayer::Tunnel:
		return 1 << 4;
	case ECropoutSenseLayer::Mutant:
		return 1 << 5;
	case ECropoutSenseLayer::Villager:
		return 1 << 6;
	}
	return 0;
}

void CropoutSenses::Mark(UPrimitiveComponent& Component, const ECropoutSenseLayer Layer)
{
	ERendererStencilMask Mask = ERendererStencilMask::ERSM_Default;
	switch (Layer)
	{
	case ECropoutSenseLayer::Tunnel:
		Mask = ERendererStencilMask::ERSM_16;
		break;
	case ECropoutSenseLayer::Mutant:
		Mask = ERendererStencilMask::ERSM_32;
		break;
	case ECropoutSenseLayer::Villager:
		Mask = ERendererStencilMask::ERSM_64;
		break;
	}
	Component.SetCustomDepthStencilValue(GetStencilValue(Layer));
	Component.SetCustomDepthStencilWriteMask(Mask);
}
