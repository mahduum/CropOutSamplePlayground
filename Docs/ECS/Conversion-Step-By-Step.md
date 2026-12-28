# How Cropout's villagers were converted to Mass, step by step

Branch `cropout-ecs`, Unreal Engine 5.9. This document tells what was done, in which order and why, so that the same can be
repeated for another project or entity type. The design itself is in `Cropout-ECS-Plan.md`. To read the code, start with the
comment at the top of `Source/CropoutSampleProject/Mass/CropoutMassTypes.h`.

**Stage 4** (trees, stones, crops, buildings and bridges as entities, path finding for thousands) is in `Stage4-Plan.md`.

**Result.** 500 villagers used to take 47.6 ms per frame. They now take 14.8 ms, with the same jobs, orders, looks and sounds.

| | Before | After |
|---|---|---|
| A villager is | a pawn with an AI controller | a Mass entity (an id with data) |
| Decisions | 4 Behavior Trees, 12 Blueprint tasks, EQS | one Mass StateTree, C++ tasks |
| Animation far away | animation Blueprint on an actor | instanced static mesh, animated by textures (AnimToTexture) |
| Animation up close | animation Blueprint | avatar actor, animated by the Unreal Animation Framework (UAF) |

Terms used below: a **fragment** is a small struct of data on an entity, a **processor** is code that runs each frame over all
entities with certain fragments, a **trait** adds fragments and settings to an entity type in an asset, and the **avatar** is
the actor that shows one villager.

## The design at a glance

A villager is data. Everything that acts on it is a separate part, and an actor exists only while somebody can see the
villager up close.

*The game talks to entities through two doors, and actors only display them:*

```mermaid
flowchart TB
  subgraph game["Game, in Blueprint"]
    player["BP_Player<br/>selects, gives orders"]
    gm["BP_GM<br/>stock, new villagers"]
    gi["BP_GI<br/>save game"]
    hud["UI_Layer_Game<br/>stock, villager count"]
  end
  subsystem["CropoutVillagerSubsystem<br/>in: spawn, order, cursor. Out: records to save"]
  bridge["CropoutBlueprintBridge<br/>take from a tree, build, add to the stock, eat"]
  subgraph mass["Mass: the simulation, one entity per villager"]
    tree["StateTree<br/>decides what to do next, sleeps until it is woken"]
    entity["Entity: data only<br/>position, speed, path, job, load, targets, hunger, looks, current action"]
    walk["NavMesh walking<br/>path, steering, height, turning"]
    processors["Processors, every frame over all villagers<br/>level of detail, walking, hunger, display"]
    tree --- entity --- walk
    entity --- processors
  end
  avatar["Avatar actor, animated by UAF<br/>BP_VillagerAvatar. Can be selected.<br/>Copies the entity and decides nothing."]
  instance["Instance, animated by AnimToTexture<br/>One of many copies of a static mesh.<br/>No actor, no collision."]
  game <--> subsystem
  subsystem <--> mass
  mass --> bridge --> game
  mass -- "near the camera or the cursor" --> avatar
  mass -- "everyone else" --> instance
```

Blueprints never touch an entity directly. Calls into the simulation go through the subsystem, calls out of it go through the
bridge. So the game does not need to know whether a villager currently has an actor.

## Stage 0: understand the old game and decide what to convert

1. Read the villager Blueprint, the job table, the Behavior Trees and every Blueprint that talks to villagers (game mode, game
   instance, player, house). The findings are in the plan under "What Cropout's villagers did before".
2. Chose what becomes an entity. Villagers do: there can be many, and they all do the same things. Trees, stones, crops and
   buildings stay actors: they are few, placed by the player, saved, and full of their own Blueprint logic.
3. Cut the work into three stages that each leave a playable game: entities, decisions, animation.
4. Wrote a skill in `X:/AI/Skills` for each engine plugin that had none.

## Stage 1: villagers become entities

5. **Plugins and modules.** Enabled the Mass plugins in the `.uproject` and added the modules to `Build.cs`.
6. **Data.** `CropoutMassTypes.h`: `FCropoutVillagerFragment` (job, load, targets, hunger), `FCropoutVillagerParameters` (values
   shared by the whole entity type) and the tag `FCropoutVillagerTag`.
7. **Trait.** `UCropoutVillagerTrait` adds that data and shows the tunable values in the editor.
8. **Entity asset.** `DA_VillagerEntityConfig` combines the trait with the engine's traits for movement, steering, orientation,
   NavMesh navigation, level of detail, visualization and StateTree.
9. **Entry point for Blueprints.** `UCropoutVillagerSubsystem`: spawn a villager, give an order, list villagers for saving, count.
   It postpones spawns that are requested while Mass is working.
