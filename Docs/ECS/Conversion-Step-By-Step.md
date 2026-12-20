# How Cropout's villagers were converted to Mass, step by step

Branch `cropout-ecs`, Unreal Engine 5.9. This document tells what was done, in which order and why, so that the same can be
repeated for another project or entity type. The design itself is in `Cropout-ECS-Plan.md`. To read the code, start with the
comment at the top of `Source/CropoutSampleProject/Mass/CropoutMassTypes.h`.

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

27. Set the distances per level in `DA_VillagerEntityConfig` (next section), following the entity assets of `UE5MassTest`.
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
