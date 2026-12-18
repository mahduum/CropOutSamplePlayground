# UE 5.9 Upgrade — CropoutSampleProject

Session date: 2026-11-14

## Locations

| What | Path |
|---|---|
| Principal working copy (commit from here) | `X:\Unreal_Projects\Internal\CropoutSampleProject` |
| Branch | `ue5.9-upgrade` (from `origin/master` @ `5740a97 "Save data."`) |
| Upgrade commit | `1a419af Upgrade project to Unreal Engine 5.9` (local, **not pushed**) |
| Engine | `X:\Unreal_Installs\UE_5.9` (5.9.0-60351404, launcher-registered as `5.9`) |
| Legacy copy (do not use) | `D:\Unreal\CropoutSampleProject` — on `master` @ `d6a7b70`, 3 commits behind origin |
| Remote | `origin` → `https://github.com/mahduum/CropOutSamplePlayground.git` |
| Session logs | `Docs/UE5.9-Upgrade/logs/` (build + CompileAllBlueprints output) |

## What was changed (commit `1a419af`)

1. **`CropoutSampleProject.uproject`**
   - `EngineAssociation` `5.3` → `5.9`
   - Removed `MassEntity` plugin entry. MassEntity became a core engine module (`Engine/Source/Runtime/MassEntity`) in 5.5; the plugin no longer exists. `MassGameplay`, `MassAI`, `MassCrowd` remain plugins and are still enabled.
   - Removed `HoloLens` from `TargetPlatforms` (platform dropped from the engine).
2. **`Source/*.Target.cs`**: `BuildSettingsVersion.V2` → `V8`, added `IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_9` (matches 5.9 templates).
3. **`BridgePathfinderComponent.cpp`**: removed `#include "Engine/Internal/Kismet/BlueprintTypeConversions.h"` (header removed from engine; nothing in the file used it).
4. **Config**: `r.Mobile.VirtualTextures=False` is deprecated in 5.9 (it fires an ensure at startup). Removed from `DefaultEngine.ini`; added an Android override instead, so VT stays off on Android:
   ```ini
   ; Config/Android/AndroidEngine.ini
   [/Script/Engine.RendererSettings]
   r.VirtualTextures=False
   ```

Deliberately **not** changed:
- `EPathDirection` (`BlueprintHelpers.h`) is still a plain `enum`. Converting it to `enum class` would rename the UEnum entries (`Up` → `EPathDirection::Up`) and could break Blueprint defaults. UHT in 5.9 accepts it as is.
- Assets were not mass-resaved (would create a huge binary diff). Resave assets as you touch them.

## Verification

- `CropoutSampleProjectEditor Win64 Development` builds with UE 5.9: **Succeeded**, no project warnings. The only warning comes from the engine's own Fab plugin (`FabToolset` → `ToolsetRegistry` dependency).
  ```powershell
  & "X:\Unreal_Installs\UE_5.9\Engine\Build\BatchFiles\Build.bat" CropoutSampleProjectEditor Win64 Development "-Project=X:\Unreal_Projects\Internal\CropoutSampleProject\CropoutSampleProject.uproject" -WaitMutex -FromMsBuild
  ```
- Headless Blueprint compile: **all Blueprints compile except `BP_Crowd`** (2 errors, 1 warning). The config ensure is fixed by commit `1a419af` (the run happened before that fix).
  ```powershell
  & "X:\Unreal_Installs\UE_5.9\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "X:\Unreal_Projects\Internal\CropoutSampleProject\CropoutSampleProject.uproject" -run=CompileAllBlueprints -nullrhi -unattended -nosplash -nopause -stdout -FullStdOutLogOutput
  ```

## OPEN: BP_Crowd (`/Game/Blueprint/AnimToTexture/BP_Crowd`)

Only used by `Content/ECS_Test_Level.umap`, so gameplay levels are unaffected.