10. **Avatar.** `BP_VillagerAvatar`, a copy of `BP_Villager` without AI and movement, on the C++ class
    `ACropoutVillagerAvatar`. It decides nothing. A processor copies position, speed, job and action to it each frame.
11. **Visualization.** The engine's visualization processors do not start on their own. Cropout has its own subclasses, limited
    to villagers by the tag. The trait's `LOD Params > Filter Tag` must name the same tag, or every villager stays invisible.
12. **Hunger.** One processor replaces a 24 second timer on each pawn.
13. **Blueprint bridge.** `CropoutBlueprintBridge` is the only place that calls gameplay that is still in Blueprint.
14. **Callers.** `BP_GM`, `BP_GI` and `BP_Player` now use the subsystem. Existing saves still load.

## Stage 2: Behavior Trees become one StateTree

15. Wrote a C++ task for each thing the old trees did (find a target, gather, farm, construct, deliver, wait and so on). The table
    in the plan maps every old task to its replacement.
16. Built `ST_VillagerMass`: one state per job, chosen by the job stored in the entity. Delivering comes first, so that nobody
    loses a load when their job changes.
17. Walking uses the engine's `NavMesh Path Follow` task.
18. An order changes the job and sends the event `Cropout.Villager.JobChanged`. The tree then selects again from its root.
19. Tested all jobs, deliveries, meals, starvation, a finished house, new game and loading. Committed as `fdd6605`.

## Stage 3: animation

### Measure first

20. Recorded the frame time with 5, 100, 300 and 500 villagers (numbers below). The cost grew with the
    number of actors: 500 villagers needed 4607 draw calls.

### Far away: AnimToTexture

21. Copied the old bake to `/Game/Characters/Meshes/VillagerInstanced/` and baked it again, because the original had an empty frame
    table. Hair, hats and tools were baked too, as separate meshes.
22. Changed the materials: values that belonged to a component (skin and outfit colour) now come from per-instance data, behind
    the four values AnimToTexture itself needs.
23. Wrote the trait **Cropout Villager Animation** (`CropoutInstancedAnimation.h`). In the asset it lists the bake, the clip for
    idling, walking, carrying and delivering, and per job the work clip, hat and tool.
24. Wrote its processor: it picks the clip, the outfit and the colours of every instance and sends them to the instanced meshes.
25. Two small component classes draw the instances into the custom depth buffer, so the silhouettes behind buildings still work.
26. Made the put-down animation a clip of its own (`A_PutDown`, the pick-up clip reversed). Texture animation cannot play backwards.

### Who is an avatar

27. Set the distances per level in `DA_VillagerEntityConfig` (see "Setting the distances per entity type"), following the
    entity assets of `UE5MassTest`.
28. Instances have no collision, so the player could not pick them. Villagers within `Interaction Radius` of the cursor, and the
    selected one, are therefore always avatars. `BP_Player` reports the cursor position to the subsystem.
29. Made avatars reusable (`IMassActorPoolableInterface`). Without that, Mass destroys and creates an actor at every switch.

### Up close: UAF

30. Created in `/Game/Characters/Animations/UAF/`: `SV_Villager` (two variables: clip and blend time), `AG_Villager` (a Blend Stack that
    blends to whatever clip it is given) and `S_Villager` (runs the graph and writes the pose to the mesh).
31. Put a `UUAFComponent` on the avatar and switched the animation Blueprint of its body off. Avatar and instance ask the same
    function for their clip, so they cannot disagree.
32. Set the villager clips to loop. UAF takes that from the clip.
33. Copied the effects of the work montages to the clips, since montages are no longer played. The montages were not changed.
34. Moved sounds and effects from the actor to the entity: the processor reads them from the clips and plays them when they are
    due. Distant villagers are heard and their effects seen as well.

## Traits: what a villager is made of

A trait is a building block in the entity asset. It adds data to the villager and settings for designers. It contains no
behaviour of its own: processors do the work, and they pick up every entity that has the data they need.

*Nine traits in one asset become one template, and every villager is made from it:*

```mermaid
flowchart LR
  asset["<b>Asset: DA_VillagerEntityConfig</b><br/>Cropout Villager<br/>Movement<br/>Steering<br/>Smooth Orientation<br/>NavMesh Navigation<br/>LOD Collector<br/>Movable Visualization<br/>StateTree<br/>Cropout Villager Animation"]
  subgraph template["Template: built once, at the first spawn in a world"]
    own["<b>Copied for each villager</b><br/>job, load, targets, hunger<br/>position, speed, move target<br/>path, level of detail<br/>clip and its start time"]
    shared["<b>Stored once for all</b><br/>meal size and interval<br/>maximum speed<br/>distances per level of detail<br/>clips, hats, tools, hair"]
    tag["<b>Tag</b><br/>says: this is a villager"]
  end
  entities["<b>Entities</b>, one per villager<br/>set after spawning: place, saved job,<br/>number for the looks"]
  processors["<b>Processors</b><br/>ask for fragments and tags, never for classes.<br/>No trait, no fragment: the entity is skipped"]
  asset --> template --> entities
  processors --> entities
```

