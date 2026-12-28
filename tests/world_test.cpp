#include "world.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numbers>
#include <random>
#include <set>
#include <source_location>
#include <stdexcept>
#include <tuple>

namespace {

namespace fs = std::filesystem;
using namespace mk;

void require(bool condition, std::string_view message,
             std::source_location where = std::source_location::current()) {
    if (!condition) {
        throw std::runtime_error(std::to_string(where.line()) + ": " + std::string(message));
    }
}

template <class Action>
void rejects(Action action, std::string_view message,
             std::source_location where = std::source_location::current()) {
    try {
        action();
    } catch (const std::exception &) {
        return;
    }
    require(false, message, where);
}

void writeFile(const fs::path &path, std::string_view contents) {
    std::ofstream out(path);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out << contents;
    out.close();
}

auto data(const Column &column) {
    return std::tuple(column.h, column.biome, column.caveLo, column.caveHi);
}

auto data(const Tree &tree) {
    return std::tuple(tree.x, tree.z, tree.y, tree.length, tree.type);
}

auto data(const Run &run) {
    return std::tuple(run.lo, run.hi, run.b);
}

void worldCoordinates() {
    constexpr double radius = 6371000.0;
    constexpr double circumference = 2 * std::numbers::pi * radius;
    const Frame frame(49.201, 20.071);
    require(std::abs(glm::length(frame.direction(456.7, -801.2, radius)) - 1) < 1e-12,
            "spherical frame uses unit directions");
    require(glm::length(frame.direction(1000, 250, radius) -
                        frame.direction(1000 + circumference, 250, radius)) < 1e-12,
            "longitude wraps after one revolution");
    const auto location = Frame::location(frame.direction(0, 0, radius));
    require(std::abs(location.x - 49.201) < 1e-10 && std::abs(location.y - 20.071) < 1e-10,
            "frame origin maps to the requested latitude and longitude");

    const Frame eastern(35.0, 180.0);
    const Frame western(35.0, -180.0);
    Terrain planet(Rules{});
    for (const int offset : {-4000, -1, 0, 1, 4000}) {
        const auto east = eastern.direction(offset, offset, radius);
        const auto west = western.direction(offset, offset, radius);
        require(glm::length(east - west) < 1e-12, "antimeridian directions coincide");
        require(data(planet.sample(east * radius, Frame::location(east).x)) ==
                    data(planet.sample(west * radius, Frame::location(west).x)),
                "terrain remains continuous across equivalent antimeridian frames");
    }
    for (const auto latitude : {-90.0, 90.0}) {
        const auto first = Frame(latitude, -72.0).center;
        const auto second = Frame(latitude, 123.0).center;
        require(glm::length(first - second) < 1e-12, "meridians converge at each pole");
        require(std::abs(Frame::location(first).x - latitude) < 1e-10,
                "pole latitude stays finite and exact");
        require(data(planet.sample(first * radius, latitude)) ==
                    data(planet.sample(second * radius, latitude)),
                "terrain is independent of meridian at a pole");
    }
}

void terrainGeneration() {
    Rules rules;
    Terrain planet(rules);
    Terrain replica(rules);
    ++rules.seed;
    Terrain other(rules);
    require(planet.biomes.size() == 72, "all climate and elevation biome IDs are registered");
    std::set<std::string> names;
    for (const auto &biome : planet.biomes) {
        require(names.insert(biome.name).second, "biome names are unique");
        require(biome.cover > Air && !rules.mat[biome.cover].name.empty(), "biome has a known surface");
        require(biome.forest >= 0 && biome.forest <= 1, "forest density remains a probability");
    }

    std::set<int> seenBiomes;
    int different = 0;
    int belowSea = 0;
    int aboveSea = 0;
    for (int z = -9000000; z <= 9000000; z += 600000) {
        for (int x = -18000000; x <= 18000000; x += 600000) {
            const auto sample = planet.column(x, z);
            require(data(sample) == data(replica.column(x, z)), "same seed is reproducible");
            different += sample.h != other.column(x, z).h;
            require(sample.h >= Bottom + 1 && sample.h <= Top, "planet height fits world bounds");
            require(sample.biome >= 0 && sample.biome < static_cast<int>(planet.biomes.size()),
                    "generated biome ID is valid");
            belowSea += sample.h < 0;
            aboveSea += sample.h > 0;
            seenBiomes.insert(sample.biome);
        }
    }
    require(different > 1400, "changing the seed substantially changes the planet");
    require(belowSea > 100 && aboveSea > 100 && seenBiomes.size() >= 24,
            "global sampling finds continents, oceans and varied biomes");

    const int turn = planet.circumference;
    const Cell home{1, 68, 3};
    require(planet.canonical({1 + turn, 68, 3}) == home, "east-west wrap returns to the same block");
    require(planet.canonical({1 - turn / 2, 68, turn / 2 - 4}) == home,
            "pole crossing reflects rows and shifts longitude");
    require(planet.canonical({1, 68, 3 - turn}) == home, "north-south wrap returns to the same block");
    const Edits journal{{home, Torch}};
    auto far = planet.window(journal, {turn, 0, 1});
    require(far.at({turn + 1, 68, 3}) == Torch, "wrapped tiles recover edits");
    for (int z = -17; z < 15; z++)
        for (int x = -9; x < 10; x++) {
            require(data(planet.column(x, z)) == data(planet.column(x + turn, z)),
                    "one turn preserves terrain");
            require(planet.mineral(x, -120, z) == planet.mineral(x, -120, z - turn),
                    "one turn preserves ore");
        }
    auto nearTrees = planet.trees(-100, -100, 200);
    auto farTrees = planet.trees(turn - 100, -100, 200);
    require(!nearTrees.empty() && nearTrees.size() == farTrees.size(), "same tree population after wrapping");
    for (size_t i = 0; i < nearTrees.size(); ++i) {
        farTrees[i].x -= turn;
        require(data(nearTrees[i]) == data(farTrees[i]), "same tree after wrapping");
    }
    const auto point = planet.frame.center * static_cast<double>(rules.radius);
    require(planet.sample(point, rules.latitude, -10000).h == Bottom + 1,
            "deep terrain is clamped above bedrock");
    require(planet.sample(point, rules.latitude, 10000).h == Top, "terrain clips at the roof");
    require(planet.sample(point, rules.latitude, 123.6).h == 124, "supplied elevation rounds to a voxel");
    constexpr std::array layers{std::pair{-1000, 64}, std::pair{-1, 67}, std::pair{0, 68},
                                std::pair{3000, 70}, std::pair{4300, 71}};
    for (const auto &[height, biome] : layers) {
        require(planet.sample(point, rules.latitude, height).biome == biome,
                "water-depth and high-elevation biome bands are enforced");
    }

    rules.mode = Flat;
    rules.flatHeight = -12;
    rules.limit = 69;
    Terrain flat(rules);
    require(flat.column(-68, 68).h == -12 && flat.column(0, 0).h == -12,
            "flat terrain uses its configured elevation");
    require(flat.inside(-69, 68) && !flat.inside(-70, 0) && !flat.inside(69, 0) && !flat.inside(0, 69),
            "world cuts use half-open coordinate bounds");
    Patch patch(flat, {0, 0, 1}, {});
    const Stack &column = patch.at(0, 0);
    require(column.at(Bottom - 1) == Air && column.at(Bottom) == Bedrock && column.at(-20) == Stone &&
                column.at(-12) == Grass && column.at(-1) == Water && column.at(0) == Air &&
                column.floor() == -12,
            "submerged flat column has bedrock, terrain, water and a solid floor");
    require(flat.trees(0, 0, N).empty(), "flat terrain has no generated trees");

    rules.mode = Endless;
    rules.limit = 0;
    Terrain endless(rules);
    require(endless.inside(-1000000000, 0) && !endless.inside(1000000000, 0),
            "endless coordinates have a safe finite bound");
    require(endless.column(999999000, -999999000).h >= Bottom + 1,
            "large signed planar coordinates generate within bounds");
}

void stacksAndCaves() {
    Stack fragmented;
    for (int y = Bottom; y <= Top; y += 2)
        fragmented.put(y, y, Stone);
    Stack copy = fragmented;
    copy.put(Bottom, Top, Air);
    require(copy.runs.empty() && fragmented.runs.size() == size_t((Top - Bottom) / 2 + 1),
            "large run list copies independently");
    copy = fragmented;
    copy.put(Top, Top, Gold, true);
    require(copy.at(Top) == Gold && fragmented.at(Top) == Stone && copy.at(Bottom) == Stone,
            "overflow and signed limits");
    Stack stack;
    std::array<int, 101> cells{};
    std::minstd_rand random(190);
    for (int i = 0; i < 250; ++i) {
        const int lo = static_cast<int>(random() % cells.size()) - 50;
        const int hi = static_cast<int>(random() % cells.size()) - 50;
        const int material = static_cast<int>(random() % 6);
        stack.put(lo, hi, material);
        for (int y = lo; y <= hi; ++y) {
            cells[y + 50] = material;
        }
        for (int y = -50; y <= 50; ++y) {
            require(stack.at(y) == cells[y + 50], "stack interval writes match per-voxel writes");
        }
        for (std::size_t j = 0; j < stack.runs.size(); ++j) {
            const auto &run = stack.runs[j];
            require(run.b != Air && run.lo <= run.hi && (j == 0 || stack.runs[j - 1].hi < run.lo),
                    "stack intervals stay ordered, nonempty and disjoint");
        }
    }

    Rules rules;
    rules.mode = Endless;
    rules.trees = 0;
    Terrain caves(rules);
    rules.caves = false;
    Terrain solid(rules);
    int cavesFound = 0;
    Tile cavePatch{};
    for (int z = -N; z <= N; z += 3) {
        for (int x = -N; x <= N; x += 3) {
            const auto a = caves.column(x, z);
            const auto b = solid.column(x, z);
            require(a.h == b.h && a.biome == b.biome && b.caveLo > b.caveHi,
                    "disabling caves preserves the surface");
            if (a.caveLo <= a.caveHi) {
                ++cavesFound;
                cavePatch = {snap(x, N), snap(z, N), 1};
                require(a.caveLo > Bottom && a.caveHi < a.h - 4,
                        "cave remains under the surface and above bedrock");
            }
        }
    }
    require(cavesFound > 0 && cavesFound < 484, "caves occupy only some generated columns");

    Patch carved(caves, cavePatch, {});
    Patch filled(solid, cavePatch, {});
    int carvedVoxels = 0;
    for (int z = -1; z <= N; ++z) {
        for (int x = -1; x <= N; ++x) {
            const auto c = caves.column(x + cavePatch.x, z + cavePatch.z);
            for (int y = c.caveLo; y <= c.caveHi; ++y) {
                require(carved.at(x, z).at(y) == Air && filled.at(x, z).at(y) == Stone,
                        "patch material distinguishes cave air from solid stone");
                ++carvedVoxels;
            }
        }
    }
    require(carvedVoxels > 0, "patch fixture has caves to verify");

    Terrain replica(rules);
    rules.ores = 0;
    Terrain noOres(rules);
    int oreCount = 0;
    for (int x = -100; x <= 100; ++x) {
        const auto ore = solid.mineral(x, -420, -7);
        oreCount += ore != Stone;
        require(replica.mineral(x, -420, -7) == ore, "ore choice is repeatable");
        require(noOres.mineral(x, -420, -7) == Stone, "disabling ores yields stone");
        require(ore == Stone || ore == Coal || ore == Copper || ore == Iron || ore == Gold,
                "every mineral selection is a valid ore or stone");
    }
    require(oreCount > 0 && oreCount < 201, "seeded ore sampling finds minerals and stone");
}

void globeLayout() {
    Rules high;
    auto original = high.key();
    high.distance = MaxDistance;
    high.quality = MaxQuality;
    high.terrainGpu = -2;
    high.workers = 32;
    high.cacheMiB = 2048;
    high.gpuIndex = 1;
    high.validate();
    require(high.key() == original, "GPU and view settings must not change world identity");
    auto tiles = layout(-999980000, 999980000, high);
    require(!tiles.empty() && tiles.size() < 4096, "High quality visible tile count is bounded");
    for (int z = -16000; z <= 16000; z += 800)
        for (int x = -16000; x <= 16000; x += 800) {
            if (x * x + z * z > 16000 * 16000)
                continue;
            int covering = std::ranges::count_if(
                tiles, [&](Tile t) { return t.contains(x - 999980000, z + 999980000); });
            require(covering == 1, "High quality disk has an overlap or gap");
        }
    ++high.distance;
    rejects([&] { high.validate(); }, "Reject oversized view distance");
    for (const int step : {1, 2, 4, 8, 32}) {
        for (int value = -81; value <= 81; ++value) {
            const int aligned = snap(value, step);
            require(aligned % step == 0 && aligned <= value && value < aligned + step,
                    "snap floors negative and positive coordinates");
        }
    }

    Rules rules;
    for (const auto &focus : {std::pair{-83, 46}, std::pair{-999990000, 999990000}, std::pair{-66, 66}}) {
        const auto [x, z] = focus;
        rules.limit = x == -66 ? 69 : 0;
        rules.distance = rules.limit ? 8 : 32;
        const auto tiles = layout(x, z, rules);
        require(tiles == layout(x, z, rules), "quadtree layout is reproducible");
        require(std::ranges::any_of(tiles, [&](Tile t) { return t.step == 1 && t.contains(x, z); }),
                "camera cell has full voxel resolution");
        if (!rules.limit) {
            require(std::ranges::any_of(tiles, [](Tile t) { return t.step > 1; }),
                    "unclipped layout contains distant lower detail");
        }

        for (std::size_t i = 0; i < tiles.size(); ++i) {
            const auto a = tiles[i];
            const int width = N * a.step;
            require(std::has_single_bit(static_cast<unsigned>(a.step)) && a.x % width == 0 &&
                        a.z % width == 0,
                    "quadtree tiles are aligned");
            if (rules.limit) {
                require(a.x < rules.limit && a.z < rules.limit && a.x + width > -rules.limit &&
                            a.z + width > -rules.limit,
                        "fully clipped tiles are omitted");
            }
            for (std::size_t j = i + 1; j < tiles.size(); ++j) {
                const auto b = tiles[j];
                const int otherWidth = N * b.step;
                require(a.x + width <= b.x || b.x + otherWidth <= a.x || a.z + width <= b.z ||
                            b.z + otherWidth <= a.z,
                        "quadtree tiles do not overlap");
            }
        }

        const int range = rules.distance * 16;
        const int increment = rules.limit ? 1 : 7;
        for (int dz = -range; dz <= range; dz += increment) {
            for (int dx = -range; dx <= range; dx += increment) {
                const int px = x + dx;
                const int pz = z + dz;
                if (dx * dx + dz * dz > range * range ||
                    (rules.limit &&
                     (px < -rules.limit || px >= rules.limit || pz < -rules.limit || pz >= rules.limit))) {
                    continue;
                }
                require(std::ranges::any_of(tiles, [&](Tile t) { return t.contains(px, pz); }),
                        "quadtree covers the visible interior without gaps");
            }
        }
    }
}

void adjacentPatches() {
    Rules rules;
    rules.mode = Endless;
    rules.trees = 5;
    Terrain terrain(rules);

    // Locate a reproducible tree whose canopy can cross the edge of a patch.
    std::optional<Tree> tree;
    for (int z = -4000; z < 4000 && !tree; z += 192) {
        for (int x = -4000; x < 4000 && !tree; x += 192) {
            const int baseX = snap(x, N);
            const int baseZ = snap(z, N);
            const auto trees = terrain.trees(baseX, baseZ, N);
            const auto found = std::ranges::find_if(trees, [&](Tree t) {
                return t.x == baseX + N - 1 && t.z >= baseZ + 3 && t.z < baseZ + N - 3;
            });
            if (found != trees.end()) {
                tree = *found;
            }
        }
    }
    require(tree.has_value(), "edge-crossing tree fixture was found");
    const int boundary = tree->x + 1;
    const int baseZ = snap(tree->z, N);
    const Tile west{boundary - N, baseZ, 1};
    const Tile east{boundary, baseZ, 1};
    const auto eastTrees = terrain.trees(east.x, east.z, N);
    require(std::ranges::any_of(eastTrees, [&](Tree t) { return data(t) == data(*tree); }),
            "both patches independently choose the same boundary tree");
    require(tree->y == terrain.column(tree->x, tree->z).h + 1 && tree->length >= 4 && tree->length <= 7,
            "tree starts above the ground with valid trunk height");

    const auto compare = [&](Patch &left, Patch &right) {
        for (int z = -1; z <= N; ++z) {
            for (int x : {N - 1, N}) {
                const auto &a = left.at(x, z);
                const auto &b = right.at(x - N, z);
                require(a.biome == b.biome && std::ranges::equal(
                                                  a.runs, b.runs, {}, [](Run r) { return data(r); },
                                                  [](Run r) { return data(r); }),
                        "adjacent patch halos contain identical terrain, trees, and edits");
            }
        }
    };

    Patch pristineWest(terrain, west, {});
    Patch pristineEast(terrain, east, {});
    compare(pristineWest, pristineEast);
    const int treeRow = tree->z - baseZ;
    const int trunk = tree->y + 1;
    require(pristineWest.at(N - 1, treeRow).at(trunk) == Log &&
                pristineEast.at(0, treeRow).at(tree->y + tree->length) == Leaves,
            "fixture has a trunk on one side and canopy on the other");

    const int editY = tree->y + tree->length + 4;
    const Edits edits{{Cell{tree->x, trunk, tree->z}, Air}, {Cell{boundary, editY, tree->z}, Brick}};
    Patch editedWest(terrain, west, edits);
    Patch editedEast(terrain, east, edits);
    compare(editedWest, editedEast);
    require(editedWest.at(N - 1, treeRow).at(trunk) == Air && editedEast.at(0, treeRow).at(editY) == Brick &&
                pristineWest.at(N - 1, treeRow).at(trunk) == Log,
            "remove and place edits survive patch regeneration without altering unedited terrain");
}

void clocks() {
    Rules rules;
    rules.dayMinutes = 10;
    rules.seasonDays = 1;
    const auto dawn = mk::daylight(rules, 0);
    const auto noon = mk::daylight(rules, 0.15 * 600);
    const auto midnight = mk::daylight(rules, 0.65 * 600);
    const auto winter = mk::daylight(rules, 3 * 600);
    const auto nextYear = mk::daylight(rules, 4 * 600);
    require(dawn.hour == 8 && dawn.minute == 24 && dawn.season == 0, "initial game time is 08:24");
    require(noon.hour == 12 && noon.minute == 0 && noon.light == 1.0, "noon is brightest");
    require(midnight.hour == 0 && midnight.minute == 0 && midnight.light == 0.0, "midnight wraps");
    require(winter.season == 3 && winter.winter > 0.95 && dawn.winter == 0,
            "winter factor matches the season");
    require(nextYear.season == 0 && std::abs(nextYear.light - dawn.light) < 1e-12,
            "seasons and lighting return to their starting state");
    rules.cycle = false;
    const auto frozen = mk::daylight(rules, 999999);
    require(frozen.day == dawn.day && frozen.light == dawn.light && frozen.season == dawn.season,
            "disabled cycle freezes day, light, and season");
}

void settingsAndMods(const fs::path &scratch) {
    const auto settings = scratch / "settings.conf";
    const auto skin = scratch / "skin.ini";
    const auto mods = scratch / "valid-mods";
    fs::create_directories(mods);
    writeFile(settings,
              "# world settings\n seed = -17 # comment\n distance=24\n caves=0\n name = Test Pilot\n");
    writeFile(skin, "color=BB1099\n");
    writeFile(mods / "b.mod", "id=21\nname=Test brick\ntile=21\ncolor=FF6611\nhardness=2.5\nlight=0\n");
    writeFile(mods / "a.mod", "id=18\nname=Test light\ntile=22\ncolor=EEFFAA\nhardness=1.5\nlight=16\n");
    writeFile(mods / "notes.txt", "ignored\n");

    Rules rules;
    rules.read(settings);
    rules.skin = skin.string();
    rules.mods = mods.string();
    rules.finish();
    require(rules.seed == -17 && rules.distance == 24 && !rules.caves && rules.name == "Test Pilot",
            "comments and surrounding whitespace are parsed correctly");
    require(rules.playerColor == rgb(0xbb1099), "skin color is applied");
    require(rules.mat[18].name == "Test light" && rules.mat[18].tile == 22 && rules.mat[18].light == 16 &&
                rules.mat[21].hardness == 2.5f,
            "mods add gameplay and texture properties");
    require(rules.palette[rules.palette.size() - 2] == 18 && rules.palette.back() == 21,
            "mods extend the palette in sorted file order");
    auto recreated = rules;
    require(rules.key() == recreated.key(), "identical rules have the same save key");
    ++recreated.seed;
    require(rules.key() != recreated.key(), "seed changes the save key");
    recreated = rules;
    recreated.mat[18].color = rgb(0x000000);
    require(rules.key() != recreated.key(), "mod material changes the save key");
    recreated = rules;
    recreated.fov = 90;
    require(rules.key() == recreated.key(), "graphics preferences preserve save identity");

    writeFile(settings, "seed=29oops\n");
    rejects([&] { rules.read(settings); }, "malformed numeric config is rejected");
    writeFile(settings, "mystery=33\n");
    rejects([&] { rules.read(settings); }, "unknown settings are rejected");
    writeFile(settings, "seed 29\n");
    rejects([&] { rules.read(settings); }, "malformed settings line is rejected");
    rules.tileSize = 63;
    rejects([&] { rules.validate(); }, "non-power-of-two tile size is rejected");
    rules.tileSize = 64;
    rules.latitude = 90.01;
    rejects([&] { rules.validate(); }, "latitude outside planet is rejected");

    const auto duplicateMods = scratch / "duplicate-mods";
    fs::create_directories(duplicateMods);
    fs::copy_file(mods / "a.mod", duplicateMods / "a.mod", fs::copy_options::overwrite_existing);
    writeFile(duplicateMods / "duplicate.mod",
              "id=18\nname=Duplicate\ntile=9\ncolor=FFFFFF\nhardness=1\nlight=0\n");
    Rules duplicate;
    duplicate.skin = skin.string();
    duplicate.mods = duplicateMods.string();
    rejects([&] { duplicate.finish(); }, "duplicate mod ID is rejected");
    const auto invalidMods = scratch / "invalid-mods";
    fs::create_directories(invalidMods);
    writeFile(invalidMods / "overlay.mod",
              "id=25\nname=Crack material\ntile=13\ncolor=FFFFFF\nhardness=1\nlight=0\n");
    Rules crack;
    crack.skin = skin.string();
    crack.mods = invalidMods.string();
    rejects([&] { crack.finish(); }, "crack overlay cannot be selected as mod material");
}

void saves(const fs::path &scratch) {
    Rules rules;
    rules.mat[15] = {"TEST"};
    const Edits edits{{Cell{-71, -9, 36}, Air},
                      {Cell{0, 80, 999999999}, 15},
                      {Cell{128, Top, -44}, Copper},
                      {Cell{-12, Bottom + 1, 14}, Brick}};
    const auto save = scratch / "world.edit";
    require(loadEdits(scratch / "absent" / "world.edit", rules).empty(),
            "a nonexistent save loads as an empty world");
    saveEdits(save, edits);
    require(loadEdits(save, rules) == edits, "signed edits and mod blocks survive saving");
    require(!fs::exists(save.string() + ".tmp"), "successful save leaves no temporary file");
    saveEdits(save, {});
    require(loadEdits(save, rules).empty(), "saving replaces a prior world file");

    for (const auto text :
         {"1 2 3\n", "1 2 3 -1\n", "1 2 3 35\n", "1 2 3 17\n", "1 2 3 4 garbage\n", "1 -1300 3 1\n",
          "1 9001 3 1\n", "1000000001 2 3 1\n", "999999999999999999999 2 3 1\n"}) {
        writeFile(save, text);
        rejects([&] { static_cast<void>(loadEdits(save, rules)); }, "malformed edit is rejected");
    }
    rejects([&] { static_cast<void>(loadEdits(scratch, rules)); }, "load rejects directory path");
    rejects([&] { saveEdits(scratch / "absent" / "world.edit", edits); },
            "save rejects missing parent directory");

    rules.mode = Real;
    rules.cop = (scratch / "absent.vrt").string();
    rules.gebco = (scratch / "absent.nc").string();
    rejects([&] { Terrain real(rules); }, "Earth mode reports absent source datasets");
    const Terrain preview(rules, true);
    require(preview.sample(preview.frame.center * static_cast<double>(rules.radius), 0, 33).h == 33,
            "Earth preview can classify an externally supplied height without opening rasters");
    rejects([&] { static_cast<void>(preview.column(0, 0)); },
            "Earth preview rejects requests for unavailable elevation data");
}

} // namespace

int main(int argc, char **argv) {
    int failures = 0;
    const auto run = [&](std::string_view test, auto action) {
        try {
            action();
            std::cout << "PASS " << test << '\n';
        } catch (const std::exception &error) {
            ++failures;
            std::cerr << "FAIL " << test << ": " << error.what() << '\n';
        }
    };

    run("spherical coordinates", worldCoordinates);
    run("terrain generation", terrainGeneration);
    run("stacks, caves and ores", stacksAndCaves);
    run("globe layout", globeLayout);
    run("trees and edits across adjacent patches", adjacentPatches);
    run("clock and seasons", clocks);

    const fs::path scratch = argc > 1 ? argv[1] : "build-test/world-test-data";
    run("settings and mods", [&] {
        const auto path = scratch / "settings";
        fs::create_directories(path);
        settingsAndMods(path);
    });
    run("save and load", [&] {
        const auto path = scratch / "saves";
        fs::create_directories(path);
        saves(path);
    });
    return failures == 0 ? 0 : 1;
}
