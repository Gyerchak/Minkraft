# Engine notes

## What the earlier project established

The OpenCode conversation dated 11 August 2026 starts with the spelling *Mikraft*. The next message corrects the name to *Minkraft*. Its 17 user turns repeatedly identify visible gaps, stretched textures and shattered cubes. After the simpler renderer worked, the focus moved to speed, configurable render distance and a single settings file.

The source baseline is [Gyerchak/Minkraft at fd5f11b](https://github.com/Gyerchak/Minkraft/tree/fd5f11b). All 23 source files in the recovered SONIC copy matched that revision. Historical [Chunk.h](https://github.com/Gyerchak/Minkraft/blob/fd5f11b/src/Chunk.h) used dense 16 × 64 × 16 chunks. Later commits added eight mining stages, configurable placement delay, underwater fog and a 64-unit view setting. The rebuilt engine keeps the classic art as a selectable pack and the 64-unit default. It uses a newly written world, renderer and client.

The original user prompts, source grids, local preview cache, screenshots, journals and saves stay out of version control. The original game binary was never run.

## Engine structure

| Source | Responsibility |
| --- | --- |
| [world.cpp](../src/world.cpp) | Spherical directions, wrap keys, noise, climate, tree placement, vertical intervals, caves, saves, seasons and LOD selection |
| [earth.cpp](../src/earth/earth.cpp) | Read-only windowed COP30 and GEBCO access with bilinear interpolation |
| [mesh.cpp](../src/mesh.cpp) | Background jobs, boundary halos, visible bands, merged top faces, remeshing and frustum culling |
| [gpu.cpp](../src/gpu/gpu.cpp) | Two frames in flight, swapchain, depth buffers, suballocated mapped vertex pages, per-frame lights and deferred reclamation |
| [land.frag](../shaders/land.frag) | Independent texture layers, distance fog, snow, point lights and target cracks |
| [movement.cpp](../src/physics/movement.cpp) | Substepped body collision, movement and grid ray traversal |
| [game.hpp](../src/game.hpp) | Simulation, picking, inventory, saves and multiplayer integration |
| [server.cpp](../src/net/server.cpp) | LAN peers, persistent coordinate edits, voice relay and rule files |

A 32 × 32 near tile spanning 10,301 legal Y values would require 10,548,224 cells as a dense array. The engine instead stores intervals of solid material and water. A mined gap splits an interval. Air outside intervals costs no voxel storage. Only the exposed parts beside neighbouring intervals produce side geometry. The original row mesher produced 32 top quads for a flat tile with solid neighbours. The current mesher combines those rows into one rectangle. See [the performance report](PERFORMANCE.md).

Terrain workers prioritise nearby tiles and hand bounded batches to the render thread. A job carries an edit snapshot. A generation counter rejects stale mesh uploads when a block changes before its predecessor finishes. Distant regions use coarser steps and simplified tree crowns. Coordinates are kept in double precision until camera-relative offsets reach Vulkan. Texture layers repeat once per metre across merged faces. Every layer gets a separate mip chain. Mining cracks are sampled within the surface shader so a second coplanar polygon cannot flicker against the block.

The game currently retains edits in RAM and remeshes affected near tiles, including neighbours sharing a boundary. A distant view can omit edits and fine vegetation until the corresponding full-detail tiles stream in. The light model has no propagated skylight or shadow maps. High elevations, steep slopes and the switch between LOD levels can expose visible steps.

## Local verification · 28 December 2026

Seven tests passed in Release with Vulkan validation enabled and in a separate AddressSanitizer and UndefinedBehaviorSanitizer build. Leak detection was disabled in the latter. The tests cover world generation and wraps, edit persistence, settings, creatures, movement, real data, mesh winding, texture arrays, multiplayer and gameplay. The optional gameplay test opens a window, mines grass, places a torch, flies over 500 m, returns, changes view distance and resizes the window.

Two game clients connected to the bundled village plugin on loopback. A separate network test verified custom faces, protected edits, substitutions, journal restart, range attenuation and global voice. SDL dummy capture sent a valid 20 ms Opus frame. Physical microphones, speaker quality, remote network conditions and multiplayer load at the maximum player count remain untested.

The Earth tests sampled Warsaw at 114.657 m, the Everest test point at 8,720.44 m and the Pacific test point at −3,019.5 m before applying game limits. These are interpolated raster samples. The test also checks the antimeridian and polar fallback. See [data attribution](../src/earth/DATA.md).

### Original rendering sample at ce6a8cc

The following measurements used an RTX 3060, a 1280 × 720 window, VSync on, medium quality, 64 px tiles and a 1,024 m view request. Each mode ran for 360 frames after the initial tile set was resident. The camera was stationary. The ready interval starts after device and world setup and excludes opening the source grids.

| Mode | Resident tiles | Ready | Median frame interval | 95th percentile |
| --- | ---: | ---: | ---: | ---: |
| Planet | 202 | 221 ms | 4.16 ms | 4.88 ms |
| Earth | 202 | 148 ms | 4.17 ms | 4.88 ms |
| Flat | 202 | 108 ms | 4.16 ms | 4.88 ms |
| Endless | 202 | 110 ms | 4.16 ms | 5.08 ms |

These timings include presentation pacing. They establish a local baseline for this build. The old session's performance estimates were not used as a comparison. Longer traversal, rapid edits, crowded servers and terrain cold starts require separate profiling.

## Next engineering priorities

1. Move creature simulation and inventory to the server and reconcile rejected edits.
2. Stream distant player builds, test rapid LOD changes on steep terrain and profile larger journals.
3. Add occlusion to light propagation and improve climate-specific vegetation.
4. Introduce georeferenced inland water and land cover if suitable sources are available.
