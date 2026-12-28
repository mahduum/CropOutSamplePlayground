# Work slots, waiting lines and access points (2026-12-28)

Code: `Mass/CropoutWorkAccess.h/.cpp`, `Mass/CropoutAccessPointComponent.h`. StateTree: `ST_VillagerMass`.

## Which target

`Cropout Find Nearest Target` chooses in this order:

1. what the player ordered, on every trip, even if the villager has to wait there
2. the nearest target where nobody waits and a work slot is free
3. the target with the shortest line, the nearest of these

**How long an order lasts.** Until the target is used up or finished, or the player gives another order. Then the villager goes on
with 2 and 3, for the same job; with nothing left it becomes idle. This is how the original Behavior Trees worked
(`BTT_FindNearestOfClass` kept a target that was still valid). A crop is finished for this purpose when it has to grow. If the
target cannot be reached for the moment, the villager takes another one for that trip and keeps the order. Orders are not in the
save game, as before the conversion: after loading, villagers have their job and choose by themselves.

**Project Settings > Game > Cropout Mass > Work Access > Leave Busy Target After First Trip** (off by default). On: from the second
trip a villager whose own target is busy takes a free one or the shortest line instead, and comes back when its own is free.

Villagers still on their way to a line count as waiting, otherwise a whole group would choose the same tree. A target that is full
but has no line yet is a line of 0, not a free target. A villager that already waits stays there, also if another target becomes
free. The nearest 128 targets per tag are looked at (`Max Candidates` of the task).

## What happens

1. A villager chooses a target and asks for a **work slot** (`TakeSlot`). A slot is a circle as wide as a villager (Place Spacing).
   It must fit between the taken ones in the **first row** around the target. The search starts on the villager's side.
2. If it fits, the villager walks there. It has to reach the slot itself (30 cm), is turned to the slot's facing, and works.
3. If not, or if others are already waiting, it goes to the end of the **waiting line** and gets a spot when it is near
   (Wait Line Join Distance): first come, first served.
4. The first spot is in the second row, nearest to where that villager came from. Each next spot continues the line from the
   target through the one before, a little to the left or right. Where there is no room or no ground, the line bends by 20, 40 ...
   up to 120 degrees and goes on in the new direction.
5. A slot is free again when its villager has walked one circle away. The first in line gets it. The next one moves up when the
   one ahead is half a circle away from the center of its spot, plus a random delay. So a gap travels back through the line.
6. If the target is used up, finished or has to grow, the line is sent away and everybody chooses again.

A new order to the same target keeps the spot in the line. Any other order gives it back.

## Who does it

| Part | Job |
|---|---|
| `UCropoutWorkAccessSubsystem` | gives out slots and spots |
| `Cropout Take Work Slot` (task, state Walk) | asks for the slot |
| `Cropout Must Wait In Line` (condition) | sends the tree from Walk to Wait In Line |
| `Cropout Wait In Line` (task) | walks to the end, stands, goes back to Walk when a slot was given |
| `UCropoutWaitLineProcessor` | moves the lines on. Visits only targets with `FCropoutWaitLineTag` |
| `UCropoutHoldPlaceProcessor` | keeps who works or waits on its place (the engine lets standing agents step aside) |

Both a processor and a state, because they answer different questions: the state is what one villager does, the processor sees
the whole line and knows whose turn it is.

## Access points set by a designer

Add the component **Cropout Access Point** to the Blueprint of a tree, building and so on. Move it to where a villager stands and
turn it: the arrow is where the villager looks. That rotation is used exactly, it is not turned to the target.

- One point is enough to switch dynamic slots off for this object. The number of points is the number of workers.
- Attach it to the root component, or to a component below it. Points of parent Blueprints count too. Points attached to a component
  that a *parent* Blueprint added are placed relative to the root.
- It must be on ground that villagers can reach, at most half a circle beside it. Otherwise it is skipped.
- Buildings: the points are used while it is built.
- `Cropout.DrawWorkAccess 1` in the console draws slots (green taken, blue free, yellow leaving) and lines (orange).

## Unity's DynamicBuffer in Mass

Mass has no buffer type. A fragment may hold an array instead:

```cpp
USTRUCT()
struct FCropoutWorkSlotsFragment : public FMassFragment
{
	GENERATED_BODY()
	TArray<FCropoutWorkSlot, TInlineAllocator<4>> Slots;
};

template<> struct TMassFragmentTraits<FCropoutWorkSlotsFragment> final
{
	enum { AuthorAcceptsItsNotTriviallyCopyable = true };
};
```

| Unity | here |
|---|---|
| `IBufferElementData` | `FCropoutWorkSlot`, a plain struct |
| `[InternalBufferCapacity(4)]` | `TInlineAllocator<4>`: four elements in the chunk, more on the heap |
| `DynamicBuffer<T>` | the array in the fragment |

