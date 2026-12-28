# Stage 4: the world becomes entities

Branch `cropout-ecs`, UE 5.9. Started and implemented 2026-12-21. Stages 1 to 3 (villagers) are in
`Conversion-Step-By-Step.md`. To read the code, start with the comment at the top of `Mass/CropoutInteractableTypes.h`, then
`Mass/CropoutWorldSubsystem.h`.

**Result.** Trees, stones, shrubs, crops, buildings and bridge pieces are Mass entities. No actor exists per
interactable. Construction is done by a processor, and bridges are built piece by piece from the shore where they were placed.
Villagers find work through spatial grids partitioned like the archetypes. Their paths come from a budgeted path processor.

| | Before | After |
|---|---|---|
| A tree, crop or house is | an actor with mesh, box, timelines, Blueprint logic | an entity: a few fragments and tags |
| Its looks | one static mesh component per actor | one instance in a shared instanced mesh per mesh asset |
| Its type | its Blueprint class | a const shared fragment (data asset `DA_*`), the class remains its name in menus and saves |
| "Nearest tree" | EQS / iterate actors of class | a few cells of the spatial grid of that type and state |
| Construction | Blueprint timeline per building | `UCropoutConstructionProcessor`, stage meshes |
| A bridge | one actor with all pieces | one entity per piece, the next piece exists only when the previous one is finished |
| Path finding | inside the StateTree task, unbounded per frame | a request; at most N searches per frame |

## Work items and status

| # | Item | Status |
|---|---|---|
| 1 | Remove unused villager assets (`BP_Villager`, both `ABP_Villager*`, Behavior Trees, Blackboards, BT tasks, EQS) | done |
| 2 | Path finding for thousands: budgeted path requests, NavMesh regions, spatial grids, parallel processors | done (synchronous searches; threads later) |
| 3 | Trees, stones, shrubs, crops as entities | done |
| 4 | Buildings as entities, construction processor with stage meshes | done |
| 5 | Bridges v2: planning ghosts, "Place" makes only the first piece, pieces built one after another | done |
| 6 | Bug: builders on the far shore advanced the placed piece | fixed by (5): only the next piece exists, approached from the finished side only |
| 7 | A bridge may not cross another (also unfinished or invisible): red, other bridge shown as a ghost | done |
| 8 | Draw calls | not started (next) |

Old saves are not loaded (decision of 2026-12-21). A save without `SaveVersion` 2 starts a new island.

## The design at a glance

*Blueprints talk to one subsystem; Mass holds the state; a pool actor shows it:*

```mermaid
flowchart TB
  subgraph game["Game, in Blueprint"]
    spawner["BP_Spawner<br/>new island"]
    builders["BP_DefaultBuilder, BP_BridgeBuilder<br/>placing"]
    player["BP_Player<br/>cursor, build mode"]
    gigm["BP_GI / BP_GM<br/>save, load"]
  end
  ws["<b>CropoutWorldSubsystem</b><br/>spawn, place bridge, area checks, records,<br/>grids, bridges, NavMesh regions"]
  subgraph mass["Mass"]
    ent["Interactable entities<br/>transform, progress, amount, state, timer, grid cell"]
    grid["Grid processor + remover<br/>files entities in grids"]
    cons["Construction processor<br/>stage meshes, completion"]
    timer["Timer processor<br/>crop growth, worker threads"]
    st["Villager StateTree<br/>find, walk, gather, farm, build"]
    path["Path request processor<br/>N searches per frame"]
  end
  pool["<b>CropoutInstancePoolActor</b><br/>one instanced mesh per mesh asset:<br/>solid (collision, NavMesh), nav blockers, ghosts"]
  proxy["Cursor stand-ins<br/>a few invisible actors at the cursor"]
  game <--> ws
  ws <--> ent
  ent --- grid & cons & timer
  st -- "FindNearest, BeginWork, AddConstructionWork" --> ws
  st --> path
  ws --> pool
  ws --> proxy
  proxy -. "hover and select, like actors" .-> player
```

