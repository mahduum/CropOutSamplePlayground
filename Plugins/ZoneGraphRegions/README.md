# ZoneGraph Regions

Roads that players build during play. The plugin extends the engine's ZoneGraph plugin, which can only build its graph in the editor. Unreal Engine 5.9.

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

## Building roads

All functions are on `UZoneGraphRegionSubsystem`, for C++ and Blueprints.

```cpp
UZoneGraphRegionSubsystem* Roads = GetWorld()->GetSubsystem<UZoneGraphRegionSubsystem>();

const FZoneRoadId Main = Roads->CreateRoad(Profile, FZoneRoadNetwork::MakeSmoothPoints({A, B, C}), Tags);

// A side road that starts in the middle of the main road
FZoneRoadId Hit; int32 Segment; float Time; FVector Nearest;
if (Roads->FindNearestRoad(D, 500.0, Hit, Segment, Time, Nearest))
{
	const FZoneRoadId Second = Roads->SplitRoad(Hit, Segment, Time, Setback);
	const FZoneRoadId Side = Roads->CreateRoad(Profile, SidePoints, Tags);
	Roads->CreateJunction({{Hit, EZoneRoadEnd::End}, {Second, EZoneRoadEnd::Start}, {Side, EZoneRoadEnd::Start}}, Tags, EZoneShapePolygonRoutingType::Bezier);
}
```

- Road ends that nearly meet join by themselves, if their profiles fit and the angle is small. Everything else needs a junction.
- Junctions follow the ends of their roads.
- `SetLaneClosed` closes a lane without changing the road. For other tags use `GetMutableNetwork().SetLaneTags`.
- `Flush` builds and publishes at once, for example behind a loading screen. Never call it while Mass processors run.
- Save `GetNetworkCopy()` and load it with `SetNetwork`.

## Keeping a lane

A `FZoneGraphLaneHandle` is only valid until its region is published again. To keep a lane:

- store its `FZoneLaneKey` (`GetLaneKey`) and ask for the handle when you need it (`FindLane`), or
- listen to `OnPublished` and translate the handle there with `FindLane` of the event, which also tells whether the lane changed or is gone.

Put a crossing and the roads that lead to it in one region with `GetMutableNetwork().SetRegionAnchor` if agents wait there: the wait areas of MassCrowd do not reach over borders.

## Limits

- Only in game worlds. Roads made with Zone Shapes in the editor stay a graph of their own and are not joined to these.
- Nothing is replicated. Every machine has to make the same edits.
- *Build ZoneGraph* in the editor during play empties the running graph. Do not use it then.
- Lanes cannot be closed for only one kind of agent; use separate tags for that.

## Tests

`Automation RunTests ZoneGraphRegions`. The most important one, `PartialEqualsFull`, makes random edits and compares each partial build with a full one, lane by lane.
