# Cropout on Mass Entity: plan and design

Branch `cropout-ecs`, UE 5.9. Goal: move Cropout's simulation onto Mass (Unreal's ECS) wherever it is a
good fit, in stages. This file is the design record; update it as stages land.

**Status:** all three stages are implemented and tested in PIE; stage 3 is not committed yet. How it was done, step by step, with
measurements and open points: `Conversion-Step-By-Step.md`.

## What Cropout's villagers did before (analysed from the assets)

- `BP_Villager` is a `Pawn` (capsule, `FloatingPawnMovement`, skeletal mesh + hair/hat/tool) run by a
  plain `AIController`. `BP_GM` spawns 3 at the town hall, more when a house is built (`BPC_House`), and
  re-spawns them from the save (`ST_Villager`: location + job tag).
- A job is a row of `DT_Jobs` (`ST_Job`: Behavior Tree, work montage, hat, tool). Rows: Idle, Food, Wood,
  Stone, Farming, Build. `Change Job` swaps the Behavior Tree and the accessories.
- The player drags a villager onto an actor (`BPI_Villager.Action`): the target's first tag is the new
  job, the target becomes `Target Ref`.
- Every 24 s each villager eats 3 Food (`BPI_Resource.Remove Target Resource` on the game mode).
- Behavior Trees (`BT_Idle`, `BT_CollectResource`, `BT_Farming`, `BT_Build`) and 12 Blueprint tasks:
  - Idle: random point around the town hall (EQS) → move → sleepy Niagara → wait 4±8 s; on failure
    teleport to a recovery point.
  - Collect (Food/Wood/Stone): find nearest reachable `BP_Resource` tagged with the job, town center as
    drop-off → move next to it → work (`Interact` gives the duration, wobble, work montage) → take the
    resource → move to the town center → put-down montage → add to the game mode's stock. Loop; no
    resource left → back to Idle.
  - Farming: nearest `BP_BaseCrop` tagged `Harvest`, else `Ready`, else wait 1 s → move → farm
    (`Interact`) → if it was a harvest, take the crop and deliver it. Loop; nothing to farm → Idle.
  - Build: nearest `BP_Interactable` tagged `Build` → move to its bounds → every second `Interact`
    until the remaining time is ≤ 0 → next one; none left → Idle.

Interactables (resources, crops, buildings) stay **actors**: they are player-placed, saved, built in
stages and have per-instance Blueprint logic. Converting them is a separate, optional stage (Instanced
Actors), listed at the end.

## Stage 1: villagers become Mass entities

- `DA_VillagerEntityConfig` (`UMassEntityConfigAsset`), traits: Movement, Steering, Smooth Orientation,
  NavMesh Navigation, LOD Collector, Movable Visualization (actor representation), StateTree,
  and `UCropoutVillagerTrait` (job, carried resource, hunger; designer-tunable).
- `UCropoutVillagerSubsystem` (world subsystem, Blueprint API): spawn on the NavMesh, command a villager
  (by its avatar) with a target actor, read save data, count. Spawns requested while Mass is processing are
  queued for the next tick (a finished house spawns villagers that way).
- Visuals: Mass representation spawns `BP_VillagerAvatar` (child of C++ `ACropoutVillagerAvatar`) for each
  entity. `UCropoutVillagerAvatarSyncProcessor` pushes transform, speed, carried state, job and action
  requests (work / put-down montages) from the entity to the avatar. The avatar Blueprint keeps the
  existing presentation (DT_Jobs hat/tool/montage, random hair, `ABP_Villager`).
- `CropoutVillagerVisualization`: the engine's visualization processors do not auto-register, so villagers have
  their own, limited by `FCropoutVillagerTag`. The config's `LODParams.FilterTag` must name the same tag.
- Hunger: `UCropoutVillagerHungerProcessor` replaces the per-pawn 24 s timer.
- Blueprint callers move from pawns to the subsystem: `BP_GM` (spawn, load), `BP_GI` (save),
  `BP_Player` (select, path preview, command).
- Calls from C++ into existing Blueprint gameplay (`Interact`, `Play Wobble`, `BPI_Resource`) go through
  `CropoutBlueprintBridge`, one place that resolves the Blueprint functions by name.