Seven traits come with the engine, two are Cropout's own.

| Trait | Adds to each villager | Set in the asset |
| --- | --- | --- |
| **Cropout Villager** | `FCropoutVillagerFragment` (job, load, targets, hunger), `FCropoutVillagerVisualFragment` (looks, action), transform, link to the actor, villager tag | first job Idle, a meal of 3 food every 24 s, `Interaction Radius` 300 cm, NavMesh size 50 x 144 cm |
| Movement | speed, force, wanted movement | `Max Speed` 300 cm/s, `Max Acceleration` 4000 |
| Steering | move target, steering state | `Low Speed Threshold` 50, so that standing villagers do not drift |
| Smooth Orientation | nothing, only settings | engine defaults |
| NavMesh Navigation | path, the next 8 points of it, agent radius and height | no settings |
| LOD Collector | distance to the camera, visibility | no settings |
| Movable Visualization | current level of detail and representation | avatar class, instanced mesh, distances and limits |
| StateTree | handle to the running tree | `ST_VillagerMass` |
| **Cropout Villager Animation** | current clip and its start time | the bake, all clips, hats, tools, hair, `Last LOD With Effects` |

The NavMesh trait has no field for the size of a villager. `Cropout Villager` therefore holds it, and the subsystem writes it
to the entity after spawning. With the engine's default size, villagers would use the wrong NavMesh.

## Walking: how the navigation layer is used

Villagers walk on the same NavMesh as before, but without pawn, AI controller or Character Movement. Cropout's tasks choose
the destination. The engine's MassNavMeshNavigation does the walking.

*The tree picks a reachable point, processors walk there, a signal wakes the tree:*

```mermaid
flowchart TB
  navmesh["<b>NavMesh, agent Main</b><br/>moves the point onto the mesh, looks for a complete path.<br/>Partial path = not reachable"]
  finder["<b>Task: find a place</b><br/>beside the nearest tree, crop, house or town center,<br/>or a random spot when idle"]
  follow["<b>Task: NavMesh Path Follow</b><br/>engine task, requests the path.<br/>While the villager walks, the tree sleeps"]
  pathp["<b>Path processor</b><br/>8 points of the path at a time,<br/>writes the move target: where to be right now"]
  steering["<b>Steering processor</b><br/>turns the move target into a force"]
  movement["<b>Movement processors</b><br/>force to speed to position, at most 300 cm per second"]
  height["<b>Height and turning</b><br/>height follows the path points, body turns where it walks"]
  transform["<b>Transform of the entity</b><br/>the only true position"]
  shown["<b>Avatar or instance</b><br/>is placed there, at the end of the same update"]
  finder <--> navmesh
  finder --> follow --> pathp --> steering --> movement --> height --> transform --> shown
  pathp -. "done: wake the tree" .-> follow
```

- **Where to go.** The finder tasks in `CropoutVillagerTasks.cpp` test for a complete path first. A tree across the river is
  skipped, and the next nearest is tried.
- **The connection** is a binding in `ST_VillagerMass`: the output `TargetLocation` of the finder is the input of `NavMesh
  Path Follow`. Every `Walk` state has this pair.
- **Which NavMesh.** Cropout has two agent sizes, Main and EdgePadding. Tasks and engine both select it by the villager's
  radius and height (50 x 144 cm).
- **Onto the ground.** Nothing pulls an entity down, because there is no physics. New villagers are therefore moved onto the
  NavMesh, searching up to 100 cm sideways and 400 cm up or down (`Nav Projection Extent` in Project Settings > Game >
  Cropout Mass).
- **Already there.** A path with a single point never reports its end, and the villager would wait forever. `SetDestination`
  handles this case with its own wake-up.
- **No path at all.** An idle villager that finds no reachable spot is moved to one near the town center (state `Recover`).
- **Player's preview line.** `BP_Player` still asks the NavMesh directly for the line it draws while dragging. That is
  display only.

## Player and interface: orders in, numbers out

The interface was not changed and knows nothing about entities. It listens to two events of `BP_GM`, as it did when villagers
were pawns.

*Orders go in through the avatar, numbers come out through the game mode:*

