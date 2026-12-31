# ZoneGraph Regions

Roads that players build during play, together with those that designers placed in the level. The plugin extends the engine's ZoneGraph plugin, which can only build its graph in the editor. Unreal Engine 5.9.

| Plugin | Depends on | Use it for |
|---|---|---|
| `ZoneGraphRegions` | ZoneGraph | the road network, rebuilding by region, lane lookups |
| `ZoneGraphRegionsMass` | the above, MassAI, MassCrowd, StateTree | Mass agents that walk on these roads |

## How it works

1. The game edits a network of roads and junctions (`FZoneRoadNetwork`). This is the only truth, and the only thing to save.
2. At the start of a frame all edits since the last build go to a worker thread. It tessellates only roads that changed and rebuilds only the regions they touch.
3. The finished regions are published together at the start of a later frame, before anything reads the graph. Each region is an ordinary `AZoneGraphData`, so every query of the engine works on it.

A road belongs to the region in which its centre lies and is never cut. Lanes cannot be linked from one `AZoneGraphData` to another, so each region ends in **portals**: copies of the first or last metre of the lanes that go on in the next region.

## Setup

1. Enable the plugin.
2. In *Project Settings > Plugins > Zone Graph*, define the lane profiles and tags. Reserve one tag for portals and one for closed lanes; no lane profile may have them.
3. In *Zone Graph Regions*, choose these two tags and the region size.
4. Add the portal tag (and usually the closed tag) to the **Not Tags** of every filter that *searches* for lanes. Do not exclude the portal tag where an agent chooses its *next* lane, or it cannot leave its region. Closed lanes are the opposite: exclude them where agents choose.

Settings of the Zone Graph plugin also apply here: snap distance and angle, routing rules, tessellation, the lane connection mask.

## Roads of the level

Designers place Zone Shapes as usual. When play begins (in PIE, in a packaged game, or when a level is streamed in), every shape becomes an ordinary road or junction of the network, as if a player had placed it. Players can connect to it, split it and remove it.

- Zone Shapes only exist in the editor. *Build ZoneGraph* therefore also writes an `AZoneRoadLevelData` actor into each level; save the level with it. PIE updates it by itself. The graph from the editor (`AZoneGraphData`) is taken out when the roads are published.
- An unfinished crossing keeps its openings. An opening without a road has no lanes, so that agents do not walk into it (*Lanes To Unused Openings* changes that). When a road is removed, its opening is free again.
- `IsLevelRoad` tells the two kinds apart, for example to protect a road from players.
- **The plugin has no meshes.** Make a Blueprint actor with the mesh and a Zone Shape component: `GetRoadActor` and `FindRoadsOfActor` lead from road to actor and back. If `FindRoadsOfActor` is empty, the road was removed and the game should hide the mesh, also after loading.
- Roads stay when their level is streamed out. A level gives its roads to a game once, when it is loaded for the first time. After that only the players change them.
- *Use Level Roads* in the settings turns all this off.

## Building roads

All functions are on `UZoneGraphRegionSubsystem`, for C++ and Blueprints.

```cpp
UZoneGraphRegionSubsystem* Roads = GetWorld()->GetSubsystem<UZoneGraphRegionSubsystem>();

const FZoneRoadId Main = Roads->CreateRoad(Profile, FZoneRoadNetwork::MakeSmoothPoints({A, B, C}), Tags);

// A road that connects itself at both ends: to openings, loose ends, junctions, or the middle of another road
bool bStart, bEnd;
const FZoneRoadId Side = Roads->CreateConnectedRoad(Profile, SidePoints, Tags, FZoneRoadConnectOptions(), bStart, bEnd);

```

`CreateConnectedRoad` picks the best connections and makes a junction with every road it crosses. To let a player choose, use the tool below.

- Road ends that nearly meet join by themselves, if their profiles fit and the angle is small.
- Lanes that meet exactly are linked too, so a road can go on in only some lanes of a wider one. No junction is needed for that, and several roads can share a wide end.
- Everything else needs a junction. `CreateConnectedRoad` and the tool only make one if the roads meet at nearly a right angle (*Max Skew*, 30 degrees off at most).
- Junctions follow the ends of their roads.
- A road that cannot be built changes nothing. `EZoneRoadProblem` says why: too short, an angle or turn that is too sharp (*Lane Connection Angle* in the Zone Graph settings), through a junction, lanes that do not fit, or it would lie on another road or on itself.
- `AddLane` and `RemoveLane` make a part of a road wider or narrower, see below.
- `SplitRoad` and `CreateJunction` do the same by hand.
- `SetLaneClosed` closes a lane without changing the road. For other tags use `GetMutableNetwork().SetLaneTags`.
- `Flush` builds and publishes at once, for example behind a loading screen. Never call it while Mass processors run.
- Save `GetNetworkCopy()` and load it with `SetNetwork`. **Saving is always explicit:** the plugin never saves by itself. Without a save that the game makes and loads, a level starts fresh every time, as the designer made it.