### Cause
BP_Crowd was built against the **5.2/5.3 AnimToTexture playback API**. Epic replaced that API in 5.4 and added **no CoreRedirects** for it. (The plugin's `Config/DefaultAnimToTexture.ini` only redirects `AnimSequenceInfo`, `AnimInfo`, and `MasterSkeletalMesh`.)

Old symbols referenced by the asset (from the asset's name table):
- Structs: `FAnimToTextureInstanceData`, `FAnimToTextureAnimState`, `FAnimToTextureInstancePlaybackData`
- Library: `UAnimToTextureInstancePlaybackLibrary::AnimStateFromDataAsset` (output pin `AnimState`, plus a return value)

### What 5.9 does on load
- Strips 2 member variables with invalid type:
  - **`Anim To Texture Instance Data`** (was `FAnimToTextureInstanceData`)
  - **`Struct Ref`** (was `FAnimToTextureAnimState`)
- Construction Script: the `AnimStateFromDataAsset` call's `AnimState` output loses its struct type.
- A **"Set members in <unknown struct>"** node is left with no struct, which gives these errors:
  - `No Struct in Set members in <unknown struct>`
  - `The pin must be connected to the struct that you wish to set.`

> ⚠ Once BP_Crowd is saved in 5.9, the stripped variables are gone from the asset for good. Inspect the graph **before** saving. The original asset remains in git (`d6a7b70`, unchanged since) if you need to start over: `git checkout d6a7b70 -- Content/Blueprint/AnimToTexture/BP_Crowd.uasset`. No 5.2/5.3 engine is installed anymore (`D:\Games\UE_5.2` and `E:\Unreal\UE_5.3` are gone), so the original graph can only be viewed with these nodes broken.

### New 5.9 API (`Engine/Plugins/Experimental/AnimToTexture/Source/AnimToTexture/Public/AnimToTextureInstancePlaybackHelpers.h`)

```cpp
struct FAnimToTextureAutoPlayData { float TimeOffset = 0; float PlayRate = 1; float StartFrame = 0; float EndFrame = 1; };
struct FAnimToTextureFrameData    { /* manual frame playback */ };

UAnimToTextureInstancePlaybackLibrary::
  SetupInstancedMeshComponent(ISM, NumInstances, bAutoPlay)   // allocates per-instance CustomData
  GetAutoPlayDataFromDataAsset(DataAsset, AnimationIndex, out AutoPlayData, TimeOffset=0, PlayRate=1) -> bool
  UpdateInstanceAutoPlayData(ISM, InstanceIndex, AutoPlayData, bMarkRenderStateDirty=true) -> bool
  BatchUpdateInstancesAutoPlayData(ISM, TArray<AutoPlayData>, TArray<FTransform>, bMarkRenderStateDirty=true) -> bool
  GetFrameDataFromDataAsset / UpdateInstanceFrameData / BatchUpdateInstancesFrameData / GetFrame  // manual-frame variants
```

### Migration plan
1. Open BP_Crowd in the 5.9 editor (via the 5.9 MCP) and export or inspect the Construction Script and Event Graph before saving.
2. Replace the removed variable `Anim To Texture Instance Data` with `FAnimToTextureAutoPlayData` (or an array of it, if it was per instance). Replace `Struct Ref` with `FAnimToTextureAutoPlayData`.
3. `AnimStateFromDataAsset(DataAsset, Index)` → `GetAutoPlayDataFromDataAsset(DataAsset, Index, TimeOffset, PlayRate)`. The old `AnimState` + instance data (play rate, time offset) collapse into the single `AutoPlayData` struct.
4. Replace the "Set members in <unknown struct>" node with "Set members in AnimToTextureAutoPlayData" (TimeOffset / PlayRate), or feed those through the `GetAutoPlayDataFromDataAsset` inputs.
5. Make sure `SetupInstancedMeshComponent(..., bAutoPlay = true)` runs before updates. Then push data with `UpdateInstanceAutoPlayData` (per instance) or `BatchUpdateInstancesAutoPlayData`.
6. Check that the material used by the ISM reads the AutoPlay custom-data layout (the 5.9 plugin's `MF_AnimToTexture*` functions). The custom-data float count/order may differ from 5.3.
7. Recompile, open `ECS_Test_Level`, PIE, then run CompileAllBlueprints again (command above). Expect 0 errors.

## Other non-blocking notes
- `Content/UI/MainMenu/UI_MainMenu`: deprecated node "Make an In-App Purchase v2". The replacement is "Start an In-App Purchase", then "Finalize In-App Purchase Transaction" after validation.
- MetaSounds (`/Game/Audio/SFX/...`) migrate on load to document version v1.12 ("Resave recommended"). Resave when convenient.
- `.vsconfig` still lists VC 14.36 / Win10 SDK 22000. You can update it to the 5.9 toolchain recommendation when VS asks.

## Next steps
- [ ] Fix BP_Crowd (above)
- [ ] Open the project in the 5.9 editor and PIE the main map
- [ ] Optionally resave MetaSounds / touched assets
- [ ] Push `ue5.9-upgrade` to origin when ready
