#include "world.hpp"
#if defined(__AVX2__)
#include <immintrin.h>
#endif
#include <algorithm>
#include <climits>
#include <cmath>
#include <fstream>
#include <numbers>
#include <stdexcept>
#include <utility>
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
// Noise interpolates nonnegative lattice values with weights in [0, 1].
static double blend(double a, double b, double weight) {
    return a + (b - a) * weight;
}
struct ScalarCorners {
    uint32_t x, y, z;
    std::array<double, 8> values;
    bool valid = false;
};

static double noise(D p, double wavelength, uint32_t seed, [[maybe_unused]] ScalarCorners *cache = nullptr) {
    D a = p / wavelength, b = glm::floor(a), q = a - b;
    q = q * q * (3. - 2. * q);
    // Use wide lattice coordinates so very distant planar worlds retain detail.
    auto at = [&](int i) { return uint32_t(int64_t(b[i])); };
    uint32_t x = at(0) * 73856093u, y = at(1) * 19349663u, z = at(2) * 83492791u;
#if !defined(__AVX2__)
    if (cache) {
        if (!cache->valid || cache->x != x || cache->y != y || cache->z != z) {
            std::size_t next = 0;
            for (auto zz : {z, z + 83492791u})
                for (auto yy : {y, y + 19349663u})
                    for (auto xx : {x, x + 73856093u})
                        cache->values[next++] = mixbits(xx ^ yy ^ zz ^ seed);
            cache->x = x;
            cache->y = y;
            cache->z = z;
            cache->valid = true;
        }
        const auto &v = cache->values;
        const auto a = blend(blend(v[0], v[1], q.x), blend(v[2], v[3], q.x), q.y);
        const auto b = blend(blend(v[4], v[5], q.x), blend(v[6], v[7], q.x), q.y);
        return blend(a, b, q.z) * (2. / 4294967296.) - 1.;
    }
#endif
    auto row = [&](uint32_t yz) {
        return blend(double(mixbits(x ^ yz)), double(mixbits((x + 73856093u) ^ yz)), q.x);
    };
    auto plane = [&](uint32_t t) { return blend(row(y ^ t), row((y + 19349663u) ^ t), q.y); };
    return blend(plane(z ^ seed), plane((z + 83492791u) ^ seed), q.z) * (2. / 4294967296.) - 1.;
}
// Four independent noise layers share the same point. SIMD across layers
// keeps the eight-corner interpolation order identical to the scalar path.
struct NoiseCorners {
#if defined(__AVX2__)
    __m128i x, y, z;
    __m256d corner[8];
    bool valid = false;
#else
    std::array<ScalarCorners, 4> corner;
#endif
};

struct TerrainNoise {
    NoiseCorners continent, hills, climate;
};