```mermaid
flowchart TB
  subgraph in["In: the player gives an order"]
    direction LR
    point["<b>Point</b><br/>BP_Player reports the cursor position"]
    appear["<b>Avatars appear</b><br/>within 300 cm, so there is something to pick"]
    select["<b>Press: select</b><br/>this villager keeps its avatar while dragging"]
    release["<b>Release on target</b><br/>avatar gets the target: BPI_Villager.Action"]
    command["<b>CommandVillager</b><br/>first tag of the target is the job: Wood, Build ..."]
    entity["<b>Entity</b><br/>new job, this target first, old load gone"]
    event["<b>Event and signal</b><br/>JobChanged says why, signal wakes the tree"]
    restart["<b>StateTree</b><br/>chooses again from the top"]
    point --> appear --> select --> release --> command --> entity --> event --> restart
  end
  subgraph out["Out: the interface shows what villagers did"]
    direction LR
    deliver["<b>Deliver, or eat</b><br/>StateTree task, or hunger processor"]
    bridge["<b>Blueprint bridge</b><br/>Add Resource, Remove Target Resource"]
    stock["<b>BP_GM</b><br/>changes the stock. No food left: game lost"]
    hud["<b>UIE_Resource</b><br/>told by the event Update Resources"]
    build["<b>Construct</b><br/>StateTree task, last step of a house"]
    house["<b>BPC_House</b><br/>asks for as many as it has room for"]
    spawn["<b>BP_GM</b><br/>spawns through the subsystem, then saves"]
    counter["<b>UI_Layer_Game</b><br/>told by the event Update Villagers"]
    deliver --> bridge --> stock --> hud
    build --> house --> spawn --> counter
  end
  in --> out
```

- **The player needs an actor to pick.** An instance has no collision. So `BP_Player` sends the cursor position to the
  subsystem, and villagers near it become avatars before they are clicked.
- **Event and signal are both needed.** The event `Cropout.Villager.JobChanged` tells the tree why it should choose again.
  The signal tells Mass to run the sleeping tree at all.
- **Hunger is collected.** The processor adds up what everyone eats in a frame and calls `BP_GM` once, after its loop.
  Blueprint code must not run while Mass is reading entities.
- **New villagers may wait a frame.** A house is finished inside a StateTree task, while Mass is working. The subsystem then
  puts the spawn on a list and does it in its next tick.
- **An order also saves.** After passing on the order, the avatar asks `BP_GI` to save all villagers.

## Data: from assets to the running game to the save file

The save file kept its old format. A villager is saved as its place and its job, and is created anew from the entity asset
when the game is loaded.

*Assets describe, entities live, and the save keeps only place and job:*

```mermaid
flowchart LR
  subgraph assets["Assets, made by designers"]
    settings["<b>Project Settings</b><br/>Game, Cropout Mass: entity asset, job table"]
    config["<b>Entity asset</b><br/>traits and StateTree"]
    jobs["<b>DT_Jobs</b><br/>valid jobs, and hat and tool of the avatar"]
    bake["<b>Animation</b><br/>clips, UAF assets, bake, bone textures"]
  end
  subgraph run["Running game, in memory"]
    sub["<b>Villager subsystem</b><br/>loads both at game start, turns the asset into a template,<br/>keeps the list of villagers"]
    ent["<b>Entities</b><br/>saved: place, job<br/>only while running: load, targets, hunger,<br/>path, tree state, looks, clip"]
    gm["<b>BP_GM</b><br/>the stock"]
    world["<b>World subsystem</b> (stage 4)<br/>trees, crops, buildings, bridges as entities"]
  end
  subgraph save["Save: BP_SaveGM"]
    gi["<b>BP_GI</b><br/>fills the save object, writes it in the background: SAVE.sav"]
    sv["<b>Villagers</b><br/>list of ST_Villager: place, job"]
    sr["<b>Resources</b><br/>amount per kind"]
    si["<b>EntityInteractables, EntityBridges</b><br/>class, place, progress, amount; bridge paths<br/>SaveVersion 2"]
  end
  settings --> sub
  config --> sub
  jobs --> sub
  bake --> ent
  sub --> ent
  ent <--> sv
  gm <--> sr
  world <--> si
  gi --- sv
```

### From asset to entity

1. The subsystem loads the entity asset and the job table when play begins. Both are references in Project Settings > Game >
   Cropout Mass.
2. At the first spawn, every trait writes its part into a template (`BuildTemplate`). This happens once per world.
3. `SpawnVillager` creates an entity from the template. It then sets what differs between villagers: place, direction, a
   random number for the looks, and the saved job if it is in `DT_Jobs`.
4. Mass starts the villager's StateTree when it processes the entity next.

A changed value in the asset is therefore valid for villagers after the next start of the game, not for those already
running.

### Saving

1. `BP_GI` (`Update All Villagers`) asks the subsystem for `GetVillagerRecords`: place and job of every villager, including
   those still waiting to be spawned.
2. It copies them into `Villagers`, a list of `ST_Villager`, in the save object `BP_SaveGM`.
3. `Async Save Game to Slot` writes the whole object to `Saved/SaveGames/SAVE.sav`. The engine serializes all its variables
   by name.

