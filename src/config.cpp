#include "config.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
namespace mk {
namespace fs = std::filesystem;
Rules::Rules() {
    mat[Grass] = {"GRASS", 0};
    mat[Dirt] = {"DIRT", 2};
    mat[Stone] = {"STONE", 3, ~0u, 3};
    mat[Sand] = {"SAND", 4};
    mat[Planks] = {"PLANKS", 10};
    mat[Log] = {"LOG", 6, ~0u, 2};
    mat[Snow] = {"SNOW", 9};
    mat[Brick] = {"BRICK", 21, ~0u, 2};
    mat[Copper] = {"COPPER", 22, ~0u, 3};
    mat[Basalt] = {"BASALT", 23, ~0u, 4};
    mat[Torch] = {"TORCH", 6, ~0u, .4, 12};
    mat[Coal] = {"COAL", 22, rgb(0x484951), 2};
    mat[Iron] = {"IRON", 22, rgb(0xe4ddcd), 3};
    mat[Gold] = {"GOLD", 22, rgb(0xffca4e), 4};
    mat[Leaves] = {"LEAVES", 8, ~0u, .3};
    mat[Water] = {"WATER", 5};
    mat[Bedrock] = {"BEDROCK", 11};
    palette = {Grass, Dirt, Stone, Planks, Log, Brick, Sand, Snow, Torch, Copper, Basalt, Coal, Iron, Gold};
}
static std::string trim(std::string s) {
    auto p = s.find_first_not_of(" \t\r\n");
    if (p == s.npos)
        return {};
    return s.substr(p, s.find_last_not_of(" \t\r\n") - p + 1);
}
std::map<std::string, std::string> values(const fs::path &path) {
    std::ifstream in(path);
    if (!in)
        throw std::runtime_error("Cannot read " + path.string());
    std::map<std::string, std::string> result;
    for (std::string line; std::getline(in, line);) {
        line = trim(line.substr(0, line.find('#')));
        if (line.empty())
            continue;
        auto p = line.find('=');
        if (p == line.npos)
            throw std::runtime_error("Expected key=value in " + path.string());
        result[trim(line.substr(0, p))] = trim(line.substr(p + 1));
    }
    return result;
}
void Rules::read(const fs::path &path) {
    auto entries = values(path);
    auto field = [&](std::string_view key, auto &target) {
        auto it = entries.find(std::string(key));
        if (it == entries.end())
            return;
        if constexpr (std::is_same_v<std::decay_t<decltype(target)>, std::string>) {
            target = it->second;
        } else {
            std::istringstream input(it->second);
            if (!(input >> target) || input.peek() != EOF)
                throw std::runtime_error(path.string() + ": invalid value for " + it->first);
        }
        entries.erase(it);
    };
    field("gpuIndex", gpuIndex);
    field("terrainGpu", terrainGpu);
    field("workers", workers);
    field("cacheMiB", cacheMiB);
    field("mode", mode);
    field("style", style);
    field("seed", seed);
    field("radius", radius);
    field("limit", limit);
    field("flatHeight", flatHeight);
    field("distance", distance);
    field("quality", quality);
    field("fov", fov);
    field("width", width);
    field("height", height);
    field("uploads", uploads);
    field("tileSize", tileSize);
    field("dayMinutes", dayMinutes);
    field("seasonDays", seasonDays);
    field("port", port);
    field("voice", voice);
    field("latitude", latitude);
    field("longitude", longitude);
    field("relief", relief);
    field("scale", scale);
    field("trees", trees);
    field("ores", ores);
    field("breakTime", breakTime);
    field("reach", reach);
    field("placeDelay", placeDelay);
    field("sensitivity", sensitivity);
    field("vsync", vsync);
    field("fullscreen", fullscreen);
    field("mobs", mobs);
    field("peaceful", peaceful);
    field("cycle", cycle);
    field("clouds", clouds);
    field("showHud", showHud);
    field("caves", caves);
    field("pack", pack);
    field("language", language);
    field("name", name);
    field("skin", skin);
    field("host", host);
    field("mods", mods);
    field("cop", cop);
    field("gebco", gebco);
    if (!entries.empty())
        throw std::runtime_error(path.string() + ": unknown setting " + entries.begin()->first);
}
void Rules::finish() {
    playerColor = rgb(std::stoul(values(skin).at("color"), nullptr, 16));
    if (!mods.empty() && fs::exists(mods)) {
        std::vector<fs::path> files;
        for (auto &f : fs::directory_iterator(mods))
            if (f.path().extension() == ".mod")
                files.push_back(f.path());
        std::ranges::sort(files);
        for (auto &f : files) {
            auto v = values(f);
            int id = std::stoi(v.at("id"));
            Material m{v.at("name"), v.contains("texture") ? 3 : std::stoi(v.at("tile")),
                       rgb(std::stoul(v.at("color"), nullptr, 16)), std::stof(v.at("hardness")),
                       std::stoi(v.at("light"))};
            if (id < 15 || id > 31 || !mat[id].name.empty() || m.name.empty() || m.tile < 0 || m.tile > 23 ||
                (m.tile >= 13 && m.tile <= 20) || !(m.hardness > 0 && m.hardness <= 100) || m.light < 0 ||
                m.light > 20)
                throw std::runtime_error("Invalid or duplicate mod " + f.string());
            if (v.contains("texture")) {
                fs::path file = v.at("texture");
                if (file.empty() || file.has_parent_path() || file.extension() != ".png")
                    throw std::runtime_error("Use a local PNG filename in " + f.string());
                m.tile = 24 + int(modTextures.size());
                modTextures.push_back((f.parent_path() / file).string());
            }
            mat[id] = m;
            palette.push_back(id);
        }
    }
    validate();
}
void Rules::validate() const {
#define RANGE(f, l, h)                                                                                       \
    if (!(f >= l && f <= h))                                                                                 \
    throw std::runtime_error("Setting out of range: " #f)
    RANGE(gpuIndex, -1, 255);
    RANGE(terrainGpu, -2, 255);
    RANGE(workers, 0, 64);
    RANGE(cacheMiB, 0, 4096);
    RANGE(mode, 0, 3);
    RANGE(style, 0, 2);
    RANGE(radius, 10000, 100000000);
    RANGE(limit, 0, 1000000000);
    RANGE(flatHeight, Bottom + 1, Top - 10);
    RANGE(distance, 4, MaxDistance);
    RANGE(quality, 0, MaxQuality);
    RANGE(fov, 40, 105);
    RANGE(width, 640, 7680);
    RANGE(height, 360, 4320);
    RANGE(uploads, 1, 128);
    RANGE(tileSize, 8, 512);
    if (!std::has_single_bit(unsigned(tileSize)))
        throw std::runtime_error("tileSize must be a power of two");
    RANGE(dayMinutes, 1, 1440);
    RANGE(seasonDays, 1, 365);
    RANGE(port, 1, 65535);
    RANGE(voice, 0, 2);
    RANGE(latitude, -90, 90);
    RANGE(longitude, -180, 180);
    RANGE(relief, .05, 8);
    RANGE(scale, .1, 20);
    RANGE(trees, 0, 5);
    RANGE(ores, 0, 5);
    RANGE(breakTime, .01, 60);
    RANGE(reach, 1, 20);
    RANGE(placeDelay, .04, 10);
    RANGE(sensitivity, .01, 2);
#undef RANGE
}
std::string Rules::key() const {
    std::ostringstream s;
    s << std::setprecision(17) << "v1 " << mode << ' ' << seed << ' ' << radius << ' ' << limit << ' '
      << flatHeight << ' ' << latitude << ' ' << longitude << ' ' << relief << ' ' << scale << ' ' << trees
      << ' ' << ores << ' ' << caves;
    for (auto &m : mat)
        s << ' ' << m.name << ' ' << m.color << ' ' << m.tile << ' ' << m.light << ' ' << m.hardness;
    uint64_t hash = 14695981039346656037ull;
    for (unsigned char c : s.str())
        hash = (hash ^ c) * 1099511628211ull;
    return std::to_string(hash);
}
} // namespace mk
