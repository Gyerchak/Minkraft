#include "mesh.hpp"
#include <algorithm>
#include <climits>
#include <cmath>
#include <fstream>
#include <utility>
namespace mk {
namespace {
constexpr V vx{1, 0, 0}, vy{0, 1, 0}, vz{0, 0, 1};
void quad(Mesh &dst, V p, V a, V b, uint32_t color, uint32_t info) {
    auto put = [&](V v) { dst.push_back({v.x, v.y, v.z, color, info}); };
    put(p);
    put(p + a);
    put(p + a + b);
    put(p);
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
    out.reserve(4500);
    auto &mat = world.r.mat;
    const int dx[] = {1, -1, 0, 0}, dz[] = {0, 0, 1, -1};
    for (int z = 0; z < N; z++) {
        Surface prev;
        int begin = 0;
        auto finish = [&](int x) {
            if (prev.y != -9999)
                quad(out, {float(begin * s), float(prev.y), float(z * s)}, vz * float(s),
                     vx * float((x - begin) * s), prev.color, prev.tex | 512);
        };
        for (int x = 0; x <= N; x++) {
            if (x == N) {
                finish(x);
                break;
            }
            auto &col = p.at(x, z);
            V pos(x * s, 0, z * s);
            Surface cur;
            for (auto a : col.runs) {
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
                auto color = [&](int b) { return b == Grass ? world.biomes[col.biome].color : mat[b].color; };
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
                    quad(out, pos + vy * float(a.lo), vx * float(s), vz * float(s), multiply(color(b), 195),
                         (b == Grass ? 2
                          : b == Log ? 7
                                     : mat[b].tile) |
                             768);
                }
                for (int k = 0; k < 4; k++) {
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
                        V origin = pos + vy * float(lo), h = vy * float(hi + 1 - lo), u = vx * float(s),
                          v = vz * float(s);
                        if (k == 0)
                            quad(out, origin + u, h, v, c, tile);
                        if (k == 1)
                            quad(out, origin, v, h, c, tile | 256);
                        if (k == 2)
                            quad(out, origin + v, u, h, c, tile | 1024);
                        if (k == 3)
                            quad(out, origin, h, u, c, tile | 1280);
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
                    int y = a.lo;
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
            if (cur != prev) {
                finish(x);
                begin = x;
                prev = cur;
            }
            // Close T-junctions where neighbouring tiles change sampling rate.
            if (cur.y != -9999) {
                auto skirt = [&](int k) {
                    float depth = std::max(16, 12 * s);
                    V o = pos + vy * float(cur.y - depth), h = vy * depth, u = vx * float(s),
                      v = vz * float(s);
                    uint32_t c = cur.tex == 5 ? ~0u : rgb(0xbba898);
                    int tile = cur.tex == 5 ? 5 : 3;
                    if (k == 0)
                        quad(out, o + u, h, v, c, tile);
                    if (k == 1)
                        quad(out, o, v, h, c, tile | 256);
                    if (k == 2)
                        quad(out, o + v, u, h, c, tile | 1024);
                    if (k == 3)
                        quad(out, o, h, u, c, tile | 1280);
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
        for (int z = -15; z < 15; ++z)
            for (int x = -15; x < 15; ++x) {
                int h = gen.column(x * 8, z * 8).h;
                float y = std::clamp(float(h - gen.column(0, 0).h) / 100, -.4f, .55f);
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
    auto at = [](int x, int y) { return V(Frame(90. - 180. * y / rows, 360. * x / cols - 180.).center); };
    for (int y = 0; y < rows; y++)
        for (int x = 0; x < cols; x++) {
            double lat = 90. - 180. * (y + .5) / rows;
            D n = Frame(lat, 360. * (x + .5) / cols - 180.).center;
            int h = r.mode == Real
                        ? (heights.empty()
                               ? -1
                               : heights[int((y + .5) * 360 / rows) * 720 + int((x + .5) * 720 / cols)])
                        : gen.sample(n * double(r.radius), lat).h;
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
            V a = at(x, y), b = at(x + 1, y), c = at(x + 1, y + 1), d = at(x, y + 1);
            add(a);
            add(c);
            add(b);
            add(a);
            add(d);
            add(c);
        }
    return mesh;
}
Stream::Stream(const Rules &r, Gpu &g, Edits e) : world(r), edits(std::move(e)), gpu(g) {
    for (int i = 0; i < (r.mode == Real ? 2 : std::clamp(int(std::thread::hardware_concurrency() / 3), 1, 5));
         i++)
        workers.emplace_back([this] { worker(); });
}
Stream::~Stream() {
    {
        std::lock_guard lock(guard);
        stop = true;
    }
    cv.notify_all();
    workers.clear();
    for (auto &[t, v] : loaded)
        gpu.erase(v.id);
}
void Stream::worker() {
    try {
        while (true) {
            std::unique_lock lock(guard);
            cv.wait(lock, [&] { return stop || (!jobs.empty() && results.size() < 32); });
            if (stop)
                return;
            auto job = std::move(jobs.front());
            jobs.pop_front();
            lock.unlock();
            auto patch = std::make_shared<Patch>(world, job.t, job.local);
            auto mesh = triangulate(world, *patch);
            if (job.t.step > 1)
                patch.reset();
            lock.lock();
            results.push_back({job.t, std::move(patch), std::move(mesh), job.generation});
        }
    } catch (...) {
        std::lock_guard lock(guard);
        failure = std::current_exception();
    }
}
void Stream::request(Tile t, bool priority) {
    Job job{t, ++counter, {}};
    pending[t] = job.generation;
    if (t.step == 1)
        job.local = world.window(edits, t);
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
    if (x != lastX || z != lastZ || view != r.distance || quality != r.quality) {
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
        }
        for (auto t : list)
            if (!loaded.contains(t) && !pending.contains(t))
                request(t);
    }
    for (int i = 0; i < r.uploads; i++) {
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
        int lo = Top + 1, hi = Bottom;
        for (auto &v : res.vertices) {
            lo = std::min(lo, int(v.y));
            hi = std::max(hi, int(v.y) + 1);
        }
        auto &slot = loaded[res.t];
        if (slot.id)
            gpu.erase(slot.id);
        slot = {res.generation, std::move(res.patch), lo, hi, res.vertices.size()};
        if (!res.vertices.empty())
            gpu.upload(slot.id, res.vertices);
    }
    std::erase_if(loaded, [&](auto &item) {
        auto &[t, v] = item;
        if (wanted.contains(t))
            return false;
        if (!pending.empty() && t.contains(x, z, r.distance * 16 + 32))
            return false;
        gpu.erase(v.id);
        return true;
    });
}
void Stream::set(Cell c, int b) {
    if (c.y <= Bottom || c.y > Top || !world.inside(c.x, c.z) || b < 0 || b > 31 ||
        (b && world.r.mat[b].name.empty()))
        return;
    edits[world.canonical(c)] = b;
    if (lastX == INT_MIN)
        return;
    c = world.nearby(c, lastX, lastZ);
    for (int x = snap(c.x - 1, N); x <= c.x + 1; x += N)
        for (int z = snap(c.z - 1, N); z <= c.z + 1; z += N) {
            Tile t{x, z};
            if (wanted.contains(t))
                request(t, true);
        }
}
Stack *Stream::stack(int x, int z) {
    Tile t{snap(x, N), snap(z, N)};
    auto i = loaded.find(t);
    if (i == loaded.end())
        return nullptr;
    return &i->second.patch->at(x - t.x, z - t.z);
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
    if (auto i = edits.find(world.canonical(c)); i != edits.end())
        return i->second;
    int b = s->at(c.y);
    return b == Stone && c.y < s->base - 2 ? world.mineral(c.x, c.y, c.z) : b;
}
std::vector<Draw> Stream::visible(D eye, const glm::mat4 &vp) {
    std::vector<Draw> out;
    auto m = glm::transpose(vp);
    std::array planes = {m[3] + m[0], m[3] - m[0], m[3] + m[1], m[3] - m[1], m[2], m[3] - m[2]};
    for (auto &[t, v] : loaded) {
        if (!v.count)
            continue;
        if (!wanted.contains(t)) {
            // Keep the old surface until the replacement level is complete.
            bool covered = true;
            for (auto &[next, id] : pending)
                if (t.contains(next.x, next.z) || next.contains(t.x, t.z)) {
                    covered = false;
                    break;
                }
            if (covered)
                continue;
        } else if (!pending.empty()) {
            bool parent = false;
            for (int step = t.step * 2; step <= 64; step *= 2) {
                Tile old{snap(t.x, N * step), snap(t.z, N * step), step};
                if (loaded.contains(old) && !wanted.contains(old)) {
                    for (auto &[nt, id] : pending)
                        if (old.contains(nt.x, nt.z)) {
                            parent = true;
                            break;
                        }
                }
                if (parent)
                    break;
            }
            if (parent)
                continue;
        }
        V offset = D(t.x, 0, t.z) - eye;
        V extent(t.step * N * .5f, (v.high - v.low) * .5f + 3, t.step * N * .5f);
        V center = offset + V(extent.x, (v.high + v.low) * .5f, extent.z);
        if (world.r.round()) {
            float dx = std::abs(center.x) + extent.x, dz = std::abs(center.z) + extent.z;
            float radius = world.r.radius;
            float drop = (dx * dx + dz * dz) /
                         (radius + std::sqrt(std::max(1.f, radius * radius - dx * dx - dz * dz)));
            center.y -= drop * .5f;
            extent.y += drop * .5f;
        }
        bool ok = true;
        for (auto q : planes)
            if (glm::dot(V(q), center) + q.w + glm::dot(glm::abs(V(q)), extent) < 0) {
                ok = false;
                break;
            }
        if (ok)
            out.push_back({v.id, offset});
    }
    std::ranges::sort(out, {}, [](Draw d) { return glm::dot(d.offset, d.offset); });
    return out;
}
} // namespace mk