Villagers are saved after an order and after new villagers are added. The stock is saved 5 seconds after something was
delivered, buildings and crops when they change. There is no timer, and eating alone does not save the stock.

### Loading

1. `BP_GI` reads the file when the game starts.
2. A save with `SaveVersion` below 2 (from before stage 4) is dropped and a new island starts.
3. After the island is built, `BP_GM` restores the interactables (`LoadInteractables`, see `Stage4-Plan.md`), then the
   stock, then the villagers (`Load Villagers` calls `SpawnVillager` for each record).

| Value | Saved | After loading |
| --- | --- | --- |
| Place | yes | same place, moved onto the NavMesh |
| Job | yes | same job, work starts over |
| Load in the hands | no | lost |
| Target and path | no | the nearest target is searched again |
| Time to the next meal | no | full interval again (24 s) |
| State of the StateTree | no | starts from the root |
| Hair, skin and outfit colour | no | chosen at random again |

Entity handles are never saved. They are only valid while the game runs. To save another value, it needs a field in
`FCropoutVillagerRecord` and in `ST_Villager`, one line each in `GetVillagerRecords` and `SpawnNow`, and the pins in `BP_GI`
and `BP_GM`.

## Animation at each level of detail

Both ways of animating start from the same choice of clip. A villager therefore does the same thing whether it is an avatar
or an instance.

*One function picks the clip, the level of detail decides who plays it:*

```mermaid
flowchart TB
  select["<b>SelectClip: state of the entity to clip</b><br/>working: clip of the job. Delivering: put down.<br/>Walking: with or without load. Otherwise: idle"]
  subgraph high["High, up to 120 m: avatar with UAF"]
    sync["<b>Avatar sync processor</b><br/>hands place, job, action and clip to the actor"]
    uaf["<b>UAF component</b><br/>blends to the new clip within 0.25 s"]
    skm["<b>Skeletal mesh</b><br/>gets the finished pose for its bones"]
    sync --> uaf --> skm
  end
  subgraph far["Medium and Low, to 1000 m: AnimToTexture"]
    inst["<b>Instanced animation processor</b><br/>picks the outfit, writes 7 numbers per villager"]
    ism["<b>Instanced static meshes</b><br/>body, hair, hat, tool: each drawn for many"]
    gpu["<b>Material, on the graphics card</b><br/>reads the bone textures and moves the mesh"]
    inst --> ism --> gpu
  end
  fx["<b>Sounds and effects, the same for both</b><br/>the instanced animation processor follows the time of the clip and plays them when they are due"]
  select --> high --> fx
  select --> far --> fx
```

| Level | Shown as | Animated by | Change of clip | Cost |
| --- | --- | --- | --- | --- |
| High | actor with skeletal mesh | UAF for the body, two small animation Blueprints for hair and hat | blended, 0.25 s | one actor each, work on the processor |
| Medium | instances of reduced static meshes | bone textures in the material | immediate | 7 numbers per villager and frame |
| Low | the same as Medium | the same as Medium | immediate | the same as Medium |
| Off | nothing | nothing | none | only the simulation goes on |

Medium and Low are set up identically today. They are separate so that Low can get something cheaper later. Villagers near
the cursor and the selected one are always High, whatever their distance.

**Switching without a visible jump.**

- The entity remembers the clip and when it started (`FCropoutInstancedAnimationFragment`). When an avatar becomes an
  instance, the instance goes on at the same frame.
- Avatar and instance compute hair and colours from the same random number of the entity.
- Hat and tool come from the job. An avatar takes them from `DT_Jobs`, an instance from the animation trait. Change both when
  you change one.
- Instances that walk or idle start at different times, so that a crowd does not move in step.

## How the animations were prepared and configured

No movement was animated anew. The existing clips were prepared so that UAF and AnimToTexture can both play them, and then
written into textures.

*Meshes and clips are prepared, baked once, and read by material and trait:*

```mermaid
flowchart TB
  src["<b>Original meshes</b><br/>body of 14,140 triangles, 6 hair styles, 5 hats, 6 tools"]
  red["<b>Reduced static meshes</b><br/>body 3000, others 300 to 400.<br/>Hats moved to the head, tools to the right hand"]
  clips["<b>Original clips</b><br/>8 clips in Animations/, effects only on the montages"]
  prep["<b>Prepared clips</b><br/>looping switched on, effects copied into the clips, A_PutDown added"]
  bake["<b>Bake: Animation To Texture</b>, one data asset per mesh<br/>DA_VillagerInstanced: body and all 9 clips<br/>DA_VillagerHair01 and so on: the parts, against the same bone textures"]
  ranges["<b>Frame table</b><br/>first and last frame of each clip, 403 frames in all"]
  bones["<b>Two bone textures</b>, position and rotation<br/>a column per bone (35), a row per frame, shared by all"]
  weights["<b>Weight textures</b><br/>which bones move a vertex,<br/>one for the body and one for every part"]
  trait["<b>Animation trait</b><br/>looks up the frames of the clips chosen by the designer"]
  mat["<b>Material instances with the layer ML_BoneAnimation</b><br/>read the row of the bone textures for the current time<br/>and move every vertex by its bones"]
  src --> red --> bake
  clips --> prep --> bake
  bake --> ranges --> trait
  bake --> bones --> mat
  bake --> weights --> mat
```

