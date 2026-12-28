#include "game.hpp"
#include <stdexcept>
using namespace mk;
void check(bool pass, const char *message) {
    if (!pass)
        throw std::runtime_error(message);
}
void validateMesh() {
    Rules r;
    r.mode = Flat;
    r.finish();
    Terrain world(r);
    Patch p(world, {0, 0, 1}, {});
    Mesh baseline = triangulate(world, p);
    check(baseline.size() == N * 6, "Flat top should merge across entire rows");
    const V normals[] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    Patch changed(world, {0, 0, 1},
                  {{{1, r.flatHeight, 1}, Air}, {{2, r.flatHeight + 1, 2}, Torch}, {{6, Top, 3}, Snow}});
    auto mesh = triangulate(world, changed);
    std::array<int, 6> faces{};
    for (size_t i = 0; i < mesh.size(); i += 3) {
        auto get = [&](size_t j) {
            auto v = mesh.at(i + j);
            return V(v.x, v.y, v.z);
        };
        auto n = glm::cross(get(1) - get(0), get(2) - get(0));
        int face = (mesh[i].info >> 8) & 7;
        check(face < 6 && glm::dot(n, normals[face]) > 0, "Reversed or degenerate triangle");
        faces[face]++;
        check(mesh[i].info == mesh[i + 1].info && mesh[i].info == mesh[i + 2].info,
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
int main(int argc, char **argv) {
    try {
        validateMesh();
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
        std::cout << "Vulkan gameplay integration passed\n";
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
