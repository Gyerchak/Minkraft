# Life

Call `step` on the simulation thread with elapsed seconds and the local player's feet. Simulation steps are capped at 100 ms. The terrain callback returns the top occupied block Y at integer X and Z. Negative heights exclude water and unloaded columns. The population limit is two of each animal species, one zombie and one skeleton. Peaceful mode removes hostiles and clears pending damage.

Pass `mesh` the absolute camera position and the visible remote players. The returned triangle list is camera-relative. Bind it as terrain at zero offset. Yaw is in radians, with zero looking toward negative Z and positive rotation toward positive X. Peer RGB sets shirt color and selects a skin, hair and footwear palette in `styles`. Peers are visual only. Creature simulation is local.

Call `hit` with a normalized ray and cap reach at the first terrain obstruction. Hit testing uses the visible limb boxes. Each creature takes three hits. Read `damage()` once per update to consume accumulated melee damage.

## Standalone check

Run from the box root with GLM headers available.

```sh
cd Projekt/Minkraft/src/life
mkdir -p "$ACODE_BOX_SCRATCH/build-life"
export TMPDIR="$ACODE_BOX_SCRATCH/build-life"
g++ -std=c++23 -I.. -DMK_LIFE_SELFTEST life.cpp selftest.cpp -o "$TMPDIR/life-test"
"$TMPDIR/life-test"
```

## Peer faces

Set `Actor::face` to 64 lowercase hexadecimal digits. Each character paints one pixel. Read an 8×8 portrait from left to right as seen by someone looking at the actor, starting with the top row. Omit spaces and line breaks. The top left pixel also sets the hair color. Column five on the bottom row sets the skin color for the sides of the head and arms. An empty or malformed string keeps the default face.

| Digit | RGB | Digit | RGB |
|---|---|---|---|
| 0 | #ffefd7 | 8 | #a06448 |
| 1 | #552825 | 9 | #e4a13b |
| 2 | #ae5028 | a | #784128 |
| 3 | #f1ad78 | b | #602630 |
| 4 | #126568 | c | #f3da99 |
| 5 | #c16d4b | d | #42934b |
| 6 | #832f3f | e | #3381ce |
| 7 | #201e2a | f | #423e47 |

Amber has copper hair and teal eyes.

```ini
face=1111111112222221123333213333333330433403333553333336633333333333
```

Reed has black hair and gold eyes.

```ini
face=7777777777888877788888878888888880988908888aa88888bbbb8888888888
```

## Terrain clearance

Return `-2000` for a tree trunk or blocked column. Each species checks a circle around its feet sized for the head and body as it turns.