### Step 1: the clips

1. **Looping.** `Loop` was switched on in the eight clips that repeat. UAF reads this switch. Without it, a villager freezes
   at the end of a clip.
2. **Effects.** The particle effects sat on the work montages, which are no longer played. They were copied at the same time,
   place and size into a track named `Effects` of the clips. Sounds were already in the clips.
3. **Putting down.** The old montage played `A_PickingUp` backwards. Neither the material nor UAF's sequence player does
   that. So `A_PutDown` was made: all 31 key poses of every bone in reverse order, with sound and effect at the matching new
   times.

| Clip | Played when | Frames in the bake | Length | Sounds | Effects |
| --- | --- | --- | --- | --- | --- |
| `A_Idle` | nothing else applies | 216 to 276 | 2.00 s | 0 | 0 |
| `A_Walk` | walking | 344 to 366 | 0.73 s | 2 | 0 |
| `A_Carry` | walking with a load | 31 to 53 | 0.73 s | 2 | 0 |
| `A_Gathering` | job Food | 125 to 215 | 3.00 s | 2 | 2 |
| `A_Woodchopping` | job Wood | 367 to 402 | 1.17 s | 1 | 1 |
| `A_Mining` | job Stone | 277 to 312 | 1.17 s | 1 | 1 |
| `A_Farming` | job Farming | 54 to 124 | 2.33 s | 5 | 2 |
| `A_Building` | job Build | 0 to 30 | 1.00 s | 1 | 1 |
| `A_PutDown` | delivering, once | 313 to 343 | 1.00 s | 1 | 1 |

### Step 2: the meshes

4. The body was reduced to 3000 triangles and copied into the static mesh `SM_VillagerInstanced`.
5. Hair, hats and tools became static meshes of their own, 300 to 400 triangles each. Hats and tools were first moved to
   where the sockets `headSocket` and `hand_rSocket` hold them.

### Step 3: the bake

6. `DA_VillagerInstanced` lists the mesh, the nine clips and the textures. The action *Animation To Texture* fills the
   textures and the frame table.
7. The parts were baked against the same bone textures. Hair and hats follow the bone `head`, tools `hand_r`.
8. *Update Material Instance From Data Asset* passed the results to the material instances.

| Setting of `DA_VillagerInstanced` | Value | Why |
| --- | --- | --- |
| Mode | Bone | textures stay small, and hats and tools can share them |
| Sample Rate | 30 per second | one row per frame of the clips |
| Precision | 16 bits | fine enough for hands and tools |
| Num Bone Influences | Four | joints bend smoothly |
| Auto Play | on | the material runs the clip by itself |
| UV Channel | 1 | channel 0 holds the normal texture coordinates |
| Position and rotation texture | 35 x 404 pixels | 35 bones, 403 frames and the rest pose |

### Step 4: the materials

Skin and outfit colours used to be values of a component. All instances in a component would have had the same colour. They
now come from seven numbers that every instance carries.

| Number | Meaning | Used by |
| --- | --- | --- |
| 0 | time offset, so that the clip is at the right frame now | AnimToTexture |
| 1 | play rate, always 1 | AnimToTexture |
| 2, 3 | first and last frame of the clip | AnimToTexture |
| 4 | skin colour | body material |
| 5 | shift of the outfit colour | body material |
| 6 | hair colour | hair material |

To change the clip, the processor only writes another first and last frame. The processor does not move a single bone.

### Step 5: the trait

The trait **Cropout Villager Animation** in `DA_VillagerEntityConfig` connects it all. Designers set these fields:

- `Baked Animations`: the data asset of the body, where the frame ranges are looked up
- `Idle`, `Walk`, `Carry`, `Deliver`: the clips for everyone
- `Jobs`: for each job the work clip, the hat and the tool
- `Hair`: the six hair meshes to choose from, and `Carried Load`: the crate
- `Last LOD With Effects`: the farthest level that still has sounds and effects, now Low

### Adding a new clip

1. Set it to loop if it repeats, and put sounds and effects directly on the clip.
2. Add it to `Anim Sequences` of `DA_VillagerInstanced`, bake again, and check its frame range.
3. Bake the parts again as well. The size of the shared textures has changed.
4. Update the material instances and choose the clip in the trait. The avatar needs nothing else, it uses the same clip.