Interactables do not move. Their instances are written when something changes: spawned, a crop grows, a building
advances a stage, something is used up. Nothing is updated per frame per entity. The engine's Mass visualization was not used
for them. Its instances have no collision and do not change the NavMesh, and it computes a level of detail for every entity
every frame.

## What an interactable is: its archetype

The user's rule for this stage: an entity's type comes from its archetype, not from tests on single entities. No class
checks, no type masks.

*Kind and state are tags, the type is a shared fragment:*

```mermaid
flowchart LR
  subgraph arch["Archetype = composition"]
    frag["Fragments<br/>Transform · Interactable (progress, amount, state copy, bridge) ·<br/>Timer · GridCell"]
    tag["FCropoutInteractableTag"]
    kind["Kind tag, one of<br/>Resource · Crop · Building · BridgeSegment"]
    state["State tag, at most one<br/>Ready · Harvest · UnderConstruction"]
    ingrid["FCropoutInGridTag<br/>filed in its grid"]
  end
  subgraph shared["Const shared fragment"]
    type["FCropoutInteractableTypeFragment<br/>DA_Tree, DA_House, ... and type index"]
  end
  shared -- "one per type: entities of a type share chunks" --> arch
```

- **Type**: one `UCropoutInteractableType` data asset per type (`/Game/Blueprint/Interactable/Types/DA_*`). Designers set its
  meshes per stage, amounts, times, footprint, nav blocker, ground blend and bridge yaws there. It is listed in Project
  Settings > Game > Cropout Mass > Interactable Types. Its `ActorClass` (`BP_Tree`, `BPC_House`, ...) stays its name in the
  build menu, the placement preview and the save.
- **Kind**: decides which logic applies. Processors select it by tag (`FCropoutCropTag` for the timer).
- **State**: the labels "Ready", "Harvest", "Build" of the old actors are tags now. The fragment keeps a copy (`State`),
  because tags change only when deferred commands run. The copy is right at once, so two villagers in the same frame cannot
  both start work on the same crop.
- Designer filters use named flags, `ECropoutInteractableKindFlags` (Resource, Crop, Building, Bridge Segment), shown as
  checkboxes: the villager finder task (`Kinds`) and the bridge pathfinder (`BlockingKinds`).

## Finding things: grids partitioned like archetypes

There is one spatial hash grid per (type, state). A search turns its filter into a list of grids once. Every entity found
in those grids already matches, so no entity is tested.

*A search picks whole grids, never single entities:*

```mermaid
flowchart LR
  task["Find Nearest Target<br/>Kinds = Crop, Tags = Harvest, Ready"] --> keys["GetGridKeys<br/>walks the type table (a few dozen),<br/>not the entities"]
  keys --> g1["grid Corn · Harvest"]
  keys --> g2["grid Wheat · Harvest"]
  keys --> g3["..."]
  g1 & g2 & g3 --> near["growing squares around the villager<br/>items carry their location:<br/>distance without visiting entities"]
  near --> reach["first candidate in the same NavMesh region<br/>with a free point next to it"]
```

The grids are kept up to date as the engine does it for its obstacle grid (`UMassNavigationObstacleGridProcessor`): a tag
marks filed entities and a fragment remembers where.

*Life of an entity in the grids:*

```mermaid
sequenceDiagram
  participant WS as World subsystem (game thread)
  participant EM as Entity manager
  participant GP as Grid processor (before StateTrees)
  participant GR as Grid remover (observer)
  WS->>EM: CreateEntity(kind archetype, type shared fragment) + state tag
  GP->>GP: chunk without InGrid tag: type from shared fragment, state from archetype tag
  GP->>EM: grid(type, state).Add, remember cell, defer AddTag InGrid
  Note over WS: villager starts work on a crop
  WS->>WS: State = Idle in the fragment (at once)
  WS->>EM: one deferred command: state tags = State, RemoveTag InGrid
  GP->>GP: next frame: remove from old grid by cell, add to grid of the new state
  WS->>EM: DestroyEntity (used up)
  EM->>GR: GridCell fragment removed
  GR->>GR: remove from its grid by cell
```

