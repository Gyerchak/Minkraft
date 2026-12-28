#include "game.hpp"
#include <stdexcept>
using namespace mk;
void check(bool pass, const char *message) {
    if (!pass)
        throw std::runtime_error(message);
}
// Compare each unit face covered by the merged rectangles with a direct
// occupancy check, including holes, cliffs, overhangs and the one-cell halo.
void validateCoverage() {
    Rules r;
    r.mode = Flat;
    r.ores = 0;
    Terrain world(r);
    Edits edits;
    for (int z = -1; z <= N; ++z)
        for (int x = -1; x <= N; ++x) {
            int height = ((x + 2) / 4 + (z + 2) / 5) % 6;
            for (int y = 0; y < height; y++)
                edits[{x, r.flatHeight + 1 + y, z}] = Brick;
            if (x % 7 == 0 || z % 6 == 0)
                edits[{x, r.flatHeight - 1, z}] = Air;
            if (z % 5 == 1)
                edits[{x, r.flatHeight + 8, z}] = Planks;
        }
    Patch patch(world, {0, 0, 1}, edits);
    const I normal[] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    using Face = std::tuple<int, int, int, int>;
    std::set<Face> expected;
    for (int z = 0; z < N; z++)
        for (int x = 0; x < N; x++)
            for (int y = r.flatHeight - 2; y <= r.flatHeight + 8; y++) {
                if (!patch.at(x, z).at(y))
                    continue;
                for (int f = 0; f < 6; f++) {
                    I n = normal[f];
                    if (!patch.at(x + n.x, z + n.z).at(y + n.y))
                        expected.insert({x, y, z, f});
                }
            }
    auto mesh = triangulate(world, patch);
    check(mesh.size() % 4 == 0, "Incomplete quad");
    for (size_t i = 0; i < mesh.size(); i += 4) {
        int f = int(mesh[i].info >> 8);
        check(f >= 0 && f < 6, "Invalid face index");
        auto point = [&](size_t j) {
            auto v = mesh.at(i + j);
            return I(v.x, v.y, v.z);
        };
        auto start = point(0), end = point(2);
        I positive = glm::max(normal[f], I{0});
        I last = end + glm::abs(normal[f]);
        check(glm::all(glm::greaterThan(last, start)), "Degenerate face");
        for (int x = start.x; x < last.x; ++x)
            for (int y = start.y; y < last.y; ++y)
                for (int z = start.z; z < last.z; ++z)
                    check(expected.erase({x - positive.x, y - positive.y, z - positive.z, f}) == 1,
                          "Duplicate or hidden unit face");
    }
    check(expected.empty(), "Missing exposed unit face");
}
void validateMesh() {
    Rules r;
    r.mode = Flat;
    r.finish();
    Terrain world(r);
    Patch p(world, {0, 0, 1}, {});
    Mesh baseline = triangulate(world, p);
    check(baseline.size() == 4, "Flat top should merge into one full tile");
    const V normals[] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    Patch changed(world, {0, 0, 1},
                  {{{1, r.flatHeight, 1}, Air}, {{2, r.flatHeight + 1, 2}, Torch}, {{6, Top, 3}, Snow}});
    auto mesh = triangulate(world, changed);
    std::array<int, 6> faces{};
    for (size_t i = 0; i < mesh.size(); i += 4) {
        auto get = [&](size_t j) {
            auto v = mesh.at(i + j);
            return V(v.x, v.y, v.z);
        };
        auto n = glm::cross(get(1) - get(0), get(2) - get(0));
        int face = (mesh[i].info >> 8) & 7;
        check(face < 6 && glm::dot(n, normals[face]) > 0 &&
                  glm::dot(glm::cross(get(2) - get(0), get(3) - get(0)), normals[face]) > 0,
              "Reversed or degenerate triangle");
        faces[face]++;
        check(mesh[i].info == mesh[i + 1].info && mesh[i].info == mesh[i + 2].info &&
                  mesh[i].info == mesh[i + 3].info,
              "Material varies within a triangle");
    }
    for (int n : faces)
        check(n > 0, "Missing face direction");
    auto old = loadPack("textures", 16);
    auto pack = loadPack("packs/default", 64, {"packs/default/stone.png"});
    check(old.size() == 24 * 16 * 16 && pack.size() == 25 * 64 * 64, "Texture array layers");
    check(std::equal(pack.begin() + 3 * 4096, pack.begin() + 4 * 4096, pack.begin() + 24 * 4096),
          "Extra mod PNG layer");
}
void play(SDL_Window *w) {
    Rules r;
    r.mode = Flat;
    r.distance = 12;
    r.mobs = false;
    r.finish();
    Menu ui(r);
    ui.refresh();
    Canvas canvas(800, 450);
    auto key = [&](SDL_Scancode code) {
        SDL_Event event{};
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.scancode = code;
        return ui.event(event, canvas, w);
    };
    check(key(SDL_SCANCODE_TAB) == None && ui.page == 1, "Video tab");
    key(SDL_SCANCODE_RIGHT);
    check(r.distance == 16, "View distance control");
    check(key(SDL_SCANCODE_RETURN) == Start, "Enter world control");
    ui.page = 0;
    auto pack = loadPack(r.pack, r.tileSize);
    Gpu gpu(w, true, pack, r.tileSize);
    Options o;
    o.unsaved = true;
    o.pitch = -.8;
    Game g(r, gpu, o);
    auto ready = [&] {
        auto wait = Time::now();
        do {
            SDL_PumpEvents();
            g.prepare(o, false);
            check(Time::now() - wait < std::chrono::seconds(15), "Streaming deadline");
            if (!g.stream.complete())
                SDL_Delay(1);
        } while (!g.stream.complete() || !g.spawned);
    };
    auto frame = [&] {
        SDL_PumpEvents();
        Canvas c(800, 450);
        g.render(c, ui, o, 60, nullptr);
    };
    ready();
    frame();
    auto first = g.p.ray(g.query(), 6);
    check(first && first->block == Grass, "Pick populated terrain");
    for (int i = 0; i < 10; i++)
        g.tick({}, true, false, 1. / 60., o);
    ready();
    frame();
    check(g.stream.block(first->cell) == Air, "Mine terrain");
    auto rim = g.p.ray(g.query(), 6);
    check(rim && rim->previous == first->cell, "Point through removed block");
    g.slot = 8;
    g.tick({}, false, true, 1. / 60., o);
    ready();
    frame();
    check(g.stream.block(first->cell) == Torch, "Place torch");
    check(g.stream.lightSources.contains(first->cell), "Torch is indexed");
    // All four tiles sharing a corner must see a consistent edit, including
    // when an earlier snapshot is with the worker.
    Cell corner{0, 26, 0};
    g.stream.set(corner, Torch);
    check(!g.stream.complete() && g.stream.dirty.size() == 4, "Corner invalidation");
    g.prepare(o, false);
    for (int n = 0; n < 128; ++n)
        g.stream.set(corner, n % 2 ? Stone : Air);
    check(g.stream.block(corner) == Stone, "Latest edit immediately visible");
    check(!g.stream.lightSources.contains(corner), "Removed light not retained");
    ready();
    for (int x : {-N, 0})
        for (int z : {-N, 0})
            check(g.stream.loaded.at({x, z, 1}).patch->at(-x, -z).at(26) == Stone, "Stale halo snapshot");
    auto saved = g.stream.loaded.at({0, 0, 1}).patch;
    g.stream.set(corner, Air);
    ready();
    check(saved->at(0, 0).at(26) == Stone && g.stream.block(corner) == Air, "Mutated in-flight patch");
    // A tile can return before its obsolete edit mesh finishes.
    g.stream.set(corner, Brick);
    g.p.pos.x += 512;
    g.prepare(o, false);
    g.p.pos.x -= 512;
    ready();
    frame();
    check(g.stream.block(corner) == Brick, "Teleport lost pending edit");
    check(g.stream.stack(0, 0) && g.stream.stack(0, 0)->at(26) == Brick, "Wrong direct-mapped patch");
    // Exercise both halves of a 16-bit index-buffer split.
    std::vector<Vertex> split(4 * 16385, Vertex{0, 0, 0, ~0u, 255});
    gpu.uploadQuads(4, split);
    Push push{};
    push.vp = glm::mat4(1);
    push.params = {0, 256, 0, 1};
    Draw draw{4, {}};
    gpu.render(push, std::span(&draw, 1), {});
    gpu.erase(4);

    g.p.flying = true;
    g.p.pos.y += 5;
    for (int k = 0; k < 8; k++) {
        for (int i = 0; i < 32; ++i) {
            g.tick({0., 1., false, false, true}, false, false, .05, o);
            g.prepare(o, false);
        }
        ready();
        frame();
    }
    check(g.p.pos.z < -500, "Fly through multiple streamed regions");
    g.p.pos = g.start;
    ready();
    frame();
    check(g.stream.block(first->cell) == Torch, "Edit survives unloading and remeshing");
    check(g.stream.cacheHits > 0, "Return traversal did not reuse resident tiles");
    check(g.stream.cacheBytes <= g.stream.cacheLimit, "Inactive cache exceeded its budget");
    g.p.pos.x += 1024;
    ready();
    check(!g.stream.stack(0, 0), "Old player tile still active");
    g.stream.set(corner, Copper);
    g.p.pos.x -= 1024;
    ready();
    check(g.stream.block(corner) == Copper, "Offscreen edit lost on cache restore");
    ui.paused = true;
    frame();
    check(key(SDL_SCANCODE_ESCAPE) == Resume, "Resume game");
    r.distance = 4;
    r.quality = 2;
    ready();
    frame();
    check(g.stream.loaded.size() == g.stream.wanted.size(), "Changing view distance reclaims tiles");
    SDL_SetWindowSize(w, 960, 540);
    SDL_SyncWindow(w);
    frame();
    frame();
}
void testCompute(SDL_Window *window) {
    Rules r;
    r.finish();
    auto pack = loadPack(r.pack, r.tileSize);
    Gpu gpu(window, false, pack, r.tileSize);
    check(gpu.deviceIndex() >= 0, "Renderer has no GPU index");
    if (!gpu.description().contains("| FP64")) {
        std::cout << "No FP64 compute on selected adapter, skipping optional path\n";
        return;
    }
    auto compute = gpu.terrainDevice(gpu.deviceIndex());
    for (int mode : {Planet, Endless}) {
        r.mode = mode;
        r.seed = -374;
        r.scale = .1;
        Terrain world(r);
        Tile t{-1024, -80, 8};
        std::array<SurfacePoint, (N + 2) * (N + 2)> points;
        std::array<SurfaceResult, (N + 2) * (N + 2)> results;
        Stream::Grid columns;
        for (int z = -1; z <= N; ++z)
            for (int x = -1; x <= N; ++x) {
                int a = t.x + x * t.step, b = t.z + z * t.step;
                auto p = world.canonical({a, 0, b});
                D dir = world.frame.direction(p.x, p.z, world.circumference / tau);
                D v = r.round() ? dir * double(r.radius) : D(a, 19, b);
                points[(z + 1) * (N + 2) + x + 1] = {v.x, v.y, v.z, Frame::location(dir).x};
            }
        compute->generate(points, results, r.seed, r.scale, r.relief, mode == Endless);
        for (size_t i = 0; i < results.size(); ++i)
            columns[i] = {results[i].h, results[i].biome};
        Patch cpu(world, t, {}), accelerated(world, t, {}, columns);
        for (size_t i = 0; i < cpu.stacks.size(); ++i)
            check(cpu.stacks[i].base == accelerated.stacks[i].base &&
                      cpu.stacks[i].biome == accelerated.stacks[i].biome,
                  "GPU and CPU surface mismatch");
        check(triangulate(world, cpu).size() == triangulate(world, accelerated).size(),
              "GPU mesh changed geometry");
    }
}
int main(int argc, char **argv) {
    try {
        validateMesh();
        validateCoverage();
        if (argc == 1)
            return 0;
        check(std::string_view(argv[1]) == "--gpu", "Unknown test argument");
        check(SDL_Init(SDL_INIT_VIDEO), SDL_GetError());
        struct Quit {
            ~Quit() { SDL_Quit(); }
        } shutdown;
        std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(
            SDL_CreateWindow("Minkraft | Test", 800, 450, SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE),
            SDL_DestroyWindow);
        check(bool(window), SDL_GetError());
        play(window.get());
        testCompute(window.get());
        std::cout << "Vulkan gameplay integration passed\n";
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