## How UAF works and how it is set up

The Unreal Animation Framework replaces the animation Blueprint of the body. An animation Blueprint decides by itself what to
play. Here the entity has already decided, so UAF only blends to the clip it is given.

*Cropout only names the clip, the UAF system blends to it and writes the pose:*

```mermaid
flowchart TB
  sync["<b>Avatar sync processor</b><br/>clip chosen by SelectClip, for example A_Mining"]
  play["<b>Avatar: PlayClip</b><br/>only when the clip changes: SetVariable, twice"]
  sv["<b>SV_Villager: variables</b><br/>Animation: the clip. BlendTime: 0.25 s"]
  subgraph s["S_Villager: the system, run by the UAF component of the avatar"]
    init["<b>Once, at the start: Make Reference Pose</b><br/>notes the bones and the rest pose of the mesh"]
    subgraph run["Every frame, before physics: Run Graph AG_Villager"]
      stack["<b>Trait stack: Blend Stack + Notify Filter</b><br/>plays the clip, blends from the old one, notifies off"]
    end
    write["<b>Then: Write Pose</b><br/>gives the finished pose to the mesh component"]
    init ~~~ run
    run --> write
  end
  mesh["<b>SkeletalMesh: the body of BP_VillagerAvatar</b><br/>Enable Animation is off, so no animation Blueprint overwrites the pose"]
  sync --> play --> sv --> s
  write --> mesh
```

### The parts

| Part | What it is | Compared with an animation Blueprint |
| --- | --- | --- |
| `S_Villager`, a UAF System | the program: what runs at the start and in every frame | Event Graph |
| `AG_Villager`, a UAF Anim Graph | how the pose is made | Anim Graph |
| Trait stack in `AG_Villager` | one node built from several small abilities; not related to Mass traits | a node such as Blend Poses |
| `SV_Villager`, Shared Variables | the values the game may set, scope *Input* | variables set from outside |
| `VillagerAnimation`, a UAF Component | runs the system for one actor | the Anim Instance |

The **Blend Stack** does the main work. When `Animation` changes, it starts a player for the new clip and blends from the old
one over `BlendTime`. There are no states or transitions to maintain.

### Setting it up

1. Enable the plugins **UAF** and **UAFAnimGraph**, and add the module `UAF` to `Build.cs`.
2. Create the Shared Variables `SV_Villager` with two variables of scope *Input*: `Animation` (type Object, not Anim
   Sequence, because the Blend Stack expects exactly that type) and `BlendTime` (float, 0.25).
3. Create the graph `AG_Villager` and add the shared variables. Add one trait stack with *Blend Stack*, connect both
   variables to it, and connect its result to *Animation Output*.
4. Add the trait *Notify Filter* to the same stack and switch notifies off. Otherwise the avatar would play sounds and
   effects a second time.
5. Copy the template `S_DefaultCharacter` of the UAF plugin to `S_Villager`, and choose `AG_Villager` in its variable
   `Graph`.
6. The avatar class creates the UAF component. In `BP_VillagerAvatar`, set its asset to `S_Villager`, its output component to
   `SkeletalMesh`, and `Animation Variables` to `SV_Villager`.
7. Switch `Enable Animation` off on the mesh `SkeletalMesh`.

Hair and hat have their own meshes and still use `ABP_HAir` and `ABP_Hat`. The plugins UAFMass and UAFAnimGen are enabled in
the project, but the villagers do not use them.

### When the animation starts and ends

Mass reuses avatars. One that is not needed is hidden and goes into a pool, and its animation must stop so that it costs
nothing.

*An avatar ends its animation only after the last tick of the frame:*

```mermaid
flowchart LR
  pool["<b>In the pool</b><br/>hidden, no animation system"]
  shown["<b>Shown</b><br/>UAF component registered"]
  waiting["<b>Waiting</b><br/>UAF may have work queued in this frame:<br/>ending it now would crash the engine"]
  pool -- "Mass needs an actor: PrepareForGame" --> shown
  shown -- "villager gets far away: PrepareForPooling" --> waiting
  waiting -- "needed again in the same frame: fresh start" --> shown
  waiting -- "frame is over (OnWorldPostActorTick): component unregistered" --> pool
```

- The UAF component is registered by code, not automatically. It looks for the mesh only at that moment, and the mesh from
  the Blueprint must exist by then.
- A new villager gets a new animation system and no blend. It would otherwise start with a blend from the pose of the
  previous villager.
- If actor pooling in Mass is switched off, the avatar stays unanimated and writes an error to the log.

## Setting the distances per entity type

Open the entity asset (`/Game/Blueprint/Villagers/Mass/DA_VillagerEntityConfig`), trait **Movable Visualization**. Every entity type
has its own asset, so each can have its own values.

