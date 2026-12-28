#include "world.hpp"
#include <algorithm>
#include <climits>
#include <cmath>
#include <fstream>
#include <numbers>
#include <stdexcept>
namespace mk {
constexpr double rad = std::numbers::pi / 180.;
Frame::Frame(double lat, double lon) {
    double a = lat * rad, b = lon * rad;
    center = {cos(a) * cos(b), sin(a), cos(a) * sin(b)};
    east = {-sin(b), 0, cos(b)};
    south = {sin(a) * cos(b), -cos(a), sin(a) * sin(b)};
}
D Frame::direction(double x, double z, double radius) const {
    double a = x / radius, b = z / radius;
    return (center * cos(a) + east * sin(a)) * cos(b) + south * sin(b);
}
glm::dvec2 Frame::location(D p) {
    return {asin(std::clamp(p.y, -1., 1.)) / rad, atan2(p.z, p.x) / rad};
}
static uint32_t mixbits(uint32_t n) {
    n ^= n >> 16;
    n *= 0x7feb352d;
    n ^= n >> 15;
    n *= 0x846ca68b;
    return n ^ (n >> 16);
}
static uint32_t hash(int x, int y, int z, uint32_t s) {
    return mixbits(uint32_t(x) * 73856093u ^ uint32_t(y) * 19349663u ^ uint32_t(z) * 83492791u ^ s);
}
static double noise(D p, double wavelength, uint32_t seed) {
    D a = p / wavelength, b = glm::floor(a), q = a - b;
    q = q * q * (3. - 2. * q);
    // Use wide lattice coordinates so very distant planar worlds retain detail.
    auto at = [&](int i) { return uint32_t(int64_t(b[i])); };
    uint32_t x = at(0) * 73856093u, y = at(1) * 19349663u, z = at(2) * 83492791u;
    auto row = [&](uint32_t yz) {
        return std::lerp(double(mixbits(x ^ yz)), double(mixbits((x + 73856093u) ^ yz)), q.x);
    };
    auto plane = [&](uint32_t t) { return std::lerp(row(y ^ t), row((y + 19349663u) ^ t), q.y); };
    return std::lerp(plane(z ^ seed), plane((z + 83492791u) ^ seed), q.z) * (2. / 4294967296.) - 1.;
}
Terrain::Terrain(const Rules &c, bool preview)
    : r(c), frame(c.latitude, c.longitude),
      circumference(int(std::round(2 * std::numbers::pi * c.radius / 36)) * 36) {
    if (r.mode == Real && !preview)
        raster = std::make_unique<Earth>(c.cop, c.gebco);
    constexpr const char *climate[] = {"POLAR",     "FROST",  "BOREAL",   "HIGHLAND",
                                       "TEMPERATE", "SUNLIT", "TROPICAL", "EQUATORIAL"};
    constexpr const char *rain[] = {"WASTES", "STEPPE",   "PRAIRIE", "MEADOW",
                                    "GROVE",  "WOODLAND", "FOREST",  "THICKET"};
    constexpr unsigned tints[] = {0xffc180, 0xffdb94, 0xffedb5, 0xf2ffc8,
                                  0xd4ffda, 0xc0ffdf, 0xb3f3d9, 0xace2cd};
    for (int t = 0; t < 8; ++t)
        for (int w = 0; w < 8; ++w) {
            int surface = t < 2 ? Snow : w == 0 ? (t >= 4 ? Sand : Stone) : Grass;
            int red = int((tints[w] >> 16) * (0.77 + .03 * t));
            unsigned tint = (tints[w] & 0xffff) | (red << 16);
            biomes.push_back({std::string(climate[t]) + " " + rain[w], surface,
                              surface == Grass ? rgb(tint) : ~0u,
                              t == 0 || w < 2 ? 0. : std::min(.90, (w - 1) * .142) * (t < 2 ? .6 : 1.)});
        }
    for (auto name :
         {"ABYSS", "COLD SHELF", "CORAL BANK", "TIDAL FLATS", "SHORE", "SCREE", "ALPINE", "ICE CAP"}) {
        int i = int(biomes.size()) - 64;
        biomes.push_back({name, i == 0 ? Basalt : i <= 4 ? Sand : i == 5 ? Stone : Snow, ~0u, 0});
    }
}
Column Terrain::sample(D p, double lat, double hOverride) const {
    uint32_t seed = r.seed;
    auto n = [&](double wave, uint32_t k) { return noise(p, wave * r.scale, seed + k); };
    double h = hOverride;
    if (h == 1e9) {
        // Separate continental shelves, folded mountain belts, hills and local roughness.
        double land = n(1450000, 1) * .65 + n(330000, 2) * .28 + n(62500, 3) * .17 + .085;
        double ridge = std::max(0., n(11000, 4) + .48 * n(3100, 5) - .28);
        double folds = 1. - std::abs(n(1700, 10));
        double hills = n(790, 6) * 88 + n(202, 7) * 26 + n(57, 8) * 6 + n(12, 9) * 1.5;
        h = (land < 0 ? land * 3200. : land * 570.) + hills +
            std::min(1., std::max(0., land * 6 + .08)) * ridge * ridge * (330. + 1350. * folds);
        h *= r.relief;
    }
    h = std::clamp(h, double(Bottom + 1), double(Top));
    int y = int(std::round(h));
    double warmth =
        1. - std::abs(lat) / 88. - std::max(0., h) * .00014 + n(82000, 15) * .15 + n(1600, 18) * .06;
    int t = std::clamp(int(8 * warmth), 0, 7);
    int w = std::clamp(int(4 + n(3700, 16) * 4.5 + n(300, 17) * 1.7), 0, 7);
    int biome = y < -650            ? 64
                : y < -14           ? (t < 4 ? 65 : 66)
                : y < 0             ? 67
                : y < 3             ? 68
                : y > 4200          ? 71
                : y > 2600          ? 70
                : y > 2000 && w < 4 ? 69
                                    : t * 8 + w;
    Column c{y, biome};
    if (r.caves && y > Bottom + 60) {
        double tunnel = std::abs(n(74, 19));
        if (tunnel < .18) {
            int middle = y - 26 + int(n(85, 20) * 9), size = int(5 - tunnel * 24);
            c.caveLo = middle - size;
            c.caveHi = middle + size;
        }
    }
    return c;
}
// Use a whole number of 9 m tree cells per quarter turn. The two
// orientations at a pole share the same underlying columns and edit keys.
static int wrap(int x, int period) {
    int res = x % period;
    if (res >= period / 2)
        res -= period;
    if (res < -period / 2)
        res += period;
    return res;
}
Cell Terrain::canonical(Cell c) const {
    if (!r.round())
        return c;
    int n = circumference;
    c.x = wrap(c.x, n);
    c.z = wrap(c.z, n);
    if (c.z >= n / 4 || c.z < -n / 4) {
        c.z = (c.z < 0 ? -n / 2 : n / 2) - 1 - c.z;
        c.x = wrap(c.x + n / 2, n);
    }
    return c;
}
Cell Terrain::nearby(Cell c, int x, int z) const {
    if (!r.round())
        return c;
    int n = circumference;
    Cell a{x + wrap(c.x - x, n), c.y, z + wrap(c.z - z, n)};
    Cell b{x + wrap(c.x + n / 2 - x, n), c.y, z + wrap(n / 2 - 1 - c.z - z, n)};
    auto distance = [&](Cell p) {
        int64_t dx = p.x - x, dz = p.z - z;
        return dx * dx + dz * dz;
    };
    return distance(a) <= distance(b) ? a : b;
}
Edits Terrain::window(const Edits &edits, Tile t) const {
    Edits local;
    if (edits.empty())
        return local;
    Cell a{t.x - 1, 0, t.z - 1}, b{t.x + N, 0, t.z + N};
    if (canonical(a) == a && canonical(b) == b) {
        for (auto it = edits.lower_bound({a.x, INT_MIN, INT_MIN}); it != edits.end() && it->first.x <= b.x;
             it++)
            if (t.contains(it->first.x, it->first.z, 1))
                local.insert(*it);
    } else {
        for (auto [p, block] : edits) {
            Cell c = nearby(p, t.x + N / 2, t.z + N / 2);
            if (t.contains(c.x, c.z, 1))
                local[c] = block;
        }
    }
    return local;
}
Column Terrain::column(int x, int z) const {
    if (r.mode == Flat)
        return {r.flatHeight, 35};
    if (!r.round())
        return sample(D(x, 19, z), 39 + noise(D(x, 19, z), 92000, r.seed) * 39);
    auto c = canonical({x, 0, z});
    auto dir = frame.direction(c.x, c.z, circumference / (2 * std::numbers::pi));
    auto ll = Frame::location(dir);
    double lat = ll.x, lon = ll.y;
    if (r.mode == Real) {
        double h;
        if (!raster)
            throw std::logic_error("Preview has no Earth data");
        {
            std::lock_guard lock(io);
            h = raster->height(lat, lon);
        }
        return sample(dir * double(r.radius), lat, h);
    }
    return sample(dir * double(r.radius), lat);
}
int Terrain::mineral(int x, int y, int z) const {
    if (!r.ores)
        return Stone;
    auto core = canonical({x, 0, z});
    x = core.x;
    z = core.z;
    uint32_t vein = hash(snap(x, 3), snap(y, 2), snap(z, 3), uint32_t(r.seed) + 83);
    if ((vein % 10000) >= r.ores * 670 || hash(x, y, z, r.seed) % 7 == 0)
        return Stone;
    unsigned k = vein / 10000 % 100;
    return k < 35 ? Coal : k < 65 ? Copper : k < 94 || y > 30 ? Iron : Gold;
}
bool Terrain::inside(int x, int z) const {
    int bound = r.limit ? r.limit : 1000000000;
    return x >= -bound && x < bound && z >= -bound && z < bound;
}
std::vector<Tree> Terrain::trees(int x, int z, int size) const {
    std::vector<Tree> out;
    if (!r.trees || r.mode == Flat)
        return out;
    for (int i = snap(x - 4, 9); i < x + size + 4; i += 9)
        for (int j = snap(z - 4, 9); j < z + size + 4; j += 9) {
            auto q = canonical({i + 4, 0, j + 4});
            uint32_t h = hash(q.x - 4, 1, q.z - 4, uint32_t(r.seed) + 300);
            int a = i + int(h % 7) + 1, b = j + int((h >> 6) % 7) + 1;
            if (canonical({i, 0, j}).z > canonical({i, 0, j + 1}).z)
                b = 2 * j + 8 - b;
            if (a < x - 3 || a > x + size + 2 || b < z - 3 || b > z + size + 2 || !inside(a, b))
                continue;
            auto c = column(a, b);
            if (c.h < 4 || c.h > Top - 11 || (h >> 16) >= 65536 * r.trees * biomes[c.biome].forest)
                continue;
            out.push_back({a, b, c.h + 1, 4 + int((h >> 11) % 4), c.biome < 32});
        }
    return out;
}
void Stack::put(int lo, int hi, int b, bool placed) {
    if (hi < lo)
        return;
    auto i = std::ranges::find_if(runs, [&](Run a) { return a.hi >= lo; });
    if (i == runs.end()) {
        if (b)
            runs.push_back({lo, hi, b, placed});
        return;
    }
    std::vector<Run> out;
    out.reserve(runs.size() + 2);
    for (auto a : runs) {
        if (a.lo < lo)
            out.push_back({a.lo, std::min(lo - 1, a.hi), a.b, a.placed});
    }
    if (b)
        out.push_back({lo, hi, b, placed});
    for (auto a : runs)
        if (a.hi > hi)
            out.push_back({std::max(hi + 1, a.lo), a.hi, a.b, a.placed});
    runs = std::move(out);
}
int Stack::at(int y) const {
    for (auto i = runs.rbegin(); i != runs.rend(); ++i)
        if (y >= i->lo)
            return y <= i->hi ? i->b : Air;
    return Air;
}
int Stack::floor() const {
    for (auto i = runs.rbegin(); i != runs.rend(); ++i)
        if (i->b != Water && i->b != Torch && i->b != Leaves && i->b != Log)
            return i->hi;
    return Bottom;
}
Patch::Patch(const Terrain &world, Tile key, const Edits &edits) : t(key) {
    for (int z = -1; z <= N; ++z)
        for (int x = -1; x <= N; ++x) {
            int a = t.x + x * t.step, b = t.z + z * t.step;
            if (!world.inside(a, b))
                continue;
            auto c = world.column(a, b);
            auto &v = at(x, z);
            v.biome = c.biome;
            v.base = c.h;
            auto top = world.biomes[c.biome].cover;
            v.runs.reserve(7);
            v.put(Bottom, Bottom, Bedrock);
            v.put(Bottom + 1, c.h - 4, Stone);
            v.put(std::max(Bottom + 1, c.h - 3), c.h - 1, top == Sand ? Sand : top == Stone ? Stone : Dirt);
            v.put(c.h, c.h, top);
            v.put(c.h + 1, -1, Water);
            if (t.step == 1)
                v.put(c.caveLo, c.caveHi, Air);
        }
    if (t.step != 1)
        return;
    for (auto tr : world.trees(t.x, t.z, N)) {
        for (int dz = -2; dz <= 2; ++dz)
            for (int dx = -2; dx <= 2; ++dx) {
                int x = tr.x + dx - t.x, z = tr.z + dz - t.z;
                if (x < -1 || x > N || z < -1 || z > N || !world.inside(x + t.x, z + t.z))
                    continue;
                auto &v = at(x, z);
                int top = tr.y + tr.length, dist = std::abs(dx) + std::abs(dz);
                if (!dist)
                    v.put(tr.y, top - 1, Log);
                if (dist > 3)
                    continue;
                int start = std::max({v.floor() + 1, top - (tr.type ? 3 : 2), dist ? Bottom : top});
                v.put(start, top + (tr.type ? 2 : 1) - (dist > 1 ? dist - 1 : 0) * (tr.type ? 2 : 1), Leaves);
            }
    }
    for (auto [p, b] : edits)
        if (t.contains(p.x, p.z, 1))
            at(p.x - t.x, p.z - t.z).put(p.y, p.y, b, true);
}
Clock daylight(const Rules &r, double sec) {
    double d = .35 + (r.cycle ? sec / (60. * r.dayMinutes) : 0.);
    double u = d - floor(d);
    int time = std::min(1439, int(u * 1440 + 1e-8));
    double years = d / r.seasonDays;
    return {d,
            std::clamp(.24 - 1.25 * cos(2 * std::numbers::pi * u), .0, 1.),
            std::clamp(1.35 - std::abs(fmod(years, 4.) - 3.45) * 1.9, 0., 1.),
            int(years) % 4,
            time / 60,
            time % 60};
}
std::vector<Tile> layout(int x, int z, const Rules &r) {
    std::vector<Tile> list;
    int range = r.distance * 16, base = 64 + 32 * r.quality, step = 1;
    while (step * base < range)
        step *= 2;
    auto add = [&](auto &&self, Tile t) -> void {
        int s = t.step * N;
        if (r.limit && (t.x >= r.limit || t.z >= r.limit || t.x + s <= -r.limit || t.z + s <= -r.limit))
            return;
        int dx = std::max({t.x - x, x - t.x - s, 0}), dz = std::max({t.z - z, z - t.z - s, 0});
        int d = dx * dx + dz * dz;
        if (d > range * range)
            return;
        int threshold = base * t.step / 2;
        if (t.step > 1 && d < threshold * threshold) {
            for (int a : {0, s / 2})
                for (int b : {0, s / 2})
                    self(self, {t.x + a, t.z + b, t.step / 2});
        } else
            list.push_back(t);
    };
    for (int i = snap(x - range, step * N); i <= x + range; i += step * N)
        for (int j = snap(z - range, step * N); j <= z + range; j += step * N)
            add(add, {i, j, step});
    auto dist = [&](Tile a) {
        int dx = a.x + N * a.step / 2 - x, dz = a.z + N * a.step / 2 - z;
        return dx * dx + dz * dz;
    };
    std::ranges::sort(list, {}, dist);
    return list;
}
void saveEdits(const std::filesystem::path &path, const Edits &edits) {
    auto tmp = path.string() + ".tmp";
    std::ofstream out(tmp);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    for (auto [p, b] : edits)
        out << p.x << ' ' << p.y << ' ' << p.z << ' ' << b << '\n';
    out.close();
    std::filesystem::rename(tmp, path);
}
Edits loadEdits(const std::filesystem::path &path, const Rules &r) {
    Edits edits;
    if (!std::filesystem::exists(path))
        return edits;
    std::ifstream in(path);
    if (!in)
        throw std::runtime_error("Cannot read save");
    for (std::string line; std::getline(in, line);) {
        Cell p;
        int b;
        std::istringstream s(line);
        if (!(s >> p.x >> p.y >> p.z >> b) || !(s >> std::ws).eof() || b < 0 || b > 31 ||
            (b && r.mat[b].name.empty()) || p.y <= Bottom || p.y > Top || std::abs(double(p.x)) > 1e9 ||
            std::abs(double(p.z)) > 1e9)
            throw std::runtime_error("Invalid edit in " + path.string());
        edits[p] = b;
    }
    if (in.bad())
        throw std::runtime_error("Read error in " + path.string());
    return edits;
}
} // namespace mk
