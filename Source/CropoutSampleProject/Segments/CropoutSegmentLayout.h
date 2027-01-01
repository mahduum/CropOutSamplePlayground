#pragma once

// Which pieces show a cell. The names are those of the meshes without SM_TunnelCell_, for example Walls_Side_Full.

#include "Segments/CropoutSegmentNetwork.h"

/** When a piece is hidden while the player looks at a floor from above. */
enum class ECropoutPieceLayer : uint8
{
	/** Floor, walls, timber and earth. */
	Room,
	/** In the way when looking in from above. */
	Cover,
	/** On the ground. */
	Entrance
};

struct FCropoutSegmentPiece
{
	FName Name;
	FTransform Transform;
	ECropoutPieceLayer Layer = ECropoutPieceLayer::Room;
	/** Only planned: shown as it will look when it is finished, in the hologram material. */
	bool bHologram = false;
};

namespace CropoutSegmentLayout
{
	/** Every name that GetPieces can return. */
	CROPOUTSAMPLEPROJECT_API TArray<FName> GetAllNames();

	/** A piece nobody has begun to dig is shown finished, as a hologram. */
	CROPOUTSAMPLEPROJECT_API void GetPieces(const FCropoutSegmentNetwork& Network, const FCropoutSegmentCell& Cell, TArray<FCropoutSegmentPiece>& OutPieces);

	/** Name of the walls for these open sides, and how far the piece is turned. */
	CROPOUTSAMPLEPROJECT_API FString GetShape(ECropoutSideFlags Open, int32& OutQuarters);
}
