#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace mk {
enum Mode { Planet, Real, Flat, Endless };
enum Style { Creative, Survival, Explorer };
enum Block : uint8_t {
    Air,
    Grass,
    Dirt,
    Stone,
    Sand,
    Planks,
    Log,
    Snow,
    Brick,
    Copper,
    Basalt,
    Torch,
    Coal,
    Iron,
    Gold,
    Leaves = 32,
    Water,
    Bedrock
};
inline constexpr int MaxDistance = 1024, MaxQuality = 5, MaxStep = MaxDistance * 16 / 64;
inline constexpr int Bottom = -1300, Top = 9000;
inline constexpr std::array modes{"PLANET", "EARTH", "FLAT", "ENDLESS"};
inline constexpr std::array styles{"CREATIVE", "SURVIVAL", "EXPLORER"};
constexpr uint32_t rgb(unsigned hex, unsigned a = 255) {
    return ((hex & 255) << 16) | (hex & 0xff00) | ((hex >> 16) & 255) | a << 24;
}
struct Material {
    std::string name;
    int tile = 3;
    uint32_t color = 0xffffffff;
    float hardness = 1;
    int light = 0;
};
struct Rules {
    int gpuIndex = -1, terrainGpu = -1, workers = 0, cacheMiB = 64;
    int mode = Planet, style = Creative, seed = 35067, radius = 6371000, limit = 0, flatHeight = 15;
    int distance = 64, quality = 1, fov = 70, width = 1280, height = 720, uploads = 8, tileSize = 64;
    int dayMinutes = 48, seasonDays = 8, port = 27470, voice = 1;
    double latitude = 49.201, longitude = 20.071, relief = 1, scale = 1, trees = 1, ores = 1, breakTime = .48,
           reach = 6, placeDelay = .16, sensitivity = .13;
    bool vsync = true, fullscreen = false, mobs = true, peaceful = false, cycle = true, clouds = true,
         showHud = true, caves = true;
    std::string pack = "packs/default", language = "en", name = "Rover", skin = "skins/amber.ini", host = "",
                mods = "mods";
    std::string cop = "/drive/internal/HUB/COP30/COP30_hh.vrt",
                gebco = "/drive/internal/HUB/GEBCO/GEBCO_2024.nc";
    uint32_t playerColor = rgb(0xff9940);
    std::array<Material, 35> mat{};
    std::vector<int> palette;
    std::vector<std::string> modTextures;
    Rules();
    void read(const std::filesystem::path &);
    void finish();
    void validate() const;
    bool round() const { return mode == Planet || mode == Real; }
    std::string key() const;
};
std::map<std::string, std::string> values(const std::filesystem::path &);
} // namespace mk
