# Scaling and performance in 0.2.0

## Choose a profile

| Launch option | Terrain radius requested | Near detail setting | Inactive tile cache |
| --- | ---: | ---: | ---: |
| Default | 1,024 m | 1 | 64 MiB |
| `--config profiles/high.conf` | 4,096 m | 3 | 128 MiB |
| `--config profiles/ultra.conf` | 16,384 m | 5 | 512 MiB |

A distance unit is 16 metres. The new upper limit is 1,024 units. The closest terrain keeps 1 m gameplay blocks. Distant regions use progressively larger cells. The farthest streamed terrain may be hidden by curvature, occlusion or fog. The renderer uses reversed depth with a floating-point depth buffer for precision at long range.

Run these from the extracted game or project directory.

```sh
./Play.sh --list-gpus
./Play.sh --world planet --config profiles/high.conf
./Play.sh --world planet --config profiles/ultra.conf --no-vsync
./Play.sh --world planet --gpu 0 --terrain-gpu 1
```

**One card.** The default picks a present-capable Vulkan 1.3 adapter, preferring discrete devices and then local memory and hardware limits. Use `--gpu INDEX` to override selection. The list includes mappable memory, FP64 support and a memory budget when available. GPUs with limited CPU-visible VRAM use staged copies into device-local terrain buffers. Empty allocation pages are reclaimed after their fences complete.

**Two cards.** Use `--dual` or the Ultra profile to try a second discrete FP64 adapter. The renderer keeps ownership of the display. A separate Vulkan device and compute queue generate distant Planet and Endless heights and biome IDs in batches of up to 18,496 samples. Results cross through host memory. CPU workers retain near terrain, edits, physics, Earth raster I/O and meshing. This does not pool VRAM or distribute the rendering of a single frame between cards. Automatic selection falls back to CPU terrain if a second compatible GPU cannot be opened. An explicitly requested unavailable device returns an error. Forcing both workloads onto the same card can slow loading.

**Tuning.** Set `terrainGpu` to −1 for CPU terrain, −2 for automatic dual-card selection or a nonnegative device index. `--workers 0` automatically chooses 1–24 background workers. Manual values of 1–64 override it. Leave capacity for rendering and audio. `--cache-mib` sets the retired tile payload budget from 0 to 4,096 MiB. Zero disables reuse. This limit excludes active terrain, allocator overhead, shader resources and the swapchain. `--uploads` caps finished uploads per frame at 1–128. Higher limits can shorten initial loading and increase frame-time spikes. These settings preserve save identity.

The renderer batches large groups of indexed terrain draws on adapters supporting multi-draw indirect and first-instance indexing. Set `MINKRAFT_INDIRECT=0` to force direct draws or `MINKRAFT_INDIRECT=1` to try batching for every eligible group. `MINKRAFT_STAGE_TERRAIN=1` exercises the staged path for diagnostics. The game reports upload mode at startup. A frame-limited run reports cache hits, compute tiles and indirect calls.

## Measurements

Reference **e7fd1cd** and the 0.2 development build ran on a Ryzen 5 5600G and RTX 3060. Both used native Release flags, the same 1,280 × 720 window, seed 35067, default detail and distance, 64 px tiles and VSync off. Three interleaved pairs per map used 500 warmup frames and 2,500 measured frames. Both harnesses moved 24 times by 32 m then retraced the route. Each step waited for the layout to settle and was timed separately from drawing. Terrain build time is for one thread building the 202 initial tiles. Results are medians of session medians in milliseconds. [All 24 runs](scaling.csv) include frame percentiles and edit times.

| Map | Build before → after | Return step before → after | GPU before → after |
| --- | ---: | ---: | ---: |
| Planet | 53.98 → 43.07 | 1.850 → 0.054 | 0.0945 → 0.0936 |
| Earth | 45.62 → 39.46 | 2.828 → 0.052 | 0.1050 → 0.0934 |
| Flat | 8.24 → 4.86 | 0.578 → 0.051 | 0.0395 → 0.0395 |
| Endless | 58.92 → 40.65 | 2.134 → 0.051 | 0.0809 → 0.0812 |

The largest gains were on recently visited terrain. Forward steps fell by 9–26%. Stationary frame intervals were close to the prior build. Planet changed from 0.169 to 0.170 ms and its 95th percentile rose from 0.296 to 0.317 ms. These timings include presentation pacing and do not indicate monitor throughput. The profile comparison predates the final optional batching path. In a separate three-pair test at maximum distance and detail, indirect rendering grouped terrain into nine Vulkan calls, with similar median application frame time (0.435 ms direct, 0.436 ms indirect). Direct and indirect captures matched pixel for pixel at the three settings tested.

The highest setting streamed 1,162 tiles. GPU classification matched 147,987 CPU reference samples on the RTX 3060. There was no physical AMD or dual-card setup available. No two-card speedup has been measured. A requested 4K window was limited to 1,912 × 964 by the local desktop, so no 4K result is claimed.

## Reproduce

```sh
cmake --build build --target minkraft-bench --parallel 4
./build/minkraft-bench 0 64 '' 2500
./build/minkraft-bench 0 1024 '' 4000 5 -2 512
```

Arguments are map number, distance, optional capture path, frame count, quality, terrain GPU, cache MiB and worker count. Use 0 for Planet, 1 for Earth, 2 for Flat and 3 for Endless. No saves or network connections are used. See [the earlier performance report](PERFORMANCE.md) for the preceding optimization pass.