Mass expects fragments that can be copied byte by byte and refuses others unless the traits say it is on purpose. It is safe for
such an array: Mass moves entities bytewise and never keeps the old copy, the array has no pointer to itself, and the destructor
runs when the entity is destroyed. The engine does the same in `FMassNavMeshCachedPathFragment`. Not safe: types that point into
themselves.

Difference: Unity also moves the elements back into the chunk with `TrimExcess`; here that is `Shrink`, and we do not call it.

## Unity's baking in Unreal

There is no separate baking step with files of its own. The same work happens at three moments:

| Unity | Unreal Mass | in Cropout |
|---|---|---|
| Authoring component on a prefab | component or data asset | `UCropoutAccessPointComponent`, `UCropoutInteractableType` |
| `Baker<T>.Bake` | `UMassEntityTraitBase::BuildTemplate`, once per config when the game starts | `UCropoutVillagerTrait` (villagers) |
| same, for interactables | own code, because they do not come from an entity config | `FindAccessPoints`: reads the component templates of the class, once per class, without spawning the actor |
| `BlobAssetReference`, `ISharedComponentData` | const shared fragment | `FCropoutAccessPointsFragment`: the points, relative to the object |
| prefab entity, `Instantiate` | entity template / archetype, `CreateEntity` | `CreateInteractable`; `InitializeSlots` writes the world coordinates into the entity's slot buffer, for good |

The main difference: Unity bakes in the editor and stores the result. Mass builds templates when the world starts. A changed
Blueprint therefore needs no bake, but the work is done at every start (here: a few components per type).

`FCropoutAccessPointsFragment` is part of the archetype. "Authored or dynamic" is a question to the archetype, not a flag.

## The town center

It is still an actor. `UCropoutWorkAccessSubsystem` makes one entity for it (`FCropoutActorSiteTag`) that only holds slots and line.
When the town center becomes an entity, this can go.

## Note for later: path fragments like in UE5MassTest

**Not needed now.** The NavMesh plugin of UE 5.9 (`MassNavMeshNavigation`) already works that way:

| | UE5MassTest | UE 5.9 plugin, used here |
|---|---|---|
| next points of the path, in the chunk | `FMassNavigationShortPathFragment` (3), `FMassNavigationCachedPathLaneFragment` (5) | `FMassNavMeshShortPathFragment` (8) |
| whole path | in `MassNavigationDataStorageSubsystem`, the entity has a handle | `FMassNavMeshCachedPathFragment`: shared pointers to path and corridor, per entity |
| next piece | own processor | `UCropoutPathContinueProcessor` (ours; the engine does it in a StateTree task) |

A shared storage would pay off if many villagers walked the *same* path. Today each has its own. Look at it again if the
5,000 to 10,000 benchmark shows path memory or cache misses on the path pointers.

One trap of the plugin: a path counts as done as soon as the villager has crossed the line through its end, however far to the
side. `Cropout Walk` therefore checks the distance to a work slot itself and walks the rest.

## Settings (Project Settings > Cropout Mass > Work Access)

Place Spacing 80 cm, Wait Line Join Distance 250 cm, Wait Line Side Variance 16 cm, Wait Line Start Delay 0.15 to 0.8 s,
Wait Line Speed Scale 0.7. How far the first row is from the target: Approach of the Walk **and** the Wait In Line state (keep them the same).

## Measured (PIE, one run each)

| | |
|---|---|
| 42 villagers at one tree | 7 slots, line of 33, nobody overtaken; tree used up, line gone, they went on to the next tree |
| Distance to the own slot while working | at most 41 cm (135 cm before the check in Walk and the hold-place processor) |
| Rotation 1 s after the work began | within 9 degrees of the slot, dynamic and authored |
| Bridge of 5 pieces, 14 builders from both shores | built in 47 s, up to 7 slots, line of up to 11, nobody worked from the far side |
| Tree with 2 access points, turned by 90 degrees | right places and rotations, never more than 2 workers, line of 8 |
| 63 villagers without orders, 24 s | six runs: food +91 to +121 and longest stand 9 s in five, food -18 and 24 s in one (cause unknown). Always the nearest target: food -28, one run |
| ordered group of 10-12, one tree, 32 s | setting off: 0 at other trees while theirs stands; on: 9 |
| 34 woodcutters, two trees | both full, lines of 9 and 9 at the longest |
| 15 orders at random to groups of 26 villagers | one place per villager at most, nobody stuck |

## Known limits

- Where no line fits at all, villagers wait where they are and try again every half second.
- A line may cross the way of others. They walk around or through it (avoidance), the line does not make room.
