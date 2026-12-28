#include "mesh.hpp"
#include <algorithm>
#include <climits>
#include <cmath>
#include <fstream>
#include <iostream>
#include <numbers>
#include <utility>
namespace mk {
namespace {
constexpr V vx{1, 0, 0}, vy{0, 1, 0}, vz{0, 0, 1};
void quad(Mesh &dst, V p, V a, V b, uint32_t color, uint32_t info) {
    auto put = [&](V v) { dst.push_back({v.x, v.y, v.z, color, info}); };
    put(p);
    put(p + a);
    put(p + a + b);
    put(p + b);
}
uint32_t multiply(uint32_t c, int s) {
    return 0xff000000 | ((c & 255) * s >> 8) | ((((c >> 8) & 255) * s >> 8) << 8) |
           ((((c >> 16) & 255) * s >> 8) << 16);
}
void cuboid(Mesh &dst, V p, V size, uint32_t c, uint32_t tile) {
    V x = vx * size, y = vy * size, z = vz * size;
    quad(dst, p + x, y, z, c, tile);
    quad(dst, p, z, y, c, tile | 256);
    quad(dst, p + y, z, x, c, tile | 512);
    quad(dst, p, x, z, c, tile | 768);
    quad(dst, p + z, x, y, c, tile | 1024);
    quad(dst, p, y, x, c, tile | 1280);
}
struct Surface {
    int y = -9999;
    int tex = 0;
    uint32_t color = 0;
    bool operator==(const Surface &) const = default;
};
} // namespace
Mesh triangulate(const Terrain &world, Patch &p) {
    Mesh out;
    auto t = p.t;
    int s = t.step;
    out.reserve(world.r.mode == Flat ? 32 : (s == 1 ? 8192 : 4096));
    auto &mat = world.r.mat;
    const int dx[] = {1, -1, 0, 0}, dz[] = {0, 0, 1, -1};
    // Bound the deviation when a strip becomes a longer chord of the planet.
    const int spanLimit = world.r.round() ? int(std::sqrt(world.r.radius * .004)) : N * s;
    // Sealed columns hide every face through the first solid band, including
    // the vast majority of the ground below grass, ocean floors and caves.
    const bool simple = s > 1 && world.inside(t.x - s, t.z - s) && world.inside(t.x + N * s, t.z + N * s);
    std::array<int, (N + 2) * (N + 2)> sealed;
    if (!simple)
        for (size_t i = 0; i < sealed.size(); ++i) {
            int hi = Bottom - 1;
            for (auto run : p.stacks[i].runs) {
                if (run.lo != hi + 1 || run.b == Water || run.b == Torch)
                    break;
                hi = run.hi;
            }
            sealed[i] = hi;
        }
    // A row can extend a previous rectangle only if its whole horizontal
    // footprint, material, shading and height agree. Store indices so vector
    // growth never invalidates a candidate.
    std::array<size_t, N> topEnds{};
    std::array<size_t, 4 * N * 8> wallEnds{};
    auto wall = [&](int k, V o, float height, uint32_t color, uint32_t tile) {
        const int face[] = {0, 1, 4, 5};
        const uint32_t info = tile | (face[k] << 8);
        const bool alongZ = k < 2;
        const int plane = alongZ ? int(o.x) : int(o.z);
        const int coord = alongZ ? int(o.z) : int(o.x);
        auto &next = wallEnds[(k * N + plane / s) * 8 + (int(o.y) & 7)];
        if (next) {
            auto *q = out.data() + next - 4;
            if (q[0].y == o.y && q[2].y == o.y + height && q[0].info == info && q[0].color == color &&
                (alongZ ? q[2].z : q[2].x) == coord && coord + s - (alongZ ? q[0].z : q[0].x) <= spanLimit) {
                if (alongZ)
                    q[k == 0 ? 3 : 1].z = q[2].z = coord + s;
                else
                    q[k == 2 ? 1 : 3].x = q[2].x = coord + s;
                return;
            }
        }
        V u = vx * float(s), v = vz * float(s), h = vy * height;
        if (k == 0)
            quad(out, o + u, h, v, color, info);
        else if (k == 1)
            quad(out, o, v, h, color, info);
        else if (k == 2)
            quad(out, o + v, u, h, color, info);
        else
            quad(out, o, h, u, color, info);
        next = out.size();
    };
    for (int z = 0; z < N; z++) {
        Surface prev;
        int begin = 0;
        auto finish = [&](int x) {
            if (prev.y == -9999)
                return;
            auto &next = topEnds[begin];
            uint32_t info = prev.tex | 512;
            if (next) {
                auto *q = out.data() + next - 4;
                if (q[0].y == prev.y && q[0].info == info && q[0].color == prev.color && q[2].x == x * s &&
                    q[2].z == z * s && (z + 1) * s - q[0].z <= spanLimit) {
                    q[1].z = q[2].z = (z + 1) * s;
                    return;
                }
            }
            quad(out, {float(begin * s), float(prev.y), float(z * s)}, vz * float(s),
                 vx * float((x - begin) * s), prev.color, info);
            next = out.size();
        };
        for (int x = 0; x <= N; x++) {
            if (x == N) {
                finish(x);
                break;
            }
            auto &col = p.at(x, z);
            V pos(x * s, 0, z * s);
            Surface cur;
            if (simple) {
                // Coarse interiors contain a solid band and possibly water. No
                // caves, placed blocks or gaps need an interval sweep here.
                const auto &biome = world.biomes[col.biome];
                const int cover = biome.cover;
                const int tile = mat[cover].tile;
                const uint32_t color = cover == Grass ? biome.color : mat[cover].color;
                cur = {col.base + 1, tile, color};
                if (col.base < -1) {
                    quad(out, pos + vy * float(col.base + 1), vz * float(s), vx * float(s), color,
                         tile | 512);
                    cur = {0, mat[Water].tile, mat[Water].color};
                }
                for (int k = 0; k < 4; ++k) {
                    int bottom = p.at(x + dx[k], z + dz[k]).base + 1;
                    if (bottom <= col.base)
                        wall(k, pos + vy * float(bottom), float(col.base + 1 - bottom), multiply(color, 223),
                             tile);
                }
            } else {
                auto center = sealed.data() + (z + 1) * (N + 2) + x + 1;
                const int occlusion[] = {center[1], center[-1], center[N + 2], center[-N - 2]};
                int buried = std::min({*center - 1, occlusion[0], occlusion[1], occlusion[2], occlusion[3]});
                for (auto a : col.runs) {
                    if (a.hi <= buried)
                        continue;
                    auto ore = [&](int b, int y) {
                        return !a.placed && b == Stone && s == 1 && y < col.base - 2
                                   ? world.mineral(t.x + x, y, t.z + z)
                                   : b;
                    };
                    if (a.b == Torch) {
                        auto center = pos + V(.42, a.lo, .42);
                        cuboid(out, center, {.16, .68, .16}, ~0u, 6);
                        cuboid(out, center + V(-.035, .68, -.035), {.23, .22, .23}, rgb(0xffda73), 253);
                        continue;
                    }
                    int above = col.at(a.hi + 1), below = col.at(a.lo - 1);
                    auto color = [&](int b) {
                        return b == Grass ? world.biomes[col.biome].color : mat[b].color;
                    };
                    if (above == Air || above == Torch || (above == Water && a.b != Water)) {
                        int b = ore(a.b, a.hi);
                        int tile = b == Log ? 7 : mat[b].tile;
                        int shade = 256;
                        if (s == 1 && b != Water)
                            for (int k = 0; k < 4; k++) {
                                auto v = p.at(x + dx[k], z + dz[k]).at(a.hi + 1);
                                if (v && v != Torch && v != Water)
                                    shade -= 19;
                            }
                        if (a.hi < col.base - 3)
                            shade /= 3;
                        if (a.hi == col.base && s == 1) {
                            int canopy = 0;
                            for (auto run : col.runs)
                                if (run.b == Leaves && run.lo > a.hi)
                                    canopy++;
                            shade -= std::min(canopy, 1) * 46;
                        }
                        auto c = multiply(color(b), shade);
                        if (cur.y != -9999)
                            quad(out, pos + vy * float(cur.y), vz * float(s), vx * float(s), cur.color,
                                 cur.tex | 512);
                        cur = {a.hi + 1, tile, c};
                    }
                    if (a.lo > Bottom && (below == Air || below == Torch || below == Water)) {
                        auto b = ore(a.b, a.lo);
                        quad(out, pos + vy * float(a.lo), vx * float(s), vz * float(s),
                             multiply(color(b), 195),
                             (b == Grass ? 2
                              : b == Log ? 7
                                         : mat[b].tile) |
                                 768);
                    }
                    for (int k = 0; k < 4; k++) {
                        if (a.hi <= occlusion[k])
                            continue;
                        auto &adj = p.at(x + dx[k], z + dz[k]);
                        auto emitSide = [&](int lo, int hi, int b) {
                            auto c = color(b);
                            int tile = b == Grass ? 1 : b == Snow ? 12 : mat[b].tile;
                            if (s > 1 && a.b != Water && hi >= col.base - 4) {
                                int cover = world.biomes[col.biome].cover;
                                tile = mat[cover].tile;
                                c = multiply(color(cover), 223);
                            }
                            if (hi < col.base - 3 && s == 1)
                                c = multiply(c, 115);
                            wall(k, pos + vy * float(lo), hi + 1 - lo, c, tile);
                        };
                        auto side = [&](int lo, int hi) {
                            if (lo > hi)
                                return;
                            if (a.b != Stone || a.placed || s > 1 || adj.runs.empty()) {
                                emitSide(lo, hi, ore(a.b, hi));
                                return;
                            }
                            // Merge the exposed vertical band only while the mineral stays the same.
                            int b = ore(a.b, lo);
                            for (int y = lo + 1; y <= hi; y++) {
                                int next = ore(a.b, y);
                                if (next != b) {
                                    emitSide(lo, y - 1, b);
                                    lo = y;
                                    b = next;
                                }
                            }
                            emitSide(lo, hi, b);
                        };
                        int y = std::max(int(a.lo), occlusion[k] + 1);
                        for (auto n : adj.runs) {
                            if (n.hi < y || n.b == Torch || (n.b == Water && a.b != Water))
                                continue;
                            if (n.lo > a.hi)
                                break;
                            side(y, n.lo - 1);
                            y = std::max(y, n.hi + 1);
                            if (y > a.hi)
                                break;
                        }
                        side(y, a.hi);
                    }
                }
            }
            if (cur != prev) {
                finish(x);
                begin = x;
                prev = cur;
            }
            // Close T-junctions where neighbouring tiles change sampling rate.
            if (cur.y != -9999) {
                auto skirt = [&](int k) {
                    float depth = std::max(16, 12 * s);
                    int cut = cur.y;
                    if (simple)
                        cut = std::min(cut, std::max(0, p.at(x + dx[k], z + dz[k]).base + 1));
                    if (cut > cur.y - depth)
                        wall(k, pos + vy * float(cur.y - depth), depth - (cur.y - cut),
                             cur.tex == 5 ? ~0u : rgb(0xbba898), cur.tex == 5 ? 5 : 3);
                };
                if (s > 1) {
                    if (x == N - 1)
                        skirt(0);
                    if (!x)
                        skirt(1);
                    if (z == N - 1)
                        skirt(2);
                    if (!z)
                        skirt(3);
                }
            }
        }
    }
    // Coarse crowns use the same positions as their voxel equivalents.
    if (s == 2) {
        for (auto tree : world.trees(t.x, t.z, N * s)) {
            if (!t.contains(tree.x, tree.z))
                continue;
            int x = tree.x - t.x, z = tree.z - t.z;
            int y = p.at(x / s, z / s).base + 1;
            cuboid(out, V(x, y, z), {1, tree.length, 1}, ~0u, 6);
            cuboid(out, V(x - 1, y + tree.length - 2, z - 1), {3, 4, 3}, ~0u, 8);
        }
    }
    return out;
}
Mesh overview(const Rules &r) {
    Terrain gen(r, true);
    std::vector<int> heights;
    if (r.mode == Real) {
        std::ifstream in("local/overview.txt");
        int h;
        while (in >> h)
            heights.push_back(h);
        if (heights.size() != 720 * 360)
            heights.clear();
    }
    Mesh mesh;
    if (!r.round()) {
        // Isometric relief sample for the two planar maps.
        const int h0 = gen.column(0, 0).h;
        mesh.reserve(30 * 30 * 48);
        for (int z = -15; z < 15; ++z)
            for (int x = -15; x < 15; ++x) {
                int h = gen.column(x * 8, z * 8).h;
                float y = std::clamp(float(h - h0) / 100, -.4f, .55f);
                float scale = .044f;
                uint32_t color = h < 0 ? rgb(0x399ad1) : rgb((x + z) % 2 ? 0x87ce87 : 0x79be75);
                V a{x * scale, -.25f, z * scale};
                float height = .36f + y * .7f;
                cuboid(mesh, a, {scale, height, scale}, rgb(0x9e7756), 254);
                cuboid(mesh, a + vy * height, {scale, .047f, scale}, color, 254);
            }
        return mesh;
    }
    constexpr int rows = 180, cols = 360;
    mesh.reserve(rows * cols * 4);
    // Transform each corner once. The adjacent row reuses its bottom edge.
    std::array<V, cols + 1> edge{};
    auto at = [](int x, int y) { return V(Frame(90. - 180. * y / rows, 360. * x / cols - 180.).center); };
    for (int x = 0; x <= cols; ++x)
        edge[x] = at(x, 0);
    for (int y = 0; y < rows; y++) {
        V first = at(0, y + 1);
        for (int x = 0; x < cols; x++) {
            double lat = 90. - 180. * (y + .5) / rows;
            D n = Frame(lat, 360. * (x + .5) / cols - 180.).center;
            int h = r.mode == Real
                        ? (heights.empty()
                               ? -1
                               : heights[int((y + .5) * 360 / rows) * 720 + int((x + .5) * 720 / cols)])
                        : gen.sample(n * double(r.radius), lat, 1e9, false).h;
            unsigned col = h < -1000  ? 0x174471
                           : h < -200 ? 0x1b639a
                           : h < 0    ? 0x168cab
                           : h < 80   ? 0xcbd295
                           : h < 370  ? 0x6ab77c
                           : h < 1000 ? 0x438e69
                           : h < 2200 ? 0x896e53
                                      : 0xe9ebd9;
            if (r.mode == Planet && std::abs(lat) > 74 + 3 * sin(n.x * 24) + 5 * cos(n.z * 35) && h > -320)
                col = 0xd6f6fb;
            if (r.mode == Real && h >= 0 && (lat < -63 || lat > 72))
                col = 0xe2f3f5;

            auto add = [&](V v) { mesh.push_back({v.x, v.y, v.z, rgb(col), 254}); };
            V a = edge[x], b = edge[x + 1], c = at(x + 1, y + 1);
            add(a);
            add(first);
            add(c);
            add(b);
            edge[x] = first;
            first = c;
        }
        edge[cols] = first;
    }
    return mesh;
}
namespace {
size_t nearSlot(int x, int z) {
    return ((unsigned(x) / N) & 31u) | (((unsigned(z) / N) & 31u) << 5);
}
} // namespace
Stream::Stream(const Rules &r, Gpu &g, Edits e) : world(r), edits(std::move(e)), gpu(g) {
    for (auto [cell, id] : edits)
        if (r.mat[id].light)
            lightSources.emplace(cell, id);
    const int count =
        r.workers ? r.workers : std::clamp(int(std::thread::hardware_concurrency() / 2) - 1, 1, 24);
    maxReady = std::clamp<size_t>(3 * count, 32, 128);
    cacheLimit = size_t(r.cacheMiB) << 20;
    if (r.terrainGpu != -1 && (r.mode == Planet || r.mode == Endless)) {
        try {
            compute = g.terrainDevice(r.terrainGpu);
        } catch (const std::exception &e) {
            if (r.terrainGpu != -2)
                throw;
            std::cerr << "Automatic compute selection failed: " << e.what() << "\n";
        }
        if (compute)
            std::cout << "Terrain compute " << compute->description() << "\n";
        else
            std::cout << "No second discrete FP64 adapter, using CPU terrain.\n";
    }
    try {
        workers.reserve(count);
        for (int i = 0; i < count; ++i)
            workers.emplace_back([this] { worker(); });
        if (compute)
            accelerator = std::jthread([this] { computeWorker(); });
    } catch (...) {
        {
            std::lock_guard lock(guard);
            stop = true;
        }
        cv.notify_all();
        workForGpu.notify_all();
        throw;
    }
}
Stream::~Stream() {
    {
        std::lock_guard lock(guard);
        stop = true;
    }
    cv.notify_all();
    workForGpu.notify_all();
    if (accelerator.joinable())
        accelerator.join();
    workers.clear();
    for (auto &[t, v] : loaded)
        gpu.erase(v.id);
    for (auto &[t, v] : cache)
        gpu.erase(v.tile.id);
}
void Stream::evict(std::map<Tile, Cached>::iterator i) {
    cacheBytes -= i->second.bytes;
    gpu.erase(i->second.tile.id);
    ages.erase(i->second.age);
    cache.erase(i);
}
void Stream::retire(Tile t, Resident &tile) {
    const size_t bytes = tile.count * sizeof(Vertex) + (tile.patch ? sizeof(Patch) : 0);
    if (!cacheLimit || !tile.count || tile.stale || bytes > cacheLimit) {
        gpu.erase(tile.id);
        return;
    }
    while (cacheBytes + bytes > cacheLimit || cache.size() >= 4096)
        evict(cache.find(ages.front()));
    ages.push_back(t);
    cache.emplace(t, Cached{std::move(tile), revision, bytes, std::prev(ages.end())});
    cacheBytes += bytes;
}
bool Stream::restore(Tile t) {
    auto i = cache.find(t);
    if (i == cache.end())
        return false;
    auto &saved = i->second;
    // Edits can cross halos and polar seams. Any intervening edit invalidates
    // an inactive full-detail snapshot. Coarse layers only use the generator.
    if (t.step == 1 && saved.revision != revision) {
        evict(i);
        return false;
    }
    if (saved.tile.patch)
        nearTiles[nearSlot(t.x, t.z)] = saved.tile.patch.get();
    loaded.emplace(t, std::move(saved.tile));
    cacheBytes -= saved.bytes;
    ages.erase(saved.age);
    cache.erase(i);
    ++cacheHits;
    return true;
}
void Stream::worker() {
    try {
        while (true) {
            std::unique_lock lock(guard);
            cv.wait(lock, [&] {
                return stop || ((!jobs.empty() || !prepared.empty()) && results.size() < maxReady);
            });
            if (stop)
                return;
            // Player edits and nearby physics always outrank distant compute work.
            bool usePrepared = !prepared.empty() && (jobs.empty() || jobs.front().t.step > 1);
            auto &queue = usePrepared ? prepared : jobs;
            auto job = std::move(queue.front());
            queue.pop_front();
            lock.unlock();
            if (usePrepared)
                workForGpu.notify_one();
            bool remesh = bool(job.snapshot);
            auto patch = job.snapshot
                             ? std::move(job.snapshot)
                             : std::make_shared<Patch>(world, job.t, job.local,
                                                       job.supplied ? std::span<const Column>(*job.supplied)
                                                                    : std::span<const Column>{});
            auto mesh = triangulate(world, *patch);
            if (job.t.step > 1)
                patch.reset();
            // Compute draw bounds here while the mesh is still hot in the producer's cache.
            int lo = Top + 1, hi = Bottom;
            for (size_t i = 0; i < mesh.size(); i += 4) {
                lo = std::min(lo, int(mesh[i].y));
                hi = std::max(hi, int(mesh[i + 2].y) + 1);
            }
            lock.lock();
            Result r{job.t, std::move(patch), std::move(mesh), job.generation, lo, hi, usePrepared};
            if (remesh)
                results.push_front(std::move(r));
            else
                results.push_back(std::move(r));
        }
    } catch (...) {
        std::lock_guard lock(guard);
        failure = std::current_exception();
    }
}
void Stream::computeWorker() {
    std::vector<Job> batch;
    try {
        constexpr size_t area = std::tuple_size_v<Grid>;
        constexpr size_t maxBatch = TerrainGpu::capacity / area;
        static_assert(maxBatch > 0);
        std::vector<SurfacePoint> input;
        std::vector<SurfaceResult> output;
        input.reserve(TerrainGpu::capacity);
        output.reserve(TerrainGpu::capacity);
        batch.reserve(maxBatch);
        const auto &r = world.r;
        const double radius = world.circumference / (2 * std::numbers::pi);
        while (true) {
            std::unique_lock lock(guard);
            workForGpu.wait(lock, [&] {
                return stop || (!jobs.empty() && jobs.back().t.step > 1 && prepared.size() < maxReady);
            });
            if (stop)
                return;
            batch.clear();
            // CPU workers take the nearest jobs from the front. Pull a bounded
            // batch from the far end without ever waiting on the rendering queue.
            while (batch.size() < maxBatch && !jobs.empty() && jobs.back().t.step > 1) {
                batch.push_back(std::move(jobs.back()));
                jobs.pop_back();
            }
            lock.unlock();
            input.clear();
            for (auto &job : batch) {
                Tile t = job.t;
                for (int z = -1; z <= N; z++)
                    for (int x = -1; x <= N; x++) {
                        int a = t.x + x * t.step, b = t.z + z * t.step;
                        if (r.mode == Endless) {
                            input.push_back({double(a), 19., double(b), 0.});
                            continue;
                        }
                        auto p = world.canonical({a, 0, b});
                        auto n = world.frame.direction(p.x, p.z, radius);
                        double lat = std::asin(std::clamp(n.y, -1., 1.)) / (std::numbers::pi / 180.);
                        input.push_back({n.x * r.radius, n.y * r.radius, n.z * r.radius, lat});
                    }
            }
            output.resize(input.size());
            compute->generate(input, output, r.seed, r.scale, r.relief, r.mode == Endless);
            size_t cursor = 0;
            for (auto &job : batch) {
                job.supplied = std::make_unique<Grid>();
                for (auto &col : *job.supplied) {
                    auto v = output[cursor++];
                    col = Column{v.h, v.biome};
                }
            }
            lock.lock();
            if (stop)
                return;
            for (auto it = batch.rbegin(); it != batch.rend(); ++it)
                prepared.push_back(std::move(*it));
            lock.unlock();
            cv.notify_all();
        }
    } catch (...) {
        std::lock_guard lock(guard);
        failure = std::current_exception();
    }
}
void Stream::request(Tile t, bool priority) {
    Job job{t, ++counter, {}, {}, {}};
    pending[t] = job.generation;
    if (t.step == 1) {
        if (auto it = loaded.find(t); it != loaded.end())
            job.snapshot = it->second.patch;
        else
            job.local = world.window(edits, t);
    }
    {
        std::lock_guard lock(guard);
        if (priority) {
            std::erase_if(jobs, [&](auto &j) { return j.t == t; });
            jobs.push_front(std::move(job));
        } else
            jobs.push_back(std::move(job));
    }
    cv.notify_one();
}
void Stream::update(D pos, const Rules &r) {
    int x = snap(int(std::floor(pos.x)), 16), z = snap(int(std::floor(pos.z)), 16);
    const bool moved = x != lastX || z != lastZ || view != r.distance || quality != r.quality;
    // Do not touch the worker mutex or walk the resident tree on a quiet frame.
    if (!moved && pending.empty() && dirty.empty())
        return;
    if (moved) {
        changed = true;
        lastX = x;
        lastZ = z;
        view = r.distance;
        quality = r.quality;
        auto list = layout(x + 8, z + 8, r);
        wanted = {list.begin(), list.end()};
        std::erase_if(pending, [&](auto &item) { return !wanted.contains(item.first); });
        {
            std::lock_guard lock(guard);
            std::erase_if(jobs, [&](auto &job) { return !wanted.contains(job.t); });
            std::erase_if(prepared, [&](auto &job) { return !wanted.contains(job.t); });
        }
        for (auto t : list) {
            if (pending.contains(t) || dirty.contains(t))
                continue;
            auto current = loaded.find(t);
            if (current == loaded.end()) {
                if (!restore(t))
                    request(t);
            } else if (current->second.stale)
                request(t, true);
        }
    }
    if (moved && compute)
        workForGpu.notify_one();
    // Multiple local edits and whole network snapshots coalesce per tile.
    for (Tile t : dirty)
        if (wanted.contains(t))
            request(t, true);
    dirty.clear();
    for (int i = 0; i < r.uploads;) {
        std::unique_lock lock(guard);
        if (failure)
            std::rethrow_exception(failure);
        if (results.empty())
            break;
        auto res = std::move(results.front());
        results.pop_front();
        lock.unlock();
        cv.notify_one();
        auto it = pending.find(res.t);
        if (it == pending.end() || it->second != res.generation)
            continue;
        pending.erase(it);
        if (res.computed)
            ++computeTiles;
        auto &slot = loaded[res.t];
        if (slot.id)
            gpu.erase(slot.id);
        slot = {res.generation, std::move(res.patch), res.low, res.high, res.vertices.size()};
        if (slot.patch)
            nearTiles[nearSlot(res.t.x, res.t.z)] = slot.patch.get();
        if (!res.vertices.empty())
            gpu.uploadQuads(slot.id, res.vertices);
        changed = true;
        ++i;
    }
    if (moved || pending.empty()) {
        std::erase_if(loaded, [&](auto &item) {
            auto &[t, v] = item;
            if (wanted.contains(t))
                return false;
            if (!pending.empty() && t.contains(x, z, r.distance * 16 + 32))
                return false;
            auto &ptr = nearTiles[nearSlot(t.x, t.z)];
            if (ptr == v.patch.get())
                ptr = nullptr;
            retire(t, v);
            changed = true;
            return true;
        });
    }
}
void Stream::set(Cell c, int b) {
    if (c.y <= Bottom || c.y > Top || !world.inside(c.x, c.z) || b < 0 || b > 31 ||
        (b && world.r.mat[b].name.empty()))
        return;
    auto primary = world.canonical(c);
    auto [it, inserted] = edits.try_emplace(primary, b);
    if (!inserted && it->second == b)
        return;
    if (world.r.mat[it->second].light || world.r.mat[b].light) {
        ++lightVersion;
        if (world.r.mat[b].light)
            lightSources[primary] = b;
        else
            lightSources.erase(primary);
    }
    it->second = b;
    ++revision;
    if (lastX == INT_MIN)
        return;
    c = world.nearby(primary, lastX, lastZ);
    for (int x = snap(c.x - 1, N); x <= c.x + 1; x += N)
        for (int z = snap(c.z - 1, N); z <= c.z + 1; z += N) {
            Tile t{x, z};
            if (auto resident = loaded.find(t); resident != loaded.end()) {
                resident->second.stale = true;
                // Workers read immutable snapshots. Only clone while a prior remesh is in flight.
                auto &patch = resident->second.patch;
                if (patch.use_count() != 1) {
                    patch = std::make_shared<Patch>(*patch);
                    nearTiles[nearSlot(x, z)] = patch.get();
                }
                patch->at(c.x - x, c.z - z).put(c.y, c.y, b, true);
            }
            if (wanted.contains(t))
                dirty.insert(t);
        }
}
Stack *Stream::stack(int x, int z) {
    auto p = nearTiles[nearSlot(x, z)];
    if (!p || !p->t.contains(x, z)) {
        // A large teleport can briefly keep two patches sharing a direct-mapped slot.
        auto it = loaded.find({snap(x, N), snap(z, N)});
        if (it == loaded.end())
            return nullptr;
        p = it->second.patch.get();
    }
    return &p->at(x - p->t.x, z - p->t.z);
}
int Stream::floor(int x, int z) {
    auto c = stack(x, z);
    return c ? c->floor() : -2000;
}
int Stream::block(Cell c) {
    if (c.y <= Bottom || !world.inside(c.x, c.z))
        return Bedrock;
    if (c.y > Top)
        return Air;
    auto s = stack(c.x, c.z);
    if (!s)
        return Bedrock;
    // The resident stack already includes edits, even during asynchronous meshing.
    for (auto run = s->runs.rbegin(); run != s->runs.rend(); ++run) {
        if (c.y < run->lo)
            continue;
        if (c.y > run->hi)
            return Air;
        if (run->b == Stone && !run->placed && c.y < s->base - 2)
            return world.mineral(c.x, c.y, c.z);
        return run->b;
    }
    return Air;
}
void Stream::rebuildBounds() {
    bounds.clear();
    bounds.reserve(loaded.size());
    // During LOD changes, draw an old parent until all its new children are ready.
    // Mark overlapping requests once rather than scanning pending for every tile.
    std::set<Tile> awaiting;
    // On the initial load no obsolete parent/child tiles exist.
    bool transitioning = !pending.empty() && loaded.size() + pending.size() > wanted.size();
    if (transitioning)
        for (const auto &[t, _] : pending) {
            if (loaded.contains(t))
                continue;
            for (int s = t.step; s <= MaxStep; s *= 2)
                awaiting.insert({snap(t.x, N * s), snap(t.z, N * s), s});
        }
    for (auto &[t, v] : loaded) {
        if (!v.count)
            continue;
        if (awaiting.empty() && transitioning && !wanted.contains(t))
            continue;
        if (!awaiting.empty()) {
            bool needParent = false, coveredByOld = false;
            for (int s = t.step * 2; s <= MaxStep; s *= 2) {
                Tile parent{snap(t.x, N * s), snap(t.z, N * s), s};
                if (pending.contains(parent))
                    needParent = true;
                if (awaiting.contains(parent) && loaded.contains(parent) && !wanted.contains(parent)) {
                    coveredByOld = true;
                    break;
                }
            }
            if (coveredByOld)
                continue;
            if (!wanted.contains(t) && !needParent && !awaiting.contains(t))
                continue;
        }
        float half = t.step * N * .5f;
        bounds.push_back({v.id, t.x, t.z, V(half, (v.high - v.low) * .5f + 3, half), (v.high + v.low) * .5f});
    }
    std::ranges::sort(bounds, {}, [&](const Bounds &b) {
        float x = b.x - lastX - 8 + b.extent.x, z = b.z - lastZ - 8 + b.extent.z;
        return x * x + z * z;
    });
    changed = false;
    validView = false;
}
std::span<const Draw> Stream::visible(D eye, const glm::mat4 &vp) {
    if (changed)
        rebuildBounds();
    if (validView && eye == previousEye && vp == previousVP)
        return drawCache;
    previousVP = vp;
    previousEye = eye;
    validView = true;
    auto &out = drawCache;
    out.clear();
    out.reserve(bounds.size());
    auto m = glm::transpose(vp);
    std::array planes = {m[3] + m[0], m[3] - m[0], m[3] + m[1], m[3] - m[1], m[2], m[3] - m[2]};
    std::array<V, 6> absolutes;
    for (int i = 0; i < 6; i++)
        absolutes[i] = glm::abs(V(planes[i]));
    for (const auto &v : bounds) {
        V offset = D(v.x, 0, v.z) - eye;
        V extent = v.extent, center = offset + V(extent.x, v.centerY, extent.z);
        if (world.r.round()) {
            float dx = std::abs(center.x) + extent.x, dz = std::abs(center.z) + extent.z,
                  radius = world.r.radius;
            float drop = (dx * dx + dz * dz) /
                         (radius + std::sqrt(std::max(1.f, radius * radius - dx * dx - dz * dz)));
            center.y -= drop * .5f;
            extent.y += drop * .5f;
        }
        bool ok = true;
        for (int i = 0; i < 6; ++i) {
            auto q = planes[i];
            if (glm::dot(V(q), center) + q.w + glm::dot(absolutes[i], extent) < 0) {
                ok = false;
                break;
            }
        }
        if (ok)
            out.push_back({v.id, offset});
    }

    return out;
}
} // namespace mk