The state tags are set by **one** deferred command that reads the state when it runs. Separate add and remove commands would
be flushed in buckets (adds before removes): a crop going Ready → Idle → Ready in one frame would lose its Ready tag.

## Work: gathering, farming, building

*A frame, in order:*

```mermaid
sequenceDiagram
  participant T as Subsystem Tick
  participant G as Grid processor
  participant S as StateTree (villagers)
  participant C as Construction processor
  participant M as Timer processor
  participant F as Deferred commands
  T->>T: create queued interactables, save if asked, cursor stand-ins, NavMesh regions
  G->>G: file new and changed entities
  S->>S: find target, walk, BeginWork / TakeResource / AddConstructionWork (only adds PendingWork)
  C->>C: sites with PendingWork: progress, stage mesh, completion
  M->>M: crop timers count down (worker threads)
  F->>F: tags, destroys, timer expiry (crop Ready / Harvest, next stage mesh)
```

- **Resources**: `BeginWork` gives the work time, `TakeResource` lowers the amount and removes the entity when it is used up.
- **Crops**: Ready (needs care) → work → timer → Ready of the next stage; at the last stage Harvest → work → back to stage 0.
- **Buildings**: villagers only add work. The construction processor applies it, shows the stage mesh (started, half built,
  finished) and completes: villagers move in, the monument wins, a bridge spawns its next piece, the game is saved.

*A building or bridge piece:*

```mermaid
stateDiagram-v2
  [*] --> Stage0: placed (UnderConstruction tag)
  Stage0 --> Stage1: work reaches 1
  Stage1 --> Finished: work reaches the last stage
  Finished --> [*]: tag removed, villagers / next bridge piece / save
```

## Bridges

*Placing, building, and the crossing check:*

```mermaid
flowchart TB
  plan["Build mode (BP_BridgeBuilder)<br/>BridgePathfinderComponent finds paths;<br/>blocked by entities of BlockingKinds and by bridge paths"] --> check{"CheckBridgePlacement<br/>crosses a bridge?<br/>(also unbuilt parts)"}
  check -- yes --> red["placement red;<br/>the bridge in the way as see-through ghost,<br/>all pieces finished"]
  check -- no --> place["Place: PlaceBridge(path, end type, middle type)<br/>stores the whole path, spawns piece 0 only"]
  place --> build["villagers build piece n,<br/>approaching only from the finished side"]
  build --> next{"last piece?"}
  next -- no --> spawn["spawn piece n+1 under construction"] --> build
  next -- yes --> done["bridge finished"]
```

- The bridge keeps its whole footprint from the start: no other bridge or building may take its path, even where nothing
  is built yet.
- The far-shore bug (6) cannot happen anymore. Only the next piece exists as a construction site, and its approach point
  is on the finished part.
- **Piece orientation matters.** The bridge meshes are walked along their local Y axis. The yaws on `DA_BridgeEnd` and
  `DA_BridgeMiddle` (Bridge Near Yaw / Bridge Far Yaw) are 90 / 270 for the ends and 90 for middle pieces, as in
  `BPC_BridgeSpawn`. With 0 the rails stood across the way, the NavMesh broke into islands on the deck, and builders stopped
  at the first piece over water.

## Path finding for thousands

```mermaid
flowchart LR
  task["StateTree task<br/>writes a request, sleeps"] --> frag["FCropoutPathRequestFragment"]
  frag --> proc["UCropoutPathRequestProcessor<br/>at most MaxPathSearchesPerFrame searches"]
  proc --> engine["engine path fragments,<br/>move starts, villager woken"]
  engine --> cont["UCropoutPathContinueProcessor<br/>next piece of a long path, any thread"]
  regions["FCropoutNavRegions<br/>connected parts of the NavMesh"] -. "reachable? same number" .-> task
```