template <bool Cached>
static std::array<double, 4> layers(D p, double scale, uint32_t seed, std::array<double, 4> wave,
                                    std::array<uint32_t, 4> salt, NoiseCorners *cache) {
    std::array<double, 4> values;
#if defined(__AVX2__)
    const auto period = _mm256_mul_pd(_mm256_loadu_pd(wave.data()), _mm256_set1_pd(scale));
    auto axis = [&](double v, int hash, __m256d &weight) {
        auto a = _mm256_div_pd(_mm256_set1_pd(v), period);
        auto b = _mm256_floor_pd(a);
        auto q = _mm256_sub_pd(a, b);
        weight = _mm256_mul_pd(_mm256_mul_pd(q, q),
                               _mm256_sub_pd(_mm256_set1_pd(3), _mm256_mul_pd(_mm256_set1_pd(2), q)));
        // Minimum wavelength is 12 * 0.1 m and world coordinates stay below 1.01e9.
        return _mm_mullo_epi32(_mm256_cvttpd_epi32(b), _mm_set1_epi32(hash));
    };
    __m256d u, v, w;
    const auto x = axis(p.x, 73856093, u), y = axis(p.y, 19349663, v), z = axis(p.z, 83492791, w);
    const auto seeds =
        _mm_add_epi32(_mm_set1_epi32(seed), _mm_loadu_si128(reinterpret_cast<const __m128i *>(salt.data())));
    auto hash = [](__m128i a) {
        a = _mm_xor_si128(a, _mm_srli_epi32(a, 16));
        a = _mm_mullo_epi32(a, _mm_set1_epi32(0x7feb352d));
        a = _mm_xor_si128(a, _mm_srli_epi32(a, 15));
        a = _mm_mullo_epi32(a, _mm_set1_epi32(0x846ca68b));
        a = _mm_xor_si128(a, _mm_srli_epi32(a, 16));
        // AVX2 has a signed conversion. Bias the unsigned values before conversion.
        return _mm256_add_pd(_mm256_cvtepi32_pd(_mm_xor_si128(a, _mm_set1_epi32(INT_MIN))),
                             _mm256_set1_pd(2147483648.));
    };
    auto mix = [](__m256d a, __m256d b, __m256d f) {
        return _mm256_add_pd(a, _mm256_mul_pd(_mm256_sub_pd(b, a), f));
    };
    auto calculate = [&](__m256d *corner) {
        const auto nextX = _mm_add_epi32(x, _mm_set1_epi32(73856093));
        auto row = [&](__m128i yz) {
            *corner++ = hash(_mm_xor_si128(x, yz));
            *corner++ = hash(_mm_xor_si128(nextX, yz));
        };
        auto plane = [&](__m128i zz) {
            const auto t = _mm_xor_si128(zz, seeds);
            row(_mm_xor_si128(y, t));
            row(_mm_xor_si128(_mm_add_epi32(y, _mm_set1_epi32(19349663)), t));
        };
        plane(z);
        plane(_mm_add_epi32(z, _mm_set1_epi32(83492791)));
    };
    auto interpolate = [&](const __m256d *corner) {
        return mix(mix(mix(corner[0], corner[1], u), mix(corner[2], corner[3], u), v),
                   mix(mix(corner[4], corner[5], u), mix(corner[6], corner[7], u), v), w);
    };
    __m256d h;
    if constexpr (Cached) {
        auto sameCorners = [&] {
            if (!cache->valid)
                return false;
            const auto xy = _mm_or_si128(_mm_xor_si128(cache->x, x), _mm_xor_si128(cache->y, y));
            const auto xyz = _mm_or_si128(xy, _mm_xor_si128(cache->z, z));
            return _mm_testz_si128(xyz, xyz) != 0;
        };
        if (!sameCorners()) {
            calculate(cache->corner);
            cache->x = x;
            cache->y = y;
            cache->z = z;
            cache->valid = true;
        }
        h = interpolate(cache->corner);
    } else {
        __m256d corner[8];
        calculate(corner);
        h = interpolate(corner);
    }
    _mm256_storeu_pd(values.data(),
                     _mm256_sub_pd(_mm256_mul_pd(h, _mm256_set1_pd(2. / 4294967296.)), _mm256_set1_pd(1.)));
#else
    for (int i = 0; i < 4; i++)
        values[i] = noise(p, wave[i] * scale, seed + salt[i], Cached ? &cache->corner[i] : nullptr);
#endif
    return values;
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
template <bool Cached>
static Column sampleTerrain(const Rules &r, D p, double lat, double hOverride, bool caves,
                            TerrainNoise *cache) {
    uint32_t seed = r.seed;
    auto n = [&](double wave, uint32_t k) { return noise(p, wave * r.scale, seed + k); };
    double h = hOverride;
    if (h == 1e9) {
        // Separate continental shelves, folded mountain belts, hills and local roughness.
        auto a = layers<Cached>(p, r.scale, seed, {1450000, 330000, 62500, 11000}, {1, 2, 3, 4},
                                Cached ? &cache->continent : nullptr);
        auto b = layers<Cached>(p, r.scale, seed, {790, 202, 57, 12}, {6, 7, 8, 9},
                                Cached ? &cache->hills : nullptr);
        double land = a[0] * .65 + a[1] * .28 + a[2] * .17 + .085;
        double hills = b[0] * 88 + b[1] * 26 + b[2] * 6 + b[3] * 1.5;
        h = (land < 0 ? land * 3200. : land * 570.) + hills;
        if (land * 6 + .08 > 0 && a[3] > -.21) {
            double ridge = std::max(0., a[3] + .48 * n(3100, 5) - .28);
            if (ridge > 0) {
                double folds = 1. - std::abs(n(1700, 10));
                h += std::min(1., land * 6 + .08) * ridge * ridge * (330. + 1350. * folds);
            }
        }
        h *= r.relief;
    }
    h = std::clamp(h, double(Bottom + 1), double(Top));
    int y = int(std::round(h));
    auto temperature = [&](double local, double region) {
        double warmth = 1. - std::abs(lat) / 88. - std::max(0., h) * .00014 + local * .15 + region * .06;
        return std::clamp(int(8 * warmth), 0, 7);
    };
    int biome;
    if (y < 3) {
        biome = y < -650  ? 64
                : y < -14 ? (temperature(n(82000, 15), n(1600, 18)) < 4 ? 65 : 66)
                : y < 0   ? 67
                          : 68;
    } else if (y > 2600) {
        biome = y > 4200 ? 71 : 70;
    } else {
        auto climate = layers<Cached>(p, r.scale, seed, {82000, 1600, 3700, 300}, {15, 18, 16, 17},
                                      Cached ? &cache->climate : nullptr);
        int w = std::clamp(int(4 + climate[2] * 4.5 + climate[3] * 1.7), 0, 7);
        biome = y > 2000 && w < 4 ? 69 : temperature(climate[0], climate[1]) * 8 + w;
    }
    Column c{y, biome};
    if (caves && r.caves && y > Bottom + 60) {
        double tunnel = std::abs(n(74, 19));
        if (tunnel < .18) {
            int middle = y - 26 + int(n(85, 20) * 9), size = int(5 - tunnel * 24);
            c.caveLo = middle - size;
            c.caveHi = middle + size;
        }
    }
    return c;
}
Column Terrain::sample(D p, double lat, double hOverride, bool caves) const {
    return sampleTerrain<false>(r, p, lat, hOverride, caves, nullptr);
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
Column Terrain::column(int x, int z, bool caves) const {
    if (r.mode == Flat)
        return {r.flatHeight, 35};
    if (!r.round())
        return sample(D(x, 19, z), 39 + noise(D(x, 19, z), 92000, r.seed) * 39, 1e9, caves);
    auto c = canonical({x, 0, z});
    auto dir = frame.direction(c.x, c.z, circumference / (2 * std::numbers::pi));
    const double lat = asin(std::clamp(dir.y, -1., 1.)) / rad;
    if (r.mode == Real) {
        double h;
        if (!raster)
            throw std::logic_error("Preview has no Earth data");
        {
            std::lock_guard lock(io);
            h = raster->height(lat, atan2(dir.z, dir.x) / rad);
        }
        return sample(dir * double(r.radius), lat, h, caves);
    }
    return sample(dir * double(r.radius), lat, 1e9, caves);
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
static void generateTrees(const Terrain &world, int x, int z, int size, auto column, auto emit) {
    if (!world.r.trees || world.r.mode == Flat)
        return;
    for (int i = snap(x - 4, 9); i < x + size + 4; i += 9)
        for (int j = snap(z - 4, 9); j < z + size + 4; j += 9) {
            auto q = world.canonical({i + 4, 0, j + 4});
            uint32_t h = hash(q.x - 4, 1, q.z - 4, uint32_t(world.r.seed) + 300);
            int a = i + int(h % 7) + 1, b = j + int((h >> 6) % 7) + 1;
            if (world.canonical({i, 0, j}).z > world.canonical({i, 0, j + 1}).z)
                b = 2 * j + 8 - b;
            if (a < x - 3 || a > x + size + 2 || b < z - 3 || b > z + size + 2 || !world.inside(a, b))
                continue;
            auto c = column(a, b);
            if (c.h < 4 || c.h > Top - 11 ||
                (h >> 16) >= 65536 * world.r.trees * world.biomes[c.biome].forest)
                continue;
            emit(Tree{a, b, c.h + 1, 4 + int((h >> 11) % 4), c.biome < 32});
        }
}
std::vector<Tree> Terrain::trees(int x, int z, int size) const {
    std::vector<Tree> out;
    generateTrees(
        *this, x, z, size, [&](int a, int b) { return column(a, b, false); },
        [&](Tree t) { out.push_back(t); });
    return out;
}
RunList::RunList(const RunList &other) {
    resize(other.size());
    std::ranges::copy(other, begin());
}

RunList &RunList::operator=(const RunList &other) {
    if (this != &other) {
        resize(other.size());
        std::ranges::copy(other, begin());
    }
    return *this;
}

void RunList::resize(std::size_t next) {
    if (next > capacity_) {
        const auto capacity = std::max(next, std::size_t(capacity_) * 2);
        auto larger = std::make_unique_for_overwrite<Run[]>(capacity);
        std::ranges::copy(*this, larger.get());
        overflow_ = std::move(larger);
        capacity_ = capacity;
    }
    size_ = next;
}

void Stack::put(int lo, int hi, int b, bool placed) {
    if (hi < lo)
        return;
    const auto oldSize = runs.size();
    if (runs.empty() || runs.back().hi < lo) {
        if (b) {
            runs.resize(oldSize + 1);
            runs[oldSize] = {lo, hi, b, placed};
        }
        return;
    }
    const auto first = std::ranges::find_if(runs, [lo](const Run &a) { return a.hi >= lo; });
    const auto last = std::find_if(first, runs.end(), [hi](const Run &a) { return a.lo > hi; });
    const auto suffix = static_cast<std::size_t>(last - runs.begin());
    const bool preserveRight = last != first && (last - 1)->hi > hi;
    Run right{};
    if (preserveRight) {
        right = *(last - 1);
        right.lo = hi + 1;
    }
    const bool preserveLeft = first->lo < lo;
    auto insertion = static_cast<std::size_t>(first - runs.begin()) + preserveLeft;
    const auto destination = insertion + (b != Air) + preserveRight;
    const auto newSize = destination + oldSize - suffix;
    if (destination > suffix) {
        runs.resize(newSize);
        std::move_backward(runs.begin() + suffix, runs.begin() + oldSize, runs.end());
    } else if (destination < suffix) {
        std::move(runs.begin() + suffix, runs.end(), runs.begin() + destination);
        runs.resize(newSize);
    }
    if (preserveLeft)
        runs[insertion - 1].hi = lo - 1;
    if (b)
        runs[insertion++] = {lo, hi, b, placed};
    if (preserveRight)
        runs[insertion] = right;
}
int Stack::at(int y) const {
    for (auto i = runs.rbegin(); i != runs.rend(); ++i)
        if (y >= i->lo)
            return y <= i->hi ? int(i->b) : Air;
    return Air;
}
int Stack::floor() const {
    for (auto i = runs.rbegin(); i != runs.rend(); ++i)
        if (i->b != Water && i->b != Torch && i->b != Leaves && i->b != Log)
            return i->hi;
    return Bottom;
}
static std::pair<int, int> columnRange(int origin, int step, int limit) {
    int first = -1;
    int last = N;
    while (first <= last && origin + first * step < -limit)
        ++first;
    while (first <= last && origin + last * step >= limit)
        --last;
    return {first, last};
}

static void generateColumns(const Terrain &world, Tile tile, auto emit) {
    TerrainNoise noiseCache;
    const int limit = world.r.limit ? world.r.limit : 1000000000;
    const auto [firstX, lastX] = columnRange(tile.x, tile.step, limit);
    const auto [firstZ, lastZ] = columnRange(tile.z, tile.step, limit);
    if (firstX > lastX || firstZ > lastZ)
        return;
    if (world.r.mode == Flat) {
        const Column column{world.r.flatHeight, 35};
        for (int z = firstZ; z <= lastZ; ++z)
            for (int x = firstX; x <= lastX; ++x)
                emit(x, z, column);
        return;
    }
    if (!world.r.round()) {
        for (int z = firstZ; z <= lastZ; ++z)
            for (int x = firstX; x <= lastX; ++x) {
                const D p(tile.x + x * tile.step, 19, tile.z + z * tile.step);
                const double lat = 39 + noise(p, 92000, world.r.seed) * 39;
                emit(x, z, sampleTerrain<true>(world.r, p, lat, 1e9, tile.step == 1, &noiseCache));
            }
        return;
    }

    // Inside one spherical chart, directions share the same trigonometry
    // along rows and columns. Use the normal canonical mapping at polar cuts.
    if (tile.z - tile.step >= -world.circumference / 4 && tile.z + N * tile.step < world.circumference / 4) {
        std::array<D, N + 2> horizontal;
        const double radius = world.circumference / (2 * std::numbers::pi);
        for (int x = firstX; x <= lastX; ++x) {
            double a = wrap(tile.x + x * tile.step, world.circumference) / radius;
            horizontal[x + 1] = world.frame.center * cos(a) + world.frame.east * sin(a);
        }

        auto directions = [&](auto write) {
            for (int z = firstZ; z <= lastZ; ++z) {
                double b = (tile.z + z * tile.step) / radius;
                const double factor = cos(b);
                const D offset = world.frame.south * sin(b);
                for (int x = firstX; x <= lastX; ++x)
                    write(x, z, horizontal[x + 1] * factor + offset);
            }
        };
        if (world.r.mode == Real) {
            struct Location {
                D direction;
                double lat, lon, height;
                int x, z;
            };
            std::array<Location, (N + 2) * (N + 2)> locations;
            std::size_t count = 0;
            directions([&](int x, int z, D dir) {
                auto ll = Frame::location(dir);
                locations[count++] = {dir, ll.x, ll.y, 0., x, z};
            });
            if (!count)
                return;
            if (!world.raster)
                throw std::logic_error("Preview has no Earth data");
            {
                // GDAL and its cache are shared. Classify terrain after giving
                // other workers access to the raster.
                std::lock_guard lock(world.io);
                for (std::size_t i = 0; i < count; ++i) {
                    auto &p = locations[i];
                    p.height = world.raster->height(p.lat, p.lon);
                }
            }
            for (std::size_t i = 0; i < count; ++i) {
                const auto &p = locations[i];
                emit(p.x, p.z,
                     sampleTerrain<true>(world.r, p.direction * double(world.r.radius), p.lat, p.height,
                                         tile.step == 1, &noiseCache));
            }
        } else {
            directions([&](int x, int z, D dir) {
                const double lat = asin(std::clamp(dir.y, -1., 1.)) / rad;
                emit(x, z,
                     sampleTerrain<true>(world.r, dir * double(world.r.radius), lat, 1e9, tile.step == 1,
                                         &noiseCache));
            });
        }
        return;
    }

    for (int z = firstZ; z <= lastZ; ++z)
        for (int x = firstX; x <= lastX; ++x) {
            int a = tile.x + x * tile.step, b = tile.z + z * tile.step;
            emit(x, z, world.column(a, b, tile.step == 1));
        }
}

Patch::Patch(const Terrain &world, Tile key, const Edits &edits, std::span<const Column> supplied) : t(key) {
    const auto initialize = [&](int x, int z, Column c) {
        auto &v = at(x, z);
        v.biome = c.biome;
        v.base = c.h;
        const auto top = world.biomes[c.biome].cover;
        auto *next = v.runs.begin();
        *next++ = {Bottom, Bottom, Bedrock};
        if (c.h >= Bottom + 5)
            *next++ = {Bottom + 1, c.h - 4, Stone};
        if (c.h >= Bottom + 2)
            *next++ = {std::max(Bottom + 1, c.h - 3), c.h - 1,
                       top == Sand    ? Sand
                       : top == Stone ? Stone
                                      : Dirt};
        if (top != Air)
            *next++ = {c.h, c.h, top};
        if (c.h < -1)
            *next++ = {c.h + 1, -1, Water};
        v.runs.resize(static_cast<std::size_t>(next - v.runs.begin()));
        if (t.step == 1 && c.caveLo <= c.caveHi)
            v.put(c.caveLo, c.caveHi, Air);
    };
    if (supplied.empty()) {
        generateColumns(world, t, initialize);
    } else {
        if (t.step <= 1 || supplied.size() != stacks.size())
            throw std::invalid_argument("Supplied columns require a complete coarse patch");
        const int limit = world.r.limit ? world.r.limit : 1000000000;
        const auto [firstX, lastX] = columnRange(t.x, t.step, limit);
        const auto [firstZ, lastZ] = columnRange(t.z, t.step, limit);
        for (int z = firstZ; z <= lastZ; ++z)
            for (int x = firstX; x <= lastX; ++x) {
                const auto c = supplied[(z + 1) * (N + 2) + x + 1];
                if (c.h <= Bottom || c.h > Top || c.biome < 0 ||
                    static_cast<std::size_t>(c.biome) >= world.biomes.size())
                    throw std::invalid_argument("Invalid supplied terrain column");
                initialize(x, z, c);
            }
    }
    if (t.step != 1)
        return;
    const auto column = [&](int x, int z) {
        if (t.contains(x, z, 1)) {
            const auto &v = at(x - t.x, z - t.z);
            return Column{v.base, v.biome};
        }
        return world.column(x, z);
    };
    generateTrees(world, t.x, t.z, N, column, [&](Tree tr) {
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
    });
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
