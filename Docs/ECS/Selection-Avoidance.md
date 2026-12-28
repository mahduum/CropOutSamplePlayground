# Selection, avoidance and fixes after stage 4 (2026-12-28)

## Selecting and ordering

| Input | Effect |
|---|---|
| Press on a villager, drag to a target, release | orders that villager |
| Click a villager, then click a target | same, in two steps |
| Hold the right mouse button and drag | selection box; then drag or click a target to order the whole group |

There is no box selection for gamepad or touch yet.

- `UCropoutSelectionSubsystem` does all of it; `BP_Player` only forwards input.
- Villagers are in a hash grid (`UCropoutVillagerGridProcessor`). The grid only narrows down the candidates.
- **Overlap:** the ray from the camera is tested against the body of each candidate (a capsule), and the hit nearest to the
  camera wins. A click on the head of the front villager therefore never selects the one behind it.
- Trees, stones, crops and buildings are picked the same way, by the box of their mesh. Villagers win over them.
- An order goes to the entity itself, not to the stand-in actor near the cursor.
- Settings: Project Settings > Game > Cropout Mass > Selection.

## Avoidance

`DA_VillagerEntityConfig` has the engine's Obstacle Avoidance and Navigation Obstacle traits. They work without actors, so
at every distance. Avoidance alone makes villagers wait forever when others stand where they want to go, or when the NavMesh
edge pushes them away from their work. Two additions in `CropoutNavigation.cpp` prevent that:

- The move target gets `IntentAtGoal = Stand`, so avoidance lets go near the goal.
- `UCropoutPathContinueProcessor` watches for walkers that do not get ahead. Near the goal they count as arrived, farther
  away they get a new path, and after some tries the walk fails and the villager decides again.
  Settings: Navigation > Blocked Time, Blocked Arrival Distance, Blocked Max Retries.

**Places at the target.** Avoidance lets go near a goal, so villagers with the same goal end up inside each other. Until now all
that came from one side got the same point. `FindFreePlace` (`CropoutVillagerTasks.cpp`) now gives each its own place around the
target, in rows. The place is taken when the villager sets out (`UCropoutVillagerSubsystem::TakePlace`) and held until it takes
another one or is destroyed. When all rows are full, villagers share. Settings: Navigation > Place Spacing, Place Rows, Place Row
Detour. This is a base fix; a fuller design for work access points is planned.

| Neighbours closer than 60 cm per villager, 63 villagers, 24 s, one run each | same point | own places |
|---|---|---|
| both standing | 0.019 | 0.000 |
| one standing | 0.103 | 0.006 |
| both walking | 0.163 | 0.024 |
| Food delivered | 111 | 111 |

Before the places were added, 63 villagers, 24 s, one run each unless noted:

| | without avoidance | avoidance only | final (2 runs) |
|---|---|---|---|
| Neighbours closer than 60 cm, per villager | 1.90 | 0.11 | 0.31, 0.28 |
| Closer than 30 cm | 1.36 | 0.04 | 0.09, 0.08 |
| Food delivered | 121 | 121 | 101, 111 |
| Longest stand | 6.75 s | 8.5 s | 6.25 s, 6.75 s |

## Fixes

- **Frozen villagers:** a growing shrub cut a hole in the NavMesh under them, and no path can start there. The path now starts
  at the nearest walkable ground (`FindWalkableStart`).
- **Wobbling plants:** all plants swayed around the center of the whole instanced component. Each now sways around its own
  foot. Wind Strength in `MI_FoliageMaster` is unchanged (0.3).
- **Animation distance:** unchanged. It is switched off at 1000 m; the camera reaches 403 m.

## Not tested

Orders with the left mouse button and touch (the gamepad button and the right mouse button were), build mode by hand after the
`BP_Player` change, a packaged build, more than about 400 villagers.

Known: the engine logs "direct-chunk contention needed ... color groups" once per session. By its text it only costs some
parallelism; whether it came with these changes was not checked.

Test scripts (local): `Saved/Analysis/s5/`: `pick1.py`, `click.py`, `hats.py`, `crowd.py`, `spots.py`, `onetree.py`, `freeze2.py`.
Save with the frozen villagers: `Saved/Analysis/SaveGamesBackup/SAVE_freeze_repro_1228.sav`.
