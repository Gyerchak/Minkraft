# Minkraft · Planetary Edition

An original C++23 voxel game with a Vulkan 1.3 renderer. The default world opens beside a lake on a seeded planet. The Earth mode reads the local Copernicus and GEBCO grids.

![The shore on planet 35067](docs/shore.png)

## Play

From this directory, launch `./Play.sh`. The current workstation already has a Release build in `build/`.

1. Choose **Planet**, **Earth**, **Flat** or **Endless** with the arrows on the Map row. On a globe, click a point to bring it to the centre. The crosshair marks the landing point.
2. Use **Tab** to change pages, **Up/Down** to select a row and **Left/Right** to adjust it. **E** edits the selected seed, coordinates, radius, border, name, server or port. Press **Enter** to accept the typed value. **R** rolls a fresh seed.
3. Press **Enter** to play. Hold the left mouse button to mine or attack, and the right button to place blocks. Try **9** for a torch.
4. **Esc** opens settings. **Q** from that menu saves local play and returns to the globe. **Esc** from the globe closes the game.

| Key | Action |
| --- | --- |
| WASD, mouse | Move and look |
| Space, Shift, Ctrl | Jump or swim up, sneak or descend, sprint |
| F | Toggle flight in Creative or Explorer |
| Wheel, 1–9 | Scroll through every material, select a visible slot |
| V | Hold to talk while connected to a server |
| F1, F2, F3 | Hide HUD, save a PPM screenshot, toggle performance and coordinates |
| F5, F6 | Save a preset from a menu, recall it at the title screen |
| F11 | Toggle fullscreen |

Creative has flight, unlimited building and quick mining. Survival adds health, limited materials and block hardness. You start with 12 torches, 24 planks and 8 grass blocks. Explorer has peaceful encounters, flight and normal mining times. Cows, sheep and horses roam. Zombies and skeletons chase and use melee attacks. Survival is an early sandbox with no crafting, hunger, tools or ranged attacks.

## Worlds and saves

| Map | Surface | Size |
| --- | --- | --- |
| Planet | Seeded continents, mountain belts, hills, lowlands and ocean | Default radius 6,371,000 m |
| Earth | Local COP30 terrain, GEBCO fallback and ocean depth | Same default radius. Changing it rescales horizontal distances |
| Flat | Level ground at a chosen elevation, trees and caves disabled | Optional border |
| Endless | Seeded rolling terrain on a non-wrapping plane | Generated on demand within ±1 billion m per axis |

Every map uses a 1 m gameplay grid with unbreakable bedrock at Y = −1300 and a highest legal block at Y = 9000. The water surface is at Y = 0. Depths below the playable range are clipped. A nonzero border limits X and Z to the square from −limit inclusive to +limit exclusive.

The globe uses a rotated spherical grid centred at the landing coordinates. A full turn wraps, with reflected rows across poles. Its integer circumference rounds to a multiple of 36 m to preserve tree cells. The renderer bends nearby terrain below the tangent plane. Cubes stay a metre wide in the local physics grid. Geographic east–west spacing compresses toward the grid poles. This is a surface explorer with an orbital selection screen. Seamless flight into orbit, global multiplayer proximity over the wrap and exact geodesic voxel shapes remain open.

There are 72 terrain classifications, comprising 64 temperature and humidity combinations plus eight coast, seabed and elevation bands. They share cover materials and tree shapes. Earth mode uses actual elevations. Vegetation, climate, ores and caves are synthetic. COP30 is a surface model with roughly 30 m source spacing, while GEBCO samples at 15 arc-seconds. Interpolation gives metre cells without adding measured detail. Inland lakes, cities and roads have no separate feature layer. See [source credits and limitations](src/earth/DATA.md).

Local play saves changed blocks, time, position, health and inventory in `saves/` every 30 game-running seconds and on normal exit. The world key includes terrain options, seed, landing anchor and block definitions. Different landing coordinates create separate saves. Changing a texture pack or visual quality keeps the same save. Play styles share the block edits but keep separate player state. Back up the saves before replacing a terrain dataset or changing mod definitions. F5 writes `local/last.conf` separately from [settings.conf](settings.conf). The preset omits the server address, raster paths and window setup.

## Customise

The five menu pages cover world generation, video, play, network and controls. [settings.conf](settings.conf) lists all 43 defaults. The default view distance of 64 units requests 1,024 m of streamed terrain. Each unit is 16 m. Quality controls the near-detail radius and the uploads setting limits how many finished meshes can reach the GPU per frame.

