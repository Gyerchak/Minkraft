#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mk {

inline constexpr std::array<std::string_view, 24> textureNames{
    "grass_top",       "grass_side", "dirt",   "stone",  "sand",   "water",
    "log_side",        "log_top",    "leaves", "snow",   "planks", "bedrock",
    "grass_snow_side", "crack0",     "crack1", "crack2", "crack3", "crack4",
    "crack5",          "crack6",     "crack7", "brick",  "copper", "basalt"};

// Each layer contains size*size pixels in contiguous R,G,B,A byte order.
std::vector<std::uint32_t> loadPack(const std::string &directory, unsigned size,
                                    const std::vector<std::string> &extra = {});

} // namespace mk
