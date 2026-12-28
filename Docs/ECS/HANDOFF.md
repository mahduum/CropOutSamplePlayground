# Hand-off: Cropout on Mass Entity

## Status, 2026-12-28 (read first; newer than the rest of this file)

Committed: stage 4 (`1b93522`), then selection, avoidance and fixes (`2b45428`, `Selection-Avoidance.md`). In the working tree, not
committed: work slots, waiting lines and access points, read `Work-Access.md`. Next: draw calls (item 8 of `Stage4-Plan.md`), then
the known limits, then measure 5,000 to 10,000.

## Status, 2026-12-21

Stages 1 to 3 are committed (`fdd6605`, `aea7c7f`, `a1e81c7`). Stage 4 (the world as entities, bridges v2, path finding for
thousands) is implemented and smoke-tested in PIE, in the working tree, not committed. Read `Stage4-Plan.md`: design with
diagrams, what was tested, known limits. Next: draw calls (item 8), then the known limits, then measure 5,000 to 10,000.

Stage 4 test scripts: `Saved/Analysis/s4/stage4_test.py`. Save backup: `Saved/Analysis/SaveGamesBackup/SAVE_before_stage4.sav`.

## Status, 2026-12-20

All three stages are implemented. Stages 1 and 2 are committed (`fdd6605`), stage 3 is in the working tree, unstaged.
Read `Conversion-Step-By-Step.md` for what was done, how to set the distances, the measurements, what was not tested and known limits.

Possible next steps:
- Test a packaged build and listen to the sounds.
- Remove the unused assets (`BP_Villager`, both `ABP_Villager*`, Behavior Trees) after clearing `DT_Jobs` and `BP_GM.Villager_Ref`.
- Hair and hats of avatars: from their small animation Blueprints to UAF or a leader pose.
- Trees, stones and crops as Instanced Actors.

Local test scripts, not in git (`Saved/Analysis/`): `stage3_test.py`, `stage3_uaf_test.py` (`uaf_look`, `motion`, `effects`, `phase2`),
`stage3_drag_test.py`, `farm_build_test.py`, `smoke_switch.py` (run it first after any change to the avatar), `bench_villagers.py`, `bench_crowd.py`, `csv_summary.py`. Run them through `in_pie`, which is in `stage3_test.py`.
PIE overwrites `Saved/SaveGames/SAVE.sav`; backup: `Saved/Analysis/SaveGamesBackup/SAVE_before_stage3.sav`.

---

Written 2026-12-19, branch `cropout-ecs`, UE 5.9.0 (`X:\Unreal_Installs\UE_5.9`). Design record: `Cropout-ECS-Plan.md`.

## The brief

Move the project to Unreal's Mass (entities) wherever it makes sense: (1) actors to entities, (2) Behavior Trees
to a Mass StateTree, (3) animation Blueprints to AnimToTexture, maybe Unreal Animation Framework (UAF) up close.
The user asked for a report before stage 3. They allowed running the editor, adding Mass-related Unreal plugins
and reading Epic's docs. Plugins without a skill in `X:/AI/Skills` get a summary skill there before they are used.

## Where it stands

- Stages 1 and 2 are implemented. The report was given and stage 3 was proposed; the user then paused the work.
  **Stage 3 has not been approved or started.**
- Nothing is committed. The work was staged, except this file and `CropoutSampleProject.uproject`. That diff only
  enables `UAFMass`; it was not made in this work and its origin is unknown.
- The editor was closed. Editor and game targets (Win64 Development) both built.

## Tested in PIE

All six jobs; deliveries to the stock; meals; starvation opening the end menu; a finished house spawning two
villagers; new game; loading a save. Orders were sent by calling `BPI_Villager.Action` on avatars from Python.

Later fix, also tested in PIE: ordering a gathering villager to another job now ends the wobble of its resource.

After the first PIE runs only the C++ default of `FoodResource` changed (0 to 1) and the code was rebuilt. The config
asset already had 1.

**Not tested:** the mouse drag itself (only that the cursor overlaps avatars), large villager counts, building a
bridge, a packaged build.

## Map of the work

To learn how the conversion works, start at the top of `Mass/CropoutMassTypes.h`; it explains the idea and gives a
reading order.

- C++: `Source/CropoutSampleProject/Mass/`. Entry points: `CropoutVillagerSubsystem` (Blueprint API),
  `CropoutVillagerTasks` (StateTree nodes), `CropoutVillagerVisualization` (avatar spawning and LOD).
- Assets: `Content/Blueprint/Villagers/Mass/` (`DA_VillagerEntityConfig`, `ST_VillagerMass`),
  `Content/Blueprint/Villagers/BP_VillagerAvatar`, `Content/Characters/Animations/ABP_VillagerAvatar`.
- Edited Blueprints: `BP_GM`, `BP_GI`, `BP_Player`. Settings: Project Settings > Game > Cropout Mass.
- `BP_Villager`, `ABP_Villager`, the Behavior Trees, tasks and EQS are unused by the game but still referenced
  (`DT_Jobs`, `BP_GM.Villager_Ref`).
- `Saved/Analysis/` (local, not in git): `pie_lib.py` (play test helpers), `build_villager_assets.py` (creates the
  two Mass assets, does not overwrite), `migrate_core.py`, `dsl/` (Blueprint dumps from before the migration),
  `build.sh <editor pid>`, `wait_editor.sh`, `show.sh <result.json>`, `SaveGamesBackup/SAVE.sav`.

## Things that cost time

- **PIE autosaves** to `Saved/SaveGames/SAVE.sav`. Back it up before a test and restore it after.
- C++ changes need the editor closed. The `unreal-editor` MCP server (port 8000) lives in the editor, so it drops
  then; after a restart, load `call_tool` again through ToolSearch.
- MCP calls run in the background. Have the script write a JSON file and wait for that file.
- `execute_python`: imports only at the top level. Python cannot spawn actors into PIE; place them in the editor
  world first and do not save the map.
- Protected or non-Blueprint properties work through their C++ name (`LODParams`, `VillagerConfig`), structs
  through `import_text`.
- Engine findings (visualization processors, `FilterTag`, creeping while standing, subsystem type ensure) are in the
  skill `X:/AI/Skills/ue-mass-navmesh-navigation`.

## Stage 3 as proposed

1. Write skills for AnimToTexture, MassCharacters and UAFMass.
2. Measure a few hundred villagers with the current avatars to see where instances pay off.
3. AnimToTexture instances for distant villagers, avatars up close. The project already has
   `DA_VillagerAnimToTexture` and `VAT_SKM_Villager_*`; check their state first. Today every visible LOD uses the
   avatar actor (20000 / 45000 / 100000 cm, at most 500 each); the player camera arm reaches 40000.
4. UAF only if close-ups need it.

Optional later: trees, stones and crops as Instanced Actors.