## Letting players build

`UZoneRoadTool` is everything a player does with roads, without input, interface or visuals. It works on all roads alike, whoever made them.

```cpp
UZoneRoadTool* Tool = NewObject<UZoneRoadTool>(PlayerController);
Tool->Profile = Profile;

Tool->Refresh(Cursor);        // every frame, then show Tool->Start, Tool->End and Tool->Plan.Preview
Tool->PlaceStartOrBuild();    // click
Tool->AddBend();
Tool->SelectNext();           // another way to connect the end at the cursor
Tool->SelectNextStart();
Tool->SetMode(EZoneRoadToolMode::Remove);
Tool->BeginRemoval();         // mouse button down ...
Tool->EndRemoval();           // ... and up: the whole road, or the part the cursor went along
```

- **Lanes:** with `bPlayerChoosesLanes` the player chooses the lanes of new roads (`FZoneRoadLaneSelection`): a column for each lane, with both directions.
  - It starts with one free column. Once a lane is chosen, there is a free column on both sides. Free columns next to each other become one. Free columns are not built.
  - Without a lane nothing can be built. `Tool->Profile` then only says how wide lanes are and which tags they have.
  - Without the option every road has the lanes of `Tool->Profile`.
- **Going on where a road ends:** always lane for lane. The new road always has as many lanes as the player chose. With as many as the other road or fewer there is no junction: the new road goes on in as many neighbouring lanes as it has itself, those nearest to the cursor that are free, and takes over their width, direction and tags. With two lanes at the end of a road with four, the cursor chooses between 1-2, 2-3 and 3-4.
  - With more lanes, a piece as long as *Lane Taper* widens the road. All lanes of the other road go on straight, and lanes with the same direction are doubled towards the edge. Directions that were chosen in an order that does not fit follow the other road: two forward and one back always give two and one, on the side of the road where that road has them.
  - A direction that the other road does not have cannot be connected, so those lanes get the direction it has.
  - If the start took over lanes, the end only fits lanes that match them.
  - Lanes that another road goes on in cannot be removed.
- **Options:** each end lists every way to connect it: continue a road or some of its lanes, use a free opening, a new junction at the end or in the middle of a road, join a junction, or stay loose. If the road is drawn alongside another one and partly on it, the first option is to add a lane to that road (if the player chooses lanes: only with a single lane). The best possible one is selected until the player selects another, which then stays while the cursor moves. Options that do not work are listed with their problem.
- **Plan:** `FZoneRoadPlanner` makes the edit on a copy of the roads nearby and builds its lanes for the preview. Applying the plan copies the result back as one edit, so the game gets exactly what was shown. If the roads changed in the meantime the plan is refused.
- **Width:** roads may not overlap by more than *Overlap Tolerance*. Roads with *Clear Height* between them do not touch. With *Connect Crossings* off, a road may pass over others.
- **Adding a lane:** the road gets one more lane along the drawing, on the side where it was drawn. The lanes it has stay where they are, and agents stay on them.
  - There is no limit: a road can get wider than any lane profile of the project. Players do not change the profiles; the network stores the lanes of widened roads itself, and saves them.
  - The new lane is a copy of the outermost one on that side for the same traffic as the drawn road. Beside a pavement, a street lane goes between the pavement and the street.
  - Where the lane begins and ends in the middle of a road, the road is split and a junction as long as *Lane Taper* joins the wide and the narrow part. If too little would be left, the lane goes on to the end of the road.
  - Junctions follow, also crossings of a designer, and other roads there end a little further back. An opening that got wider this way is no longer an opening: it goes with its road. A new road can still join the crossing.
  - Roads of a widened profile go on into others with exactly the same lanes. Routing rules of the Zone Graph settings still go by the designer's profile.
  - Turn it off with *Add Lanes*.
