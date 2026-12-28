#include "art.hpp"

#include <png.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <string>

namespace {

constexpr int size = 64;
constexpr double tau = 2.0 * std::numbers::pi;

struct Color {
    double red;
    double green;
    double blue;
};

struct Pixel {
    unsigned char red;
    unsigned char green;
    unsigned char blue;
    unsigned char alpha;
};

static_assert(sizeof(Pixel) == 4);

struct Point {
    double x;
    double y;
};

constexpr double unit(double x) { return std::clamp(x, 0.0, 1.0); }

Color mix(Color first, Color second, double amount) {
    amount = unit(amount);
    return {std::lerp(first.red, second.red, amount),
            std::lerp(first.green, second.green, amount),
            std::lerp(first.blue, second.blue, amount)};
}

Color shade(Color color, double light) {
    return {color.red + light, color.green + light, color.blue + light};
}

Pixel pixel(Color color, double alpha = 255) {
    const auto channel = [](double value) {
        return static_cast<unsigned char>(std::clamp(std::lround(value), 0L, 255L));
    };
    return {channel(color.red), channel(color.green), channel(color.blue), channel(alpha)};
}

double random(int x, int y, std::uint32_t salt) {
    auto hash = static_cast<std::uint32_t>(x) * 0x9E3779B1u ^
                static_cast<std::uint32_t>(y) * 0x85EBCA77u ^ salt * 0xC2B2AE3Du;
    hash ^= hash >> 16;
    hash *= 0x7FEB352Du;
    hash ^= hash >> 15;
    hash *= 0x846CA68Bu;
    hash ^= hash >> 16;
    return static_cast<double>(hash >> 8) / 16777215.0;
}

int wrap(int value, int period) { return (value % period + period) % period; }

double noise(double x, double y, int cellsX, int cellsY, std::uint32_t salt) {
    x *= cellsX / double(size);
    y *= cellsY / double(size);
    const int left = static_cast<int>(std::floor(x));
    const int top = static_cast<int>(std::floor(y));
    const auto smooth = [](double t) { return t * t * (3 - 2 * t); };
    const double u = smooth(x - left);
    const double v = smooth(y - top);
    const auto value = [&](int cx, int cy) {
        return random(wrap(cx, cellsX), wrap(cy, cellsY), salt);
    };
    return std::lerp(std::lerp(value(left, top), value(left + 1, top), u),
                     std::lerp(value(left, top + 1), value(left + 1, top + 1), u), v);
}

double broad(double x, double y, std::uint32_t salt) {
    return 0.54 * noise(x, y, 4, 4, salt) + 0.30 * noise(x, y, 9, 9, salt + 1) +
           0.16 * noise(x, y, 20, 20, salt + 2);
}

struct Cell {
    double edge;
    double identity;
    double lift;
};

Cell cells(double x, double y, int divisions, std::uint32_t salt) {
    x *= divisions / double(size);
    y *= divisions / double(size);
    const int left = static_cast<int>(std::floor(x));
    const int top = static_cast<int>(std::floor(y));
    double nearest = 100;
    double second = 100;
    double identity = 0;
    double lift = 0;
    for (int j = top - 1; j <= top + 1; ++j) {
        for (int i = left - 1; i <= left + 1; ++i) {
            const int cx = wrap(i, divisions);
            const int cy = wrap(j, divisions);
            const double dx = x - (i + 0.18 + 0.64 * random(cx, cy, salt));
            const double dy = y - (j + 0.18 + 0.64 * random(cx, cy, salt + 1));
            const double distance = dx * dx + dy * dy;
            if (distance < nearest) {
                second = nearest;
                nearest = distance;
                identity = random(cx, cy, salt + 2);
                lift = dx * 0.4 + dy;
            } else {
                second = std::min(second, distance);
            }
        }
    }
    return {std::sqrt(second) - std::sqrt(nearest), identity, lift};
}

Color grass(int x, int y) {
    const double terrain = broad(x, y, 11);
    const double fronds = noise(x + y * 0.38, y, 29, 13, 14);
    Color color = mix({27, 68, 34}, {126, 160, 62}, 0.76 * terrain + 0.24 * fronds);
    const double speckle = random(x, y, 15);
    if (speckle > 0.965 && fronds > 0.46) {
        color = mix(color, {149, 169, 79}, 0.44);
    }
    return shade(color, (speckle - 0.5) * 22);
}

Color dirt(int x, int y) {
    const double clay = broad(x, y, 21);
    const double bands = noise(x, y + 3.5 * noise(x, y, 4, 3, 22), 6, 12, 23);
    const double pebble = noise(x, y, 26, 28, 24);
    auto color = mix({65, 38, 29}, {146, 104, 71}, 0.70 * clay + 0.30 * bands);
    if (pebble > 0.76) {
        color = mix(color, {151, 135, 107}, unit((pebble - 0.76) * 3.8));
    }
    return shade(color, (random(x, y, 25) - 0.5) * 25);
}

Color rock(int x, int y, Color low, Color high, int divisions, std::uint32_t salt) {
    const double bulk = broad(x, y, salt);
    const double dx = 6 * (noise(x, y, 10, 10, salt + 3) - 0.5);
    const double dy = 6 * (noise(x, y, 10, 10, salt + 4) - 0.5);
    const Cell slab = cells(x + dx, y + dy, divisions, salt + 5);
    const double light = 0.24 + 0.38 * bulk + 0.28 * slab.identity;
    double relief = std::min(slab.edge, 0.14) * 20 - 11 * slab.lift;
    if (slab.edge < 0.039 && noise(x, y, 7, 7, salt + 8) > 0.35) {
        relief -= 17 + 10 * slab.identity;
    }
    return shade(mix(low, high, light),
                 relief + (random(x, y, salt + 9) - 0.5) * 20);
}

Color sand(int x, int y) {
    const double ripple = std::sin(tau * (y / 16.0 + 0.12 * noise(x, y, 3, 5, 41)));
    return shade(mix({158, 125, 77}, {225, 203, 150}, 0.32 + 0.60 * broad(x, y, 42)),
                 ripple * 2.8 + (random(x, y, 45) - 0.5) * 16);
}

Color water(int x, int y) {
    const double ripple = std::sin(tau * (y / 16.0 + 0.17 * noise(x, y, 4, 7, 51)));
    const double glint = noise(x, y, 5, 15, 52);
    return shade(mix({30, 78, 123}, {61, 142, 165}, broad(x, y, 53)),
                 7 * ripple * glint + 15 * unit((glint - 0.67) * 3));
}

Color bark(int x, int y) {
    const double warped = x + 5 * (noise(x, y, 5, 3, 61) - 0.5);
    const double fibers = noise(warped, y, 22, 6, 62);
    const double lanes = noise(warped, y, 12, 3, 63);
    const double vein = fibers < 0.34 ? -15 * (0.34 - fibers) * 3 : 0;
    return shade(mix({48, 30, 24}, {120, 85, 58}, 0.60 * lanes + 0.40 * fibers),
                 vein + (random(x, y, 64) - 0.5) * 15);
}

Color logTop(int x, int y) {
    const double dx = x - 30.0;
    const double dy = y - 33.0;
    const double circle = std::hypot(dx * 0.98, dy * 1.02);
    const double distorted = circle + 6.0 * (noise(x, y, 5, 5, 71) - 0.5);
    if (distorted > 28.5 || x < 3 || y < 3 || x >= 61 || y >= 61) {
        return bark(x + y, y);
    }
    const double ring = std::cos(tau * (distorted / 5.2 + 0.08 * std::sin(dy / 7.0)));
    const double fiber = noise(x, y, 21, 21, 72);
    return shade(mix({119, 70, 38}, {205, 161, 98}, 0.72 - 0.13 * ring + 0.12 * fiber),
                 (random(x, y, 73) - 0.5) * 12);
}

Color leaves(int x, int y) {
    const double warp = 3.2 * (noise(x, y, 14, 14, 81) - 0.5);
    const Cell cluster = cells(x + warp, y + warp, 12, 82);
    const double dapple = broad(x, y, 85);
    const double facet = unit(cluster.edge * 2.4);
    double tint = 0.11 + 0.30 * dapple + 0.36 * facet + 0.22 * cluster.identity;
    tint *= cluster.edge > 0.045 ? 1.0 : 0.58;
    return shade(mix({18, 53, 32}, {108, 146, 63}, tint),
                 -9 * cluster.lift + (random(x, y, 88) - 0.5) * 14);
}

Color snow(int x, int y) {
    const double drift = broad(x, y, 91);
    const double fleck = random(x, y, 94);
    return shade(mix({172, 194, 215}, {245, 248, 242}, 0.44 + 0.54 * drift),
                 (fleck - 0.5) * 11);
}

Color groundSide(int x, int y, bool winter) {
    const double level = 10.0 + 6.0 * noise(x, 0, 8, 1, 101) +
                         5.0 * noise(x, 0, 21, 1, 102);
    const Color above = winter ? snow(x, y) : grass(x, y);
    const Color below = dirt(x, y);
    if (y < level) {
        return shade(above, -8.0 * unit((y - level + 3.2) / 3.2));
    }
    return shade(below, -14.0 * unit((level + 3.0 - y) / 3.0));
}

Color planks(int x, int y) {
    const int row = y / 16;
    const int endJoint = wrap(x + row * 23, size);
    const int seam = y % 16;
    const double grain = noise(x, y + 3.0 * noise(x, y, 6, 6, 111), 5, 30, 112);
    const double tint = 0.60 * random(0, row, 113) + 0.40 * grain;
    double bevel = 0;
    if (seam == 0 || endJoint == 0) bevel = -25;
    if (seam == 1 || endJoint == 1) bevel = 11;
    if (seam == 15 || endJoint == 63) bevel = -10;
    return shade(mix({122, 76, 43}, {199, 151, 84}, 0.26 + 0.59 * tint),
                 bevel + (random(x, y, 114) - 0.5) * 10);
}

Color brick(int x, int y) {
    const int row = y / 16;
    const int course = wrap(x + (row % 2) * 16, size);
    const int seam = y % 16;
    const int joint = course % 32;
    const double mottled = broad(x, y, 121);
    if (seam < 2 || joint < 2) {
        return shade(mix({92, 82, 75}, {155, 143, 125}, mottled),
                     (random(x, y, 124) - 0.5) * 10);
    }
    const double tint = 0.48 * mottled + 0.52 * random(course / 32, row, 125);
    const double bevel = (seam == 2 || joint == 2) ? 11 : ((seam == 15) ? -11 : 0);
    return shade(mix({100, 46, 34}, {188, 106, 74}, tint),
                 bevel + (random(x, y, 126) - 0.5) * 17);
}

Color copper(int x, int y) {
    const double patina = 0.70 * broad(x, y, 131) + 0.30 * noise(x, y, 18, 18, 134);
    const double sheen = noise(x, y, 10, 24, 135);
    const Color metal = mix({106, 55, 39}, {214, 138, 86}, 0.35 + sheen * 0.63);
    const Color oxide = mix({31, 84, 76}, {98, 151, 115}, sheen);
    return shade(mix(metal, oxide, unit((patina - 0.55) * 4.1)),
                 (random(x, y, 136) - 0.5) * 16);
}

struct Segment {
    Point from;
    Point to;
    int stage;
};

constexpr std::array<Segment, 37> fractures{{
    {{30, 30}, {36, 27}, 0}, {{36, 27}, {40, 33}, 0},
    {{30, 30}, {26, 23}, 1}, {{40, 33}, {42, 40}, 1},
    {{30, 30}, {24, 35}, 1}, {{24, 35}, {17, 36}, 2},
    {{26, 23}, {29, 18}, 2}, {{42, 40}, {39, 49}, 2},
    {{36, 27}, {37, 20}, 2}, {{42, 40}, {48, 43}, 2},
    {{29, 18}, {21, 10}, 3}, {{39, 49}, {44, 58}, 3},
    {{17, 36}, {11, 42}, 3}, {{37, 20}, {45, 17}, 3},
    {{48, 43}, {53, 46}, 3}, {{24, 35}, {24, 45}, 3},
    {{21, 10}, {19, 0}, 4}, {{44, 58}, {41, 64}, 4},
    {{11, 42}, {4, 42}, 4}, {{4, 42}, {0, 46}, 4},
    {{45, 17}, {52, 16}, 4}, {{53, 46}, {64, 46}, 4},
    {{24, 45}, {16, 51}, 4}, {{52, 16}, {56, 9}, 5},
    {{56, 9}, {58, 0}, 5}, {{16, 51}, {13, 58}, 5},
    {{13, 58}, {12, 64}, 5}, {{21, 10}, {12, 15}, 5},
    {{12, 15}, {0, 11}, 5}, {{39, 49}, {33, 54}, 5},
    {{33, 54}, {27, 53}, 6}, {{27, 53}, {24, 61}, 6},
    {{48, 43}, {51, 35}, 6}, {{51, 35}, {60, 33}, 6},
    {{60, 33}, {64, 27}, 6}, {{17, 36}, {13, 29}, 7},
    {{13, 29}, {5, 25}, 7}
}};

double distance(Point sample, const Segment& segment) {
    const double dx = segment.to.x - segment.from.x;
    const double dy = segment.to.y - segment.from.y;
    const double x = sample.x - segment.from.x;
    const double y = sample.y - segment.from.y;
    const double along = unit((x * dx + y * dy) / (dx * dx + dy * dy));
    return std::hypot(x - along * dx, y - along * dy);
}

Pixel crack(int x, int y, int stage) {
    const Point sample{x + 0.5, y + 0.5};
    double shadow = 0;
    double rim = 0;
    for (const auto& segment : fractures) {
        if (segment.stage > stage) {
            continue;
        }
        const double width = 0.65 + 0.16 * (stage - segment.stage);
        shadow = std::max(shadow, unit(width + 0.40 - distance(sample, segment)));
        rim = std::max(rim, unit(width + 0.35 - distance({sample.x, sample.y - 1.12}, segment)));
    }
    const double rimVisible = rim * (1.0 - shadow);
    const double alpha = 224 * shadow + 112 * rimVisible;
    return pixel(mix({16, 12, 16}, {211, 191, 157}, rimVisible / std::max(0.01, rimVisible + shadow)),
                 alpha);
}

Pixel texture(std::size_t layer, int x, int y) {
    switch (layer) {
    case 0: return pixel(grass(x, y));
    case 1: return pixel(groundSide(x, y, false));
    case 2: return pixel(dirt(x, y));
    case 3: return pixel(rock(x, y, {61, 70, 77}, {159, 158, 148}, 4, 31));
    case 4: return pixel(sand(x, y));
    case 5: return pixel(water(x, y));
    case 6: return pixel(bark(x, y));
    case 7: return pixel(logTop(x, y));
    case 8: return pixel(leaves(x, y));
    case 9: return pixel(snow(x, y));
    case 10: return pixel(planks(x, y));
    case 11: return pixel(rock(x, y, {27, 28, 32}, {102, 106, 105}, 7, 141));
    case 12: return pixel(groundSide(x, y, true));
    case 21: return pixel(brick(x, y));
    case 22: return pixel(copper(x, y));
    case 23: return pixel(rock(x, y, {32, 42, 53}, {105, 117, 126}, 6, 151));
    default: return crack(x, y, static_cast<int>(layer) - 13);
    }
}

void writeTexture(const std::filesystem::path& filename, std::size_t layer) {
    std::array<Pixel, size * size> pixels;
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            pixels[y * size + x] = texture(layer, x, y);
        }
    }

    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    image.width = size;
    image.height = size;
    image.format = PNG_FORMAT_RGBA;
    if (!png_image_write_to_file(&image, filename.string().c_str(), 0, pixels.data(), 0, nullptr)) {
        const std::string error = image.message;
        png_image_free(&image);
        throw std::runtime_error("Cannot write " + filename.string() + ": " + error);
    }
    png_image_free(&image);
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: texture-generator output-directory\n";
        return 2;
    }
    try {
        const std::filesystem::path directory(argv[1]);
        std::filesystem::create_directories(directory);
        for (std::size_t layer = 0; layer < mk::textureNames.size(); ++layer) {
            writeTexture(directory / (std::string(mk::textureNames[layer]) + ".png"), layer);
        }
        std::cout << "Wrote " << mk::textureNames.size() << " original " << size << " x " << size
                  << " textures\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