## Stage 2: Behavior Trees become one Mass StateTree

`ST_VillagerMass` (schema `UMassStateTreeSchema`), one state per job, selected by the job fragment
through enter conditions; a job change sends the event `Cropout.Villager.JobChanged`, which re-selects
from the root. Movement uses the stock MassAI tasks (`NavMesh Path Follow`, see the
`ue-mass-navmesh-navigation` skill); the game-specific steps are C++ Mass tasks with designer parameters
(class filters, tags, radii, durations) set in the asset:

| Behavior Tree piece | Mass StateTree replacement |
|---|---|
| `BTT_InitialCollectResource`, `BTT_InitialFarmingTarget`, `BTT_FindNearestOfClass` | `Cropout Find Nearest Actor` (class, tag or job-as-tag, reachable-only, prefers the commanded target) |
| EQS `EQ_TownHall` / `EQ_CollectionTarget` / `EQ_TownCenter` + `MoveTo` | `Cropout Find Wander Location` / `Cropout Find Approach Location` → `NavMesh Path Follow` |
| `BTT_Work` | `Cropout Gather` |
| `BTT_ProgressFarmingSeq` | `Cropout Farm` |
| `BTT_ProgressConstruction` | `Cropout Construct` |
| `BTT_TransferResource`, `BTT_DeliverRessource` | Picking up is part of `Cropout Gather` / `Cropout Farm`; `Cropout Deliver Resource` puts down and adds to the stock |
| `BTT_PlayNiagara` | `Cropout Spawn Niagara` |
| `Wait` | `Cropout Wait` (duration ± deviation, signal-driven) |
| `BTT_StuckRecover` | `Cropout Find Wander Location` with `bTeleport` |
| `BTT_DefaultBT` | `Cropout Set Job` (Idle) |

The tasks may touch actors because the dynamic StateTree processor runs on the game thread: its query uses
`UMassStateTreeSubsystem`, which is game thread only in UE 5.9. The tasks' own dependencies (also the one on
`UCropoutVillagerSubsystem`) only affect how the processor is scheduled next to others.

A villager that carries something always delivers first (`Deliver` is the first state), whatever its job. All
drop-offs go to the nearest town center tagged `All Resources`.

## Assets and settings

- `Content/Blueprint/Villagers/Mass/`: `DA_VillagerEntityConfig` (speed, hunger, view distances), `ST_VillagerMass`.
- `BP_VillagerAvatar` (from `BP_Villager`). `ABP_VillagerAvatar` was replaced by UAF in stage 3 and is unused.
- Project Settings > Game > Cropout Mass: the entity config and the job table.
- `BP_Villager`, `ABP_Villager`, the Behavior Trees, their tasks and EQS queries no longer drive the game. They are
  kept for comparison. `DT_Jobs` and `BP_GM.Villager_Ref` still reference them, so clean those up before deleting.

## Stage 3: animation

- `DA_VillagerEntityConfig` decides per level of detail how a villager is drawn: High = avatar actor, Medium and Low = static mesh
  instance, Off = nothing. Distances and maximum counts are per entity type.
- **Avatar:** a `UUAFComponent` runs `S_Villager` > `AG_Villager` (one Blend Stack). The sync processor passes it the clip through the
  Input variables of `SV_Villager`. Avatars are pooled; the animation system ends while an avatar waits in the pool.
- **Instance:** AnimToTexture in Bone mode. `UCropoutInstancedAnimationTrait` holds the bake, the clips and the outfits; its processor
  writes the per-instance data and runs between the representation processor and `UMassUpdateISMProcessor`.
- **One clip selection:** `FCropoutInstancedLooks::SelectClip` serves both.
- **Sounds and effects** come from the notifies of the sequences and are played by the processor, for avatars and instances. Notifies are
  switched off in `AG_Villager`, otherwise avatars would play them twice.
- **Picking:** instances have no collision. Villagers within `InteractionRadius` of the cursor, and the selected one, are always High.
- Not used: `UAFMass` (does not write poses to meshes in 5.9), `MassCharacters` and skinned mesh instances.

## Optional later stage

Trees, stones and crops as Instanced Actors (`InstancedActors` plugin, Mass-backed ISM that hydrate to
actors on interaction).