| Level | Shown as (`LOD Representation`) | Starts at (`Base` / `Visible LOD Distance`) | At most (`LOD Max Count`) |
|---|---|---|---|
| High | High Res Spawned Actor: avatar with UAF | 0 cm | 100 |
| Medium | Static Mesh Instance: AnimToTexture | 12000 cm | 5000 |
| Low | Static Mesh Instance: AnimToTexture | 45000 cm | 5000 |
| Off | None | 100000 cm | 0 |

- **UAF gives way to AnimToTexture at the distance of `Medium`.** To keep UAF for another level, set that level to an actor.
- Distances are measured from the camera. `Visible` is used for what is on screen, `Base` for what is not.
- If a level is full, the remaining villagers get the next level.
- `Buffer Hysteresis on Distance` (10 %) keeps a villager at the border from switching back and forth.
- `Interaction Radius` on the villager trait (300 cm) is the area around the cursor that is always avatars.
- `Last LOD With Effects` on the animation trait limits sounds and effects by level.

The example in `UE5MassTest`, `DA_BP_CharacterMousClickEntity`, uses the same three fields: actor up to 2000 cm, instances up to 4000 cm,
nothing beyond. Cropout's values are larger because its camera can be 400 m away. That project draws its instances as skinned
meshes. Cropout uses AnimToTexture instead, as requested; the other project's notes also record an unsolved crash there.

## Measurements

Play in Editor, 1280 x 720, same machine and camera. Median frame time in ms; in brackets the avatars on screen.

| Villagers | All actors (stage 2) | Stage 3, default view | Stage 3, cursor in the densest crowd |
|---|---|---|---|
| 5 | 12.9 (5) | 13.2 (0) | 13.6 (2) |
| 100 | 18.7 (100) | 13.3 (2) | 15.1 (17) |
| 300 | 33.0 (300) | 14.4 (3) | 17.3 (34) |
| 500 | 47.6 (500) | 14.8 (4) | 20.5 (71) |

With 500 villagers the GPU time fell from 20.2 to 11.4 ms and the draw calls from 4607 to 441. About 13 ms are the editor and the
level itself. The new villagers in this test were idle, not working. A packaged game was not measured.

## What was tested in stage 3

- Walking, idling, gathering, woodchopping, mining, farming and building on avatars; hats, tools and loads; switching back and forth between avatar and
  instance without frozen poses.
- Selecting a villager that was an instance, dragging it up to 100 m, dropping it on a tree, a stone and a shrub. It took the new job.
  The test used the game's own input action, but not a hand on a mouse.
- Crash test: about 17000 switches between avatar and instance, every 1 to 5 frames, stopping the game in the middle three times. Also
  with Mass actor pooling off.
- Effects start at the hand, at most about one frame late.

**Not tested:** how it sounds, a packaged build, dragging with a real mouse or touch.

## Known limits

- When an instance becomes an avatar, its clip starts again from the first frame. The other way round it continues.
- Instances switch clips without blending.
- Effects stay where they started and do not follow the hand.
- Hair and hats of avatars still use their two small animation Blueprints.
- UAF and AnimToTexture are experimental in 5.9.
- The villager counter used to start from zero again when a house was finished after loading a save. `Load Villagers` in `BP_GM`
  now sets `Villager Count` from the subsystem's `GetVillagerCount`. It compiles, but was not tested in play yet.
- `BP_Villager`, `ABP_Villager`, `ABP_VillagerAvatar` and the Behavior Trees no longer drive anything. They are kept for comparison;
  `DT_Jobs` and `BP_GM` still refer to some of them, so clear that up before deleting.

## Mistakes worth avoiding

- **Never end a UAF component while Mass is processing.** Its update may already be queued, and the editor crashes. The avatar
  waits until all ticks of the frame are done. Keep Mass actor pooling on (`mass.spawning.actorpooling`), because without it Mass
  destroys avatars in the middle of a frame; they then stay unanimated and log an error.
- **A bake can look fine and be empty.** Check that every clip has a frame range.
- **Every instance needs its custom data every frame.** Mass matches data and instances by position; one missing entry shifts all others.
- **UAF needs `Enable Animation` off** on the mesh, and it looks for the mesh only once, when the component registers.
- **Play in Editor overwrites the save game.** Back up `Saved/SaveGames/SAVE.sav` before testing.

## Doing the same for another entity type

1. Fragment, tag and trait for its data (steps 6-7).
2. Entity asset with the engine's traits and a StateTree (steps 8, 15-18).
3. Avatar actor that only copies the entity and can be pooled (steps 10, 29).
4. Visualization processors for its tag (step 11).
5. Bake its clips and meshes (steps 21-22), fill in the animation trait (step 23), set the distances.
6. Measure before and after.

The animation trait and processor are written for villagers (jobs, hats, tools, loads). Another type needs its own version of them.
