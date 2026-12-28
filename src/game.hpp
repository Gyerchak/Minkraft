#pragma once
#include "art/art.hpp"
#include "life/life.hpp"
#include "net/net.hpp"
#include "net/voice.hpp"
#include "physics/movement.hpp"
#include "ui.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <fstream>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <iomanip>
#include <iostream>
#include <numbers>
#include <utility>
namespace mk {
namespace fs = std::filesystem;
using Time = std::chrono::steady_clock;
constexpr double tau = 2 * std::numbers::pi;
struct Options {
    bool listGpus = false, direct = false, stats = false, menuShot = false, unsaved = false, demo = false;
    int frames = 0;
    double lift = 0, yaw = 0, pitch = -.12, seconds = 0;
    std::string capture;
};
struct Game {
    Rules &r;
    Gpu &gpu;
    fs::path file;
    Stream stream;
    Life life;
    Player p;
    std::unique_ptr<Client> client;
    Voice voice;
    std::array<int, 35> stock{};
    int hp = 20, slot = 0;
    double seconds = 0, lastSave = 0, place = 0, mine = 0, swing = 0;
    std::optional<Hit> hit;
    bool spawned = false, dirty = false, restored = false;
    std::vector<Actor> others;
    std::vector<Draw> frameDraws;
    Mesh actors;
    struct HudState {
        int width, height, biome, y, slot, hp, count, hour, minute, season;
        bool flying;
        std::string language;
        bool operator==(const HudState &) const = default;
    };
    std::optional<HudState> hud;
    std::vector<glm::vec4> lights;
    D lightEye{};
    uint64_t previousLights = UINT64_MAX;
    D start{};
    Game(Rules &rules, Gpu &g, const Options &o)
        : r(rules), gpu(g), file("saves/" + r.key()),
          stream(r, g, o.unsaved || !r.host.empty() ? Edits{} : loadEdits(file.string() + ".blocks", r)),
          life(r.seed) {
        seconds = o.seconds;
        p.pitch = o.pitch;
        p.yaw = o.yaw;
        stock[Torch] = 12;
        stock[Planks] = 24;
        stock[Grass] = 8;
        if (!r.host.empty())
            client = std::make_unique<Client>(r.host, r.port, r.name, r.playerColor, r.key(),
                                              values(r.skin)["face"]);
        else if (!o.unsaved) {
            fs::create_directories("saves");
            std::ifstream in(stateName());
            if (in) {
                if (!(in >> p.pos.x >> p.pos.y >> p.pos.z >> p.yaw >> p.pitch >> seconds >> hp >> p.flying) ||
                    !(std::abs(p.pos.x) < 1e9 && std::abs(p.pos.z) < 1e9 && p.pos.y > Bottom &&
                      p.pos.y <= 9090 && std::abs(p.pitch) < 1.58 && seconds >= 0 && seconds < 1e10 &&
                      hp > 0 && hp <= 20))
                    throw std::runtime_error("Invalid saved player");
                for (int &n : stock)
                    if (!(in >> n) || n < 0 || n > 1000000000)
                        throw std::runtime_error("Invalid saved inventory");
                restored = true;
            }
        }
        std::cout << "World " << modes[r.mode] << " seed " << r.seed << " key " << r.key() << "\n";
    }
    std::string stateName() const { return file.string() + "-" + std::to_string(r.style) + ".player"; }
    void save() {
        if (client || !spawned)
            return;
        if (dirty)
            saveEdits(file.string() + ".blocks", stream.edits);
        auto tmp = stateName() + ".tmp";
        std::ofstream out(tmp);
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out << std::setprecision(17) << p.pos.x << ' ' << p.pos.y << ' ' << p.pos.z << ' ' << p.yaw << ' '
            << p.pitch << ' ' << seconds << ' ' << hp << ' ' << p.flying;
        for (int n : stock)
            out << ' ' << n;
        out << '\n';
        out.close();
        fs::rename(tmp, stateName());
        dirty = false;
        lastSave = seconds;
    }
    void edit(Cell c, int b) {
        if (client) {
            auto a = stream.world.canonical(c);
            client->edit({a.x, a.y, a.z, b});
        } else {
            stream.set(c, b);
            dirty = true;
        }
    }
    Query query() {
        return [this](Cell c) { return stream.block(c); };
    }
    void prepare(const Options &o, bool talking) {
        stream.update(p.pos, r);
        if (client) {
            client->tick(p.pos.x, p.pos.y, p.pos.z, p.yaw);
            for (auto change : client->receive())
                stream.set({change.x, change.y, change.z}, change.block);
            voice.tick(*client, talking, r.voice == 2, r.voice != 0);
            seconds = client->seconds();
            others.clear();
            for (auto &peer : client->peers())
                others.push_back({{peer.x, peer.y, peer.z}, peer.yaw, peer.color, peer.face});
        }
        if (spawned)
            return;
        int x = int(floor(p.pos.x)), z = int(floor(p.pos.z));
        auto stack = stream.stack(x, z);
        if (!stack || (stream.world.inside(x - 1, z - 1) && !stream.stack(x - 1, z - 1)) ||
            (stream.world.inside(x + 1, z + 1) && !stream.stack(x + 1, z + 1)))
            return;
        if (!restored || (stream.block({x, int(floor(p.pos.y + .01)), z}) > Air &&
                          stream.block({x, int(floor(p.pos.y + .01)), z}) != Water)) {
            int top = stack->runs.empty() ? Bottom : stack->runs.back().hi;
            p.pos.y = std::min(9090., top + 1. + o.lift);
            p.flying = o.lift > 0 || (top < 0 && r.style == Creative);
        }
        start = p.pos;
        spawned = true;
        lastSave = seconds;
        if (o.demo && !client) {
            p.flying = true;
            for (int i = -2; i <= 2; ++i) {
                int h = stream.floor(x + i, z - 4);
                if (h >= 0)
                    stream.set({x + i, h + 1, z - 4}, i % 2 == 0 ? Torch : Brick);
            }
        }
    }
    void tick(Input move, bool left, bool right, double dt, const Options &o) {
        if (client && !client->ready())
            return;
        if (!client)
            seconds += dt;
        p.move(move, dt, query());
        auto prior = hit;
        hit = p.ray(query(), r.reach);
        if (!hit || !prior || hit->cell != prior->cell || !left)
            mine = 0;
        place = right ? std::max(0., place - dt) : 0;
        swing = std::max(0., swing - dt);
        if (r.mobs) {
            life.step(
                dt, p.pos,
                [this](int x, int z) {
                    auto column = stream.stack(x, z);
                    if (!column)
                        return -2000;
                    int h = column->floor();
                    auto top = column->at(h + 1);
                    return top == Log || top == Leaves ? -2000 : h;
                },
                r.peaceful || r.style == Explorer);
            int damage = life.damage();
            if (r.style == Survival)
                hp -= damage;
            if (hp <= 0) {
                p.pos = start;
                p.vy = 0;
                hp = 20;
                spawned = false;
                restored = false;
                return;
            }
            if (left && swing <= 0 && life.hit(p.eyes(), p.front(), hit ? hit->distance : r.reach)) {
                swing = .34;
                mine = 0;
            }
        }
        if (hit && left && swing <= 0 && hit->block != Bedrock) {
            int b = hit->block;
            mine += dt / (r.style == Creative ? .14 : r.breakTime * r.mat[b].hardness);
            if (mine >= 1) {
                if (r.style == Survival && b < 32)
                    ++stock[b];
                edit(hit->cell, Air);
                mine = 0;
                hit = {};
                swing = .06;
            }
        } else if (hit && right && place <= 0) {
            auto c = hit->previous;
            int b = r.palette[slot], old = stream.block(c);
            if ((old == Air || old == Water) && c.y > Bottom && c.y <= Top && !p.overlaps(c) &&
                (r.style != Survival || stock[b] > 0)) {
                edit(c, b);
                if (r.style == Survival)
                    --stock[b];
                place = r.placeDelay;
            }
        }
        if (!o.unsaved && !client && seconds - lastSave > 30)
            save();
    }
    void render(Canvas &c, Menu &menu, const Options &o, double fps, const char *shot) {
        auto clock = daylight(r, seconds);
        D eye = p.eyes();
        auto projection =
            glm::perspectiveRH_ZO(glm::radians(float(r.fov)), c.w / c.h, float(r.distance * 18 + 1500), .06f);
        projection[1][1] *= -1;
        Push push{};
        push.vp = projection * glm::lookAtRH(V{}, V(p.front()), V(0, 1, 0));
        push.offset.w = clock.season == 2 ? -1 : clock.winter;
        double angle = (clock.day - .25) * tau;
        push.sun = glm::vec4(glm::normalize(V(cos(angle), sin(angle), -.35)), clock.light);
        auto water = stream.block({int(floor(eye.x)), int(floor(eye.y)), int(floor(eye.z))}) == Water;
        push.params = {fmod(seconds, 10000.), r.distance * 15, r.round() ? r.radius : 0,
                       water ? -1 : int(r.clouds)};
        push.extra.w = -2;
        if (hit) {
            auto p = hit->cell;
            push.extra = glm::vec4(V(D(p.x + .5, p.y + .5, p.z + .5) - eye),
                                   mine > 0 ? std::min(7.f, float(int(mine * 8))) : -1.f);
        }
        auto tiles = stream.visible(eye, push.vp);
        auto &draws = frameDraws;
        draws.reserve(tiles.size() + 1);
        draws.assign(tiles.begin(), tiles.end());
        if (previousLights != stream.lightVersion || eye != lightEye) {
            previousLights = stream.lightVersion;
            lightEye = eye;
            lights.clear();
            const auto &sources = stream.lightSources;
            if (!sources.empty()) {
                int ex = int(eye.x), ez = int(eye.z);
                bool wraps = stream.world.canonical({ex - 40, 0, ez - 40}) != Cell{ex - 40, 0, ez - 40} ||
                             stream.world.canonical({ex + 40, 0, ez + 40}) != Cell{ex + 40, 0, ez + 40};
                auto start = wraps ? sources.begin() : sources.lower_bound({ex - 40, INT_MIN, INT_MIN});
                for (auto it = start; it != sources.end() && (wraps || it->first.x < ex + 40); ++it) {
                    Cell a = wraps ? stream.world.nearby(it->first, ex, ez) : it->first;
                    V rel = D(a.x + .5, a.y + .84, a.z + .5) - eye;
                    if (glm::dot(rel, rel) < 1600)
                        lights.emplace_back(rel, r.mat[it->second].light);
                }
                std::ranges::partial_sort(lights, lights.begin() + std::min<size_t>(16, lights.size()), {},
                                          [](glm::vec4 v) { return glm::dot(V(v), V(v)); });
            }
            gpu.lights(lights);
        }
        life.drawVisible(actors, eye, others, push.vp);
        if (!actors.empty()) {
            gpu.upload(2, actors);
            draws.push_back({2, {}});
        }
        int x = int(floor(p.pos.x)), z = int(floor(p.pos.z));
        auto stack = stream.stack(x, z);
        if (menu.paused) {
            c.rect(0, 0, 1280, 720, rgb(0x05101b, 210));
            menu.draw(c);
        } else if (r.showHud) {
            // The common HUD only changes at a clock tick, a resize or a change
            // of player state. Keep its GPU range alive between such events.
            bool reuse = !client && !o.stats && stream.complete();
            if (reuse) {
                HudState current{int(c.w),
                                 int(c.h),
                                 stack ? stack->biome : -1,
                                 int(floor(p.pos.y)),
                                 slot,
                                 hp,
                                 stock[r.palette[slot]],
                                 clock.hour,
                                 clock.minute,
                                 clock.season,
                                 p.flying,
                                 r.language};
                if (hud == current) {
                    gpu.render(push, draws, {}, shot, 3);
                    return;
                }
                hud = std::move(current);
            }
            std::string biome = stack ? stream.world.biomes[stack->biome].name : "...";
            if (r.language != "en") {
                auto split = biome.find(' ');
                if (split != biome.npos)
                    biome = menu.tr(biome.substr(0, split)) + " " + menu.tr(biome.substr(split + 1));
                else
                    biome = menu.tr(biome);
            }
            statusbar(c, menu, clock, biome, int(floor(p.pos.y)), slot, hp, stock[r.palette[slot]], p.flying);
            if (reuse) {
                gpu.upload(3, c.vertices);
                gpu.render(push, draws, {}, shot, 3);
                return;
            }
            if (!stream.complete())
                c.text(30, 99,
                       std::format("{} / {}", stream.wanted.size() - stream.pending.size(),
                                   stream.wanted.size()),
                       1.5, ivory);
            if (client) {
                c.rect(24, 125, 535, 54, plate);
                c.text(36, 135, client->status().substr(0, 40), 2, mint);
                c.text(36, 158,
                       std::format("{}   /   {} ONLINE", voice.status().substr(0, 30), others.size() + 1),
                       1.6);
            }
            if (o.stats) {
                c.rect(24, 193, 455, 85, plate);
                c.text(
                    37, 205,
                    std::format("{:.0f} FPS   {} DRAWS   {} TILES", fps, draws.size(), stream.loaded.size()),
                    2, mint);
                c.text(37, 232, std::format("X {}   Y {}   Z {}", x, int(p.pos.y), z), 2);
                auto loc = Frame::location(
                    stream.world.frame.direction(p.pos.x, p.pos.z, stream.world.circumference / tau));
                c.text(37, 257,
                       r.round() ? std::format("{:.5f}   {:.5f}", loc.x, loc.y)
                                 : std::format("SEED {}", r.seed),
                       2);
            }
        }
        gpu.render(push, draws, c.vertices, shot);
    }
};
} // namespace mk
