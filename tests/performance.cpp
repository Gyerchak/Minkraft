// Fixed workloads. No saves, network access or changes to the game settings.
#include "game.hpp"
#include <numeric>
#include <thread>

using namespace mk;
namespace {
double elapsed(Time::time_point t) {
    return std::chrono::duration<double, std::milli>(Time::now() - t).count();
}
void report(std::string_view name, std::vector<double> samples, double scale = 1) {
    std::ranges::sort(samples);
    double avg = std::accumulate(samples.begin(), samples.end(), 0.) / samples.size();
    std::cout << std::format("{} mean={:.4f} median={:.4f} p95={:.4f} ms n={}\n", name, avg * scale,
                             samples[samples.size() / 2] * scale, samples[samples.size() * 95 / 100] * scale,
                             samples.size());
}
void terrain(const Rules &r) {
    Terrain world(r);
    const auto tiles = layout(8, 8, r);
    std::vector<double> cost;
    size_t vertices = 0;
    for (int pass = 0; pass < 4; ++pass) {
        auto t = Time::now();
        vertices = 0;
        for (auto tile : tiles) {
            Patch p(world, tile, {});
            vertices += triangulate(world, p).size();
        }
        if (pass)
            cost.push_back(elapsed(t));
    }
    std::cout << "tiles=" << tiles.size() << " terrain_vertex_bytes=" << vertices * sizeof(Vertex) << "\n";
    report("build_all_single_thread", cost);
}
void gameplay(const Rules &config, Gpu &gpu, std::string shot, int count) {
    auto r = config;
    Options o;
    o.unsaved = true;
    Menu menu(r);
    menu.refresh();
    Game game(r, gpu, o);
    auto &stream = game.stream;
    auto settle = [&] {
        auto start = Time::now();
        do {
            game.prepare(o, false);
            if (!stream.complete())
                std::this_thread::yield();
            if (elapsed(start) > 30000)
                throw std::runtime_error("Tile deadline");
        } while (!stream.complete() || !game.spawned);
    };
    auto start = Time::now();
    settle();
    std::cout << "initial_stream_ms=" << elapsed(start) << "\n";
    auto home = game.p.pos;
    auto frame = [&](const char *path = nullptr) {
        SDL_PumpEvents();
        Canvas ui(r.width, r.height);
        game.prepare(o, false);
        game.tick({}, false, false, 1. / 60., o);
        game.render(ui, menu, o, 0, path);
    };
    for (int i = 0; i < (count > 1000 ? 500 : 60); ++i)
        frame();
    if (!shot.empty())
        frame(shot.c_str());
    std::vector<double> frames, gpuTime, vis, walk, edit, bursts;
    frames.reserve(count);
    gpuTime.reserve(count);
    for (int i = 0; i < count; ++i) {
        start = Time::now();
        frame();
        frames.push_back(elapsed(start));
        if (gpu.lastGpuMs() > 0)
            gpuTime.push_back(gpu.lastGpuMs());
    }
    std::cout << "mdi_calls=" << gpu.lastMdiCalls() << "\n";
    report("uncapped_frame", frames);
    if (!gpuTime.empty())
        report("gpu", gpuTime);
    size_t sum = 0;
    auto projection = glm::perspectiveRH_ZO(glm::radians(float(r.fov)), 16.f / 9, .06f, 3000.f);
    for (int i = 0; i < 20; ++i) {
        start = Time::now();
        for (int j = 0; j < 100; ++j) {
            game.p.yaw = tau * j / 100;
            auto vp = projection * glm::lookAtRH(V{}, V(game.p.front()), V(0, 1, 0));
            auto draws = stream.visible(game.p.eyes(), vp);
            sum += draws.size();
        }
        vis.push_back(elapsed(start));
    }
    std::cout << "draw_checksum=" << sum << "\n";
    report("visibility", vis, .01);
    for (int i = 0; i < 24; ++i) {
        game.p.pos.z -= 32;
        start = Time::now();
        settle();
        walk.push_back(elapsed(start));
        SDL_PumpEvents();
    }
    report("stream_32m", walk);
    std::vector<double> back;
    for (int i = 1; i <= 24; i++) {
        game.p.pos = home;
        game.p.pos.z -= (24 - i) * 32;
        start = Time::now();
        settle();
        back.push_back(elapsed(start));
        SDL_PumpEvents();
    }
    report("return_32m", back);
    std::cout << "cache_hits=" << stream.cacheHits << " compute_tiles=" << stream.computeTiles
              << " workers=" << stream.workerCount() << "\n";
    int y = stream.floor(6, 6) + 2;
    for (int i = 0; i < 40; ++i) {
        start = Time::now();
        stream.set({6, y, 6}, i % 2 ? Air : Brick);
        settle();
        edit.push_back(elapsed(start));
        if (stream.stack(6, 6)->at(y) != (i % 2 ? Air : Brick))
            throw std::runtime_error("Stale block edit");
    }
    report("one_edit", edit);
    for (int i = 0; i < 15; ++i) {
        start = Time::now();
        for (int j = 0; j < 64; ++j)
            stream.set({8 + j % 8, y, 8 + j / 8}, i % 2 ? Air : Brick);
        settle();
        bursts.push_back(elapsed(start));
        if (stream.stack(15, 15)->at(y) != (i % 2 ? Air : Brick))
            throw std::runtime_error("Stale batch");
    }
    report("burst_64", bursts);
}
} // namespace
int main(int argc, char **argv) {
    try {
        Rules r;
        if (argc > 1)
            r.mode = std::stoi(argv[1]);
        if (argc > 2)
            r.distance = std::stoi(argv[2]);
        if (argc > 5)
            r.quality = std::stoi(argv[5]);
        if (argc > 6)
            r.terrainGpu = std::stoi(argv[6]);
        if (argc > 7)
            r.cacheMiB = std::stoi(argv[7]);
        if (argc > 8)
            r.workers = std::stoi(argv[8]);
        r.vsync = false;
        r.finish();
        std::cout << "mode=" << modes.at(r.mode) << " distance=" << r.distance << " seed=" << r.seed << "\n";
        terrain(r);
        if (!SDL_Init(SDL_INIT_VIDEO))
            throw std::runtime_error(SDL_GetError());
        struct Quit {
            ~Quit() { SDL_Quit(); }
        } shutdown;
        std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(
            SDL_CreateWindow("Minkraft | Performance", r.width, r.height, SDL_WINDOW_VULKAN),
            SDL_DestroyWindow);
        if (!window)
            throw std::runtime_error(SDL_GetError());
        auto pack = loadPack(r.pack, r.tileSize);
        Gpu gpu(window.get(), false, pack, r.tileSize, true);
        auto count = argc > 4 ? std::stoi(argv[4]) : 750;
        if (count < 1 || count > 1000000)
            throw std::runtime_error("Expected 1..1000000 samples");
        gameplay(r, gpu, argc > 3 ? argv[3] : "", count);
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