- **Time and light.** One day takes 48 real minutes. A season lasts eight game days. Autumn tints leaves and grass, and winter adds visual snow. The nearest 16 local sources light nearby blocks. The current light model uses distance and face orientation. Walls can leak light.
- **Packs.** Copy `packs/default/` into a new directory and set `pack` to it. Keep the 24 filenames and use square power-of-two PNGs up to 4096 px. The eight crack images use transparency. Set `tileSize` to 8, 16, 32, 64, 128, 256 or 512. The classic 16 px pack in `textures/` uses stone for its three missing materials. The new pack defaults to 64 px.
- **Mod blocks.** Copy [lantern.mod](mods/lantern.mod) to a new `.mod` in `mods/`, assign an unused ID from 15 to 31 and restart. Choose a tile index from [the layer list](src/art/art.hpp), excluding 13–20, or replace `tile` with `texture=my_block.png` and place that PNG next to the mod. Set a hex colour multiplier, mining hardness and light radius from 0 to 20. The example adds luminous Sunstone at the end of the palette.
- **Skins.** Copy [amber.ini](skins/amber.ini), change the shirt colour and draw the 8×8 face with [palette digits](src/life/README.md). Set `skin` to the new path. Other players see your design.
- **Languages.** English and Polish menu and HUD labels are included. The pixel font uses uppercase ASCII and Polish transliterations. Copy [pl.ini](lang/pl.ini) to another locale and select its file stem with `language`. Untranslated text falls back to English.

![Three torches and brick blocks at midnight](docs/torchlight.png)

## Play together

Start a server on this machine and join it from another terminal.

```sh
mkdir -p saves
./build/minkraft-server --save saves/village.journal --plugin plugins/village.plugin
```

```sh
./Play.sh --world planet --join 127.0.0.1 --name Host
```

For a trusted LAN set `--bind` on the server to its private IPv4 address. Guests use the same address in Online, different names, and matching generation settings and mods. All clients should use the same time and gameplay settings. The example [village plugin](plugins/village.plugin) protects the spawn and displays a welcome. Without it, that area is editable.

The server shares player poses, skins, elapsed time, voice and accepted block edits. The journal stores edits. Mobs, inventory, combat and movement run on clients. An online inventory can diverge when a server rule rejects an action. The service uses plaintext LAN connections and has no account authentication. Keep it off the public internet.

**Voice** uses Opus and push-to-talk. Nearby mode fades to silence at 32 m. Global mode sends to the whole server. Off disables capture and playback. The microphone opens only while V is held with voice enabled in a connected game. See [network and rule reference](src/net/README.md) for limits and examples. Mods and plugins are declarative and do not load executable scripts.

## Performance

The installed Release build is tuned for this CPU. Use **F3** to see frame rate, tile counts and coordinates. VSync stays on by default. To run uncapped where the window system permits it, choose **Video → VSync → Off** before entering a world or launch `./Play.sh --no-vsync`. The [performance report](docs/PERFORMANCE.md) includes paired benchmarks and commands for measuring other worlds.

## Build and verify

The Linux build uses CMake, Ninja, a C++23 compiler, Vulkan 1.3 with dynamic rendering, glslc, GLM, SDL3, GDAL with NetCDF, libpng, pkg-config and Opus. The executable loads shaders from its build directory and assets from this source directory.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DMINKRAFT_NATIVE=ON -DMINKRAFT_VULKAN_TESTS=ON
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
```

For a portable build, set `MINKRAFT_NATIVE=OFF`. Vulkan tests open a short-lived window. Omit the option for a headless test build. Earth sample tests are included when the two local datasets exist. To refresh the optional Earth preview after moving the project, run the following with the actual dataset path.

```sh
mkdir -p local
./build/minkraft-overview /drive/internal/HUB/GEBCO/GEBCO_2024.nc local/overview.txt
```

To jump directly to a world or collect a temporary capture, use the commands below. Frame-limited runs bypass local saves. The console reports application frame intervals, including presentation waits. They do not measure display throughput or GPU execution in isolation.

```sh
./Play.sh --world earth --lat 49.201 --lon 20.071
./Play.sh --world endless --seed 9217 --distance 96
./Play.sh --world planet --lift 8 --pitch -14 --yaw -28 --frames 45 --capture local/shore.ppm
./Play.sh --world flat --seconds 1872 --demo --pitch -22 --frames 36 --capture local/night.ppm
```

Read [the engine notes](docs/ENGINE.md) for the recovered design priorities, architecture and test scope.
