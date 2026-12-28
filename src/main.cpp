#include "game.hpp"
namespace mk {
Options parse(Rules &r, int argc, char **argv) {
    Options o;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto arg = [&]() {
            if (++i >= argc)
                throw std::runtime_error("Missing value for " + a);
            return std::string(argv[i]);
        };
        if (a == "--world") {
            auto value = arg();
            auto names = std::array<std::string, 4>{"planet", "earth", "flat", "endless"};
            r.mode = std::ranges::find(names, value) - names.begin();
            o.direct = true;
        } else if (a == "--seed")
            r.seed = std::stoi(arg());
        else if (a == "--lat")
            r.latitude = std::stod(arg());
        else if (a == "--lon")
            r.longitude = std::stod(arg());
        else if (a == "--distance")
            r.distance = std::stoi(arg());
        else if (a == "--quality")
            r.quality = std::stoi(arg());
        else if (a == "--width")
            r.width = std::stoi(arg());
        else if (a == "--height")
            r.height = std::stoi(arg());
        else if (a == "--style")
            r.style = std::stoi(arg());
        else if (a == "--pack")
            r.pack = arg();
        else if (a == "--tiles")
            r.tileSize = std::stoi(arg());
        else if (a == "--join") {
            r.host = arg();
            o.direct = true;
        } else if (a == "--port")
            r.port = std::stoi(arg());
        else if (a == "--name")
            r.name = arg();
        else if (a == "--no-vsync")
            r.vsync = false;
        else if (a == "--gpu")
            r.gpuIndex = std::stoi(arg());
        else if (a == "--dual")
            r.terrainGpu = -2;
        else if (a == "--terrain-gpu")
            r.terrainGpu = std::stoi(arg());
        else if (a == "--workers")
            r.workers = std::stoi(arg());
        else if (a == "--cache-mib")
            r.cacheMiB = std::stoi(arg());
        else if (a == "--uploads")
            r.uploads = std::stoi(arg());
        else if (a == "--list-gpus")
            o.listGpus = true;
        else if (a == "--stats")
            o.stats = true;
        else if (a == "--hide-ui")
            r.showHud = false;
        else if (a == "--demo")
            o.demo = true;
        else if (a == "--lift")
            o.lift = std::stod(arg());
        else if (a == "--pitch")
            o.pitch = glm::radians(std::stod(arg()));
        else if (a == "--yaw")
            o.yaw = glm::radians(std::stod(arg()));
        else if (a == "--seconds")
            o.seconds = std::stod(arg());
        else if (a == "--frames")
            o.frames = std::stoi(arg());
        else if (a == "--capture")
            o.capture = arg();
        else if (a == "--menu")
            o.menuShot = true;
        else if (a == "--config")
            r.read(arg());
        else if (a == "--help") {
            std::cout << "minkraft [--world planet|earth|flat|endless] [--seed N] [--lat DEG --lon DEG]\n"
                         "[--config FILE] [--style 0|1|2] [--join HOST --port PORT --name NAME]\n"
                         "[--list-gpus] [--gpu INDEX] [--terrain-gpu INDEX | --dual] [--workers N] "
                         "[--cache-mib MB] [--uploads N]\n"
                         "[--distance CHUNKS --quality 0|1|2 --tiles SIZE --pack DIR --no-vsync]\n"
                         "[--frames N --capture PATH.ppm --lift M --yaw DEG --pitch DEG --seconds N --stats "
                         "--hide-ui --demo --menu]\n";
            std::exit(0);
        } else
            throw std::runtime_error("Unknown flag: " + a);
    }
    if (!std::isfinite(o.lift) || o.lift < 0 || o.lift > 9000 || !std::isfinite(o.yaw) ||
        !std::isfinite(o.pitch) || std::abs(o.pitch) > 1.57 || !(o.seconds >= 0 && o.seconds < 1e10) ||
        o.frames < 0)
        throw std::runtime_error("Invalid capture or camera options");
    if (!o.capture.empty() && !o.frames)
        o.frames = 2;
    if (o.frames) {
        o.direct = !o.menuShot;
        o.unsaved = true;
    } else if (o.menuShot)
        o.direct = false;
    if (o.demo && !o.frames)
        throw std::runtime_error("--demo requires --frames or --capture");
    return o;
}
int run(SDL_Window *w, Rules &r, Options &o) {
    std::unique_ptr<Gpu> gpu;
    std::string currentPack;
    auto configure = [&] {
        auto id = r.pack + std::to_string(r.tileSize) + std::to_string(r.vsync);
        if (currentPack != id) {
            auto pack = loadPack(r.pack, r.tileSize, r.modTextures);
            gpu.reset();
            gpu = std::make_unique<Gpu>(w, r.vsync, pack, r.tileSize, o.frames > 0, r.gpuIndex);
            std::cout << "Renderer " << gpu->description() << "\n";
            currentPack = id;
        }
    };
    configure();
    Menu menu(r);
    menu.refresh();
    std::unique_ptr<Game> game;
    auto start = [&] {
        r.validate();
        r.playerColor = rgb(std::stoul(values(r.skin).at("color"), nullptr, 16));
        configure();
        game = std::make_unique<Game>(r, *gpu, o);
        SDL_SetWindowRelativeMouseMode(w, !o.frames);
    };
    if (o.direct)
        start();
    bool quit = false;
    std::string previewKey, photo;
    int frames = 0;
    double fps = 0, ms = 0;
    auto now = Time::now(), begin = now, ready = now;
    std::vector<double> samples, gpuSamples;
    Canvas c(1, 1);
    if (o.frames) {
        samples.reserve(std::min(100000, o.frames));
        gpuSamples.reserve(samples.capacity());
    }
    while (!quit) {
        auto t = Time::now();
        double elapsed = std::chrono::duration<double>(t - now).count();
        now = t;
        double dt = std::clamp(elapsed, .00001, .08);
        ms = ms == 0 ? dt : std::lerp(ms, dt, .07);
        fps = 1. / ms;
        int ww, hh;
        SDL_GetWindowSizeInPixels(w, &ww, &hh);
        if (c.w != ww || c.h != hh)
            c = Canvas(std::max(ww, 1), std::max(hh, 1));
        else
            c.vertices.clear();
        SDL_Event e;
        bool clickL = false, clickR = false;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) {
                quit = true;
                continue;
            }
            int key = e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat ? e.key.scancode : 0;
            if (key == SDL_SCANCODE_F11) {
                r.fullscreen = !r.fullscreen;
                SDL_SetWindowFullscreen(w, r.fullscreen);
            }
            if (key == SDL_SCANCODE_F2) {
                fs::create_directories("screenshots");
                photo = std::format("screenshots/{}.ppm",
                                    std::chrono::system_clock::now().time_since_epoch().count());
            }
            if (o.frames)
                continue;
            if (!game || menu.paused) {
                if (key == SDL_SCANCODE_F5 && menu.editing.empty())
                    menu.save();
                if (key == SDL_SCANCODE_F6 && !game && menu.editing.empty())
                    menu.recall();
                auto action = menu.event(e, c, w);
                menu.refresh();
                if (action == Exit)
                    quit = true;
                if (action == Start) {
                    if (r.mode == Real && (!fs::is_regular_file(r.cop) || !fs::is_regular_file(r.gebco))) {
                        menu.notice = "EARTH DATA MISSING";
                        continue;
                    }
                    const auto oldPack = currentPack;
                    start();
                    if (oldPack != currentPack)
                        previewKey.clear();
                    menu.notice.clear();
                }
                if (action == Leave) {
                    game->save();
                    game.reset();
                    menu.paused = false;
                    menu.page = menu.selected = 0;
                }
                if (action == Resume) {
                    menu.paused = false;
                    SDL_SetWindowRelativeMouseMode(w, true);
                }
                continue;
            }
            auto &g = *game;
            if (key == SDL_SCANCODE_ESCAPE || e.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
                menu.paused = true;
                menu.page = menu.selected = 0;
                SDL_SetWindowRelativeMouseMode(w, false);
                continue;
            }
            if (key == SDL_SCANCODE_F && r.style != Survival)
                g.p.flying = !g.p.flying;
            if (key == SDL_SCANCODE_F3)
                o.stats = !o.stats;
            if (key == SDL_SCANCODE_F1)
                r.showHud = !r.showHud;
            if (key >= SDL_SCANCODE_1 && key <= SDL_SCANCODE_9)
                g.slot = std::min((g.slot / 9) * 9, int(r.palette.size()) - 9) + key - SDL_SCANCODE_1;
            if (e.type == SDL_EVENT_MOUSE_WHEEL) {
                int n = int(r.palette.size());
                g.slot = (g.slot + n - (e.wheel.y > 0 ? 1 : -1)) % n;
            }
            if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                clickL |= e.button.button == SDL_BUTTON_LEFT;
                clickR |= e.button.button == SDL_BUTTON_RIGHT;
            }
            if (e.type == SDL_EVENT_MOUSE_MOTION) {
                g.p.yaw = std::remainder(g.p.yaw + glm::radians(r.sensitivity * e.motion.xrel), tau);
                g.p.pitch =
                    std::clamp(g.p.pitch - glm::radians(r.sensitivity * e.motion.yrel), -1.566, 1.566);
            }
        }
        if (quit)
            break;
        if ((SDL_GetWindowFlags(w) & SDL_WINDOW_MINIMIZED) && !o.frames) {
            if (game && game->client)
                game->prepare(o, false);
            SDL_Delay(50);
            continue;
        }
        bool count = !game;
        if (game) {
            auto keys = SDL_GetKeyboardState(nullptr);
            auto buttons = SDL_GetMouseState(nullptr, nullptr);
            game->prepare(o, !o.frames && !menu.paused && keys[SDL_SCANCODE_V]);
            if (game->spawned && !menu.paused) {
                Input input{double(keys[SDL_SCANCODE_D] - keys[SDL_SCANCODE_A]),
                            double(keys[SDL_SCANCODE_W] - keys[SDL_SCANCODE_S]), keys[SDL_SCANCODE_SPACE],
                            keys[SDL_SCANCODE_LSHIFT], keys[SDL_SCANCODE_LCTRL]};
                if (o.frames)
                    game->tick({}, false, false, 1. / 60., o);
                else
                    game->tick(input, clickL || (buttons & SDL_BUTTON_LMASK),
                               clickR || (buttons & SDL_BUTTON_RMASK), dt, o);
            }
            count = game->stream.complete() && game->spawned;
        }
        if (count && o.frames) {
            if (!frames)
                ready = Time::now();
            else
                samples.push_back(elapsed * 1000.);
            if (++frames == o.frames) {
                photo = o.capture;
                quit = true;
            }
        }
        const char *shot = photo.empty() ? nullptr : photo.c_str();
        if (!game || !game->spawned) {
            auto id = std::format("{} {} {} {} {}", r.mode, r.seed, r.radius, r.scale, r.relief);
            if (!game && previewKey != id) {
                gpu->uploadQuads(1, overview(r));
                previewKey = id;
            }
            menu.draw(c, bool(game));
            Draw globe{1, {}};
            gpu->render(menu.globe(c), std::span(&globe, previewKey.empty() ? 0 : 1), c.vertices, shot);
        } else
            game->render(c, menu, o, fps, shot);
        if (o.frames && frames >= 3 && gpu->lastGpuMs() > 0)
            gpuSamples.push_back(gpu->lastGpuMs());
        photo.clear();
        // Keep the static menu idle until input or a window event arrives.
        if (!o.frames && (!game || (menu.paused && !game->client && game->stream.complete())))
            SDL_WaitEventTimeout(nullptr, 100);
        if (o.frames && std::chrono::duration<double>(t - begin).count() > 90)
            throw std::runtime_error("Timed out while streaming");
    }
    if (game && !o.unsaved)
        game->save();
    if (o.frames) {
        std::ranges::sort(samples);
        std::cout << std::format("Ready {:.3f} s, {} frames, {} tiles",
                                 std::chrono::duration<double>(ready - begin).count(), frames,
                                 game ? game->stream.loaded.size() : 0);
        if (!samples.empty())
            std::cout << std::format(", median {:.2f} ms, p95 {:.2f} ms", samples[samples.size() / 2],
                                     samples[samples.size() * 95 / 100]);
        if (!gpuSamples.empty()) {
            std::ranges::sort(gpuSamples);
            std::cout << std::format(", GPU median {:.3f} ms", gpuSamples[gpuSamples.size() / 2]);
        }
        std::cout << '\n';
        if (game)
            std::cout << "Streaming workers " << game->stream.workerCount() << ", cache hits "
                      << game->stream.cacheHits << ", compute tiles " << game->stream.computeTiles
                      << ", indirect calls " << gpu->lastMdiCalls() << "\n";
        if (game && game->client)
            std::cout << "LAN: " << game->client->status() << '\n';
    }
    return 0;
}
} // namespace mk
int main(int argc, char **argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--version") {
            std::cout << "Minkraft " << MK_VERSION << "\n";
            return 0;
        }
        // Find assets next to a packaged binary or above an in-tree build.
        namespace fs = std::filesystem;
        auto dir = fs::canonical("/proc/self/exe").parent_path();
        while (!dir.empty() && dir != dir.root_path()) {
            if (fs::is_regular_file(dir / "settings.conf") && fs::is_regular_file(dir / "lang/en.ini")) {
                fs::current_path(dir);
                break;
            }
            dir = dir.parent_path();
        }
        mk::Rules r;
        r.read("settings.conf");
        auto o = mk::parse(r, argc, argv);
        r.finish();
        if (!SDL_Init(SDL_INIT_VIDEO))
            throw std::runtime_error(SDL_GetError());
        struct Quit {
            ~Quit() { SDL_Quit(); }
        } shutdown;
        if (o.listGpus) {
            std::cout << mk::Gpu::devices();
            return 0;
        }
        auto flags = SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | (r.fullscreen ? SDL_WINDOW_FULLSCREEN : 0);
        std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(
            SDL_CreateWindow("Minkraft", r.width, r.height, flags), SDL_DestroyWindow);
        if (!window)
            throw std::runtime_error(SDL_GetError());
        SDL_SetWindowMinimumSize(window.get(), 640, 360);
        return mk::run(window.get(), r, o);
    } catch (const std::exception &e) {
        std::cerr << "Minkraft: " << e.what() << '\n';
        return 1;
    }
}