Searches are still synchronous on the game thread. The budget spreads a burst over several frames. Threading (for example
per NavMesh quadrant) is a later step.

## Saving and loading

*Entity records next to the old fields:*

```mermaid
flowchart LR
  subgraph run["Running game"]
    ws["World subsystem<br/>GetInteractableRecords: a Mass query, chunk by chunk<br/>GetBridgeRecords: path, piece types, finished, progress"]
  end
  subgraph save["BP_SaveGM"]
    ei["EntityInteractables<br/>class, transform, progress, amount, mesh, under construction"]
    eb["EntityBridges"]
    sv["SaveVersion = 2"]
  end
  ws -- "BP_GI Update All Interactables" --> ei & eb & sv
  ei & eb -- "BP_GM Spawn Loaded Interactables:<br/>LoadInteractables" --> ws
  sv -- "BP_GI LoadGame: below 2 → new island" --> new["new island"]
```

- Interactables placed in the same frame (still queued) are saved too.
- A save that a finished building triggers inside Mass processing waits for the subsystem Tick, where queries are allowed.
- The town center is still an actor and keeps the old `Interactables` list.

## What was tested (PIE, 2026-12-21)

| Test | Result |
|---|---|
| Old save | rejected, "Old save format: starting a new island", 86 entities spawned |
| Gathering | wood +140, stone +40 in 75 s; a used-up tree removed |
| House placed as site | built through its stages in about 6 s, two villagers moved in |
| Farming | two fields through all stages and harvest, repeatedly |
| Bridge over a real inlet (5 pieces, builders on both shores) | built in order from the placed shore in about 21 s |
| Crossing bridge | rejected while the other is unbuilt, and after clearing ghosts; 5 ghost pieces shown |
| Area check on an unbuilt bridge path | blocked |
| Save | version 2, 86 entity records, 1 bridge |
| Load | same entities and bridge, construction continued after loading |
| Stopping PIE during work and construction | no errors or ensures in the log, in all runs |

**Not tested:** large counts (5,000 to 10,000), the bridge planning by hand with a mouse, a packaged build.

## Known limits

- **Grids lag by one frame.** An entity enters its grid, or moves to the grid of a new state, when the grid processor next
  runs. `IsAreaFree` in the same frame does not see a building placed in that frame. The placement preview runs every frame,
  so this has not shown in play.
- **No wobble or hit animation on interactables.** The old actors wobbled when worked on; entities have no actor for it.
- **Bridge planning is still actor-based.** `BP_BridgeBuilder` and `BPC_BridgeSpawn` show the alternatives while planning;
  only placing creates entities.
- **Plugin Blueprint depends on the project.** `/IslandGenerator/Spawner/BP_Spawner` calls `CropoutWorldSubsystem`.
- **Path searches are synchronous** (budgeted).
- **Old saves start a new island.**
- `BP_BridgeBuilder`: a TODO comment box moved from `OnDestroyed` to the Rotate event (cosmetic).

## Mistakes worth avoiding

- **Never filter entities per entity by class** (`IsChildOf`) or by a type mask. Put what you select by into the archetype
  (tag, shared fragment) or into the partition of a grid.
- **Separate add/remove tag commands can undo each other** when flushed in buckets. Use one command that applies the current
  state.
- **Check walkability of a mesh before choosing its yaw.** Trace a grid over it at yaw 0 (`Saved/Analysis/s4/mesh_profile.py`).
- **A bridge test on dry land proves nothing.** Find real water with traces (`probe_rays` in `stage4_test.py`).
- **PIE overwrites the save.** Back it up (`Saved/Analysis/SaveGamesBackup/SAVE_before_stage4.sav`) and restore it after.

Test scripts (local, not in git): `Saved/Analysis/s4/stage4_test.py` with `smoke_run`, `load_and_probe`, `pond_run`,
`pond_nav`. Run them through `in_pie` from `stage3_test.py`, after `pie_lib.py`.
