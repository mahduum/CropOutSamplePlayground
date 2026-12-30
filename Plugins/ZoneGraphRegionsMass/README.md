# ZoneGraph Regions for Mass

Lets Mass agents use the roads of the *ZoneGraph Regions* plugin. Enable it; agents need no new trait.

- **Borders.** `UZoneGraphRegionPortalProcessor` puts an agent that enters a portal on the real lane in the same frame.
- **Rebuilds.** `UZoneGraphRegionMassSubsystem` updates every lane handle that the fragments of the engine and the properties of StateTree tasks hold. Agents on unchanged lanes do not notice anything.
- **Changed and demolished roads.** An agent stays on its lane if it is still beside it. Otherwise it goes to the nearest lane that its navigation trait allows, preferring the same kind and direction. It looks within the query radius of the trait first, then within *Project Settings > Plugins > Zone Graph Regions Mass > Return Radius*. The path it was on ends: the task succeeds if the agent was only walking along, and fails if it had a certain place to go to.
- **No road in reach.** The agent stands still and looks again whenever roads change. Until then the engine's lane tasks fail; give the StateTree a delay on that transition, or it will try again every frame and write an error each time.

Set the lane filter of the navigation trait. Without it an agent may end up on any lane, as when it is spawned.

## Your own code

Properties of type `FMassZoneGraphTargetLocation` or `FZoneGraphLaneHandle` directly in the instance data of a StateTree task are updated. Lane handles in your own fragments, arrays or nested structs are not: translate them in `UZoneGraphRegionSubsystem::OnPublished`.

## Limits

See *Planned* in the README of ZoneGraph Regions for what is decided about these.

- A wait slot of MassCrowd is given up when its region is rebuilt; the agent goes on standing there, but another may be sent to the same place.
- Lane handles that Mass replication sends to clients are not updated.