- **Removing a lane:** when removing, `SelectNext` (or `RemovalTarget`) switches between the road and only the lane under the cursor, along the whole road or the marked part. This works for every lane, also those of a designer.
  - Lanes between it and the nearer edge of the road move in, the others stay. The game can use the free space beside the road.
  - Where both sides of a widening piece have the same lanes again, the piece goes and the roads become one.
  - It is refused if it is the only lane, or if traffic of another lane would run into a dead end. So a two-way road can become one-way between two crossings, but not in its middle.
- **Removing:** leftovers shorter than *Min Piece Length* go too, and junctions made during play that have fewer than two roads left. Crossings of a designer stay, with free openings.

## Example

The module `ZoneGraphRegionsDemo` is a small game around the tool: Enhanced Input, a list of the options on screen, buttons for the lanes, and flat strips for the lanes. The buttons are a widget of their own, `ZoneRoadLaneSelector`: make a Blueprint of it for other colors and sizes, or place it in your own interface and give it the tool. Nothing depends on it, so it can be taken out of the plugin. To use it, make Blueprints of `ZoneRoadDemoPlayerController` (input assets, lane profile) and `ZoneRoadDemoGameMode`. In the Cropout project this is `/Game/ZoneRoads/L_ZoneRoads`.

| Input | |
|---|---|
| Arrows at the bottom | lanes of new roads: click to choose a direction, again to free it |
| Click | start, then build |
| Shift + click | bend |
| Right click, Q | next option at the end, at the start; when removing, right click switches between road and lane |
| Backspace, Esc | cancel (in the editor Esc stops play) |
| X | build or remove; when removing, click for the whole length and drag for a part |
| W A S D, wheel | camera |

## Keeping a lane

A `FZoneGraphLaneHandle` is only valid until its region is published again. To keep a lane:

- store its `FZoneLaneKey` (`GetLaneKey`) and ask for the handle when you need it (`FindLane`), or
- listen to `OnPublished` and translate the handle there with `FindLane` of the event, which also tells whether the lane changed or is gone.

Put a crossing and the roads that lead to it in one region with `GetMutableNetwork().SetRegionAnchor` if agents wait there: the wait areas of MassCrowd do not reach over borders.

## Limits

- Only in game worlds.
- `CreateRoad` checks nothing: it neither connects a road nor looks for overlaps. `CreateConnectedRoad`, the tool and the planner do.
- The engine leaves out some links where many lanes meet, also at junctions of roads that were not widened. An added lane may then have nothing that leads into it. Every lane has a way on.
- The mesh of a designer's road does not get wider by itself.
- When a side road is removed, the road it joined stays split, with a junction that only leads straight on.
- The lanes of a scaled Zone Shape keep the width of the profile.
- **A save game holds the current state:** all roads as they were when saved, those of the level and those of the player. Loading brings back exactly these. What a designer changes in a level later is only seen in a new game, or if that game had never loaded the level. This covers roads only: meshes and other actors come from the level itself.
- Roads of a level that is streamed in are not checked against roads the player built there. They can overlap.
- A level is recognised by its name and place (in steps of 10 cm). If it is renamed or moved, or two copies lie at one place, a saved game takes it for another level.
- *Build ZoneGraph* in the editor during play empties the running graph. Do not use it then.
- Lanes cannot be closed for only one kind of agent; use separate tags for that.

## Planned

Decided on 2026-12-30, not built yet:

1. **Replication: needed, postponed.** Roads must be replicated eventually. Until then every machine has to make the same edits. What helps later: the server can own the network and send changed roads (`FZoneRoad` is plain data and small), clients build the lanes themselves, and `FZoneLaneKey` is the same everywhere while handles are not. Road ids must come from the server.
2. **An edit resets what targets it: wanted, not crucial now.** Whatever is edited (a place or an object, not only a road) should reset everything that had it as a target. Today only agents on lanes that changed are handled, and an agent waiting at a crossing loses its reserved place when that region is rebuilt. Later, depending on the navigation system that is chosen, all path fragments that cross an edited place could be found again or reset.
3. **No road in reach: fine for now.** An agent stands still until there is a road within *Return Radius*.

## Tests

`Automation RunTests ZoneGraphRegions`. `PartialEqualsFull` makes random edits and compares each partial build with a full one, lane by lane. `Editor.SameAsEditor` compares the lanes the game makes from a level with those the editor makes; add `-ZoneRoadTestMaps=/Game/A+/Game/B` to the command line for your own maps. `Editor.Play` starts PIE on an unfinished level and completes it. `Demo` plays the example with real keys and leaves pictures in `Saved/ZoneRoadDemo`; it needs `-ZoneRoadDemoMap=/Game/ZoneRoads/L_ZoneRoads` and rendering.
