# Minkraft performance · December 28, 2026

The local Ryzen 5 5600G and RTX 3060 ran the same planet seed, rendering settings and camera path on the original engine commit `ce6a8cc` and the optimized build. Both used Clang 23 Release builds, Vulkan, a 1280 × 720 window, medium terrain quality, 64 px textures, the normal HUD and creatures. The revised build also uses the local CPU tuning described below. The reference build had the same Vulkan timestamp probes added for measurement. VSync was disabled for the benchmark and remains enabled by default for play.

## Planet results

Each column reports the median of three runs. Each run warmed up for 500 frames and then sampled 8,000 frames at the spawn position. The two view distances request 1,024 m and 4,096 m of terrain respectively. Lower is better.

| Measurement | 64 before | 64 after | 256 before | 256 after |
| --- | ---: | ---: | ---: | ---: |
| Median application frame, ms | 0.2386 | 0.1555 | 0.3437 | 0.2166 |
| 95th percentile application frame, ms | 0.3291 | 0.2162 | 0.5511 | 0.3055 |
| Median GPU interval, ms | 0.1781 | 0.0949 | 0.2818 | 0.1569 |
| Terrain vertex payload, MB | 49.33 | 24.99 | 100.53 | 55.85 |
| Build all initial tiles on one thread, ms | 200.49 | 53.86 | 294.63 | 79.90 |
| Settle a 32 m move, ms | 5.68 | 1.56 | 6.08 | 1.58 |
| Single block edit, ms | 1.139 | 0.258 | 1.231 | 0.257 |
| Burst of 64 edits, ms | 2.272 | 0.272 | 2.226 | 0.268 |

**Interpretation.** Frame measurements include CPU work and presentation pacing. GPU timestamps bracket graphics commands and can include a swapchain wait. Neither number measures monitor refresh rate. With VSync on, an already refresh-limited game can show the same FPS while consuming less frame time. At maximum distance a shorter 750-frame test was noisy, including a slower application median. The longer runs above gave consistent improvements across all three pairs.

The movement test advances 32 metres 24 times and waits for each new layout to settle. Edit timing waits for the tile to be remeshed and uploaded, with 40 single changes and 15 batches of 64. Streaming and edits are timed separately from drawing. Terrain payload counts vertex bytes for the initial layout, excluding the shared 192 KiB index buffer, allocator slack and other GPU resources. Initial streaming measurements use warm source data and exclude device and raster setup.

## Other worlds

Three shorter paired runs per mode, 750 measured frames, distance 64. These are medians of the per-run medians.

| Mode | GPU interval before → after | 32 m movement before → after | Terrain vertex data before → after |
| --- | ---: | ---: | ---: |
| Earth | 0.189 → 0.116 ms | 7.50 → 1.75 ms | 65.53 → 35.70 MB |
| Flat | 0.063 → 0.039 ms | 1.71 → 0.38 ms | 2.96 → 0.06 MB |
| Endless | 0.162 → 0.081 ms | 5.97 → 1.71 ms | 53.02 → 26.82 MB |

[Per-run results](performance.csv) include the shorter trials and the sustained measurements. Timings depend on driver, background work, window system and the terrain in view. No performance guarantee applies to arbitrary worlds, large saves or crowded servers.

## What changed

- Terrain generation evaluates four noise layers together on AVX2 builds, shares spherical calculations along each row and column, batches GDAL access and skips unused cave work at coarse distances. The scalar fallback remains available. Floating-point contraction is disabled to keep interpolation order stable.
- Columns hold eight compact intervals inline and spill to the heap for fragmented builds. Loaded terrain accepts edits directly. An in-flight worker receives an immutable snapshot, with a copy only when another edit overlaps it. Repeated changes to one tile share a remesh.
- The mesher skips buried bands and merges matching top and side rectangles. A shared 16-bit index buffer addresses four vertices per rectangle in batches of up to 16,384 faces. Sky fragments run behind opaque geometry. Actor culling, cached visibility, reusable HUD storage and a separate list of lights reduce repeated work.
- The title screen and offline pause menu wait for input between refreshes. The normal gameplay render loop stays active.
- A per-octave CPU hash cache and a GPU instance-per-face prototype were slower in local comparisons and were left out.

## Repeat the measurements

Run these commands from the project directory. Native builds are intended for the host that compiled them. For distribution, set `MINKRAFT_NATIVE=OFF` and rebuild.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DMINKRAFT_NATIVE=ON -DMINKRAFT_VULKAN_TESTS=ON
cmake --build build --parallel 4
cmake --build build --target minkraft-bench --parallel 4
ctest --test-dir build --output-on-failure
./build/minkraft-bench 0 64 '' 8000
./build/minkraft-bench 0 256 '' 8000
```

The benchmark takes a map number (0 Planet, 1 Earth, 2 Flat, 3 Endless), view distance, optional PPM path and sample count. It uses compiled defaults and loads the default pack and mods. It bypasses player saves and the network. The regular game's `--frames` mode also reports a GPU median on devices with timestamp support. Interactive play leaves timestamp queries off.

## Verification

- All seven suites passed in the native Release build with Vulkan validation, and again in a separate portable Debug build with AddressSanitizer and UndefinedBehaviorSanitizer. Leak detection was disabled.
- A separate reference comparison produced matching terrain digests for 288,000 columns and 864 patches including pole crossings, seams and fragmented edits. The automated test checks covered unit faces against direct neighbour occupancy, tile corner edits, stale job rejection, resize and a draw spanning the 16-bit index boundary.
- Four matched frame captures were compared at 1280 × 720. The mean absolute channel difference ranged from 0.00084 to 0.0413 on a 0–255 scale. Merging and rasterization change some edge pixels. The sampled images were not pixel-identical. The planet and Earth views were also checked visually.
