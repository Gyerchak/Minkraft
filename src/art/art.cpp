#include "art.hpp"

#include <png.h>

#include <algorithm>
#include <bit>
#include <filesystem>
#include <span>
#include <stdexcept>

namespace mk {
namespace {

struct PngImage {
    png_image data{};

    PngImage() { data.version = PNG_IMAGE_VERSION; }
    ~PngImage() { png_image_free(&data); }
    PngImage(const PngImage &) = delete;
    PngImage &operator=(const PngImage &) = delete;
};

struct Tile {
    std::vector<std::uint32_t> pixels;
    unsigned size;
};

Tile readPng(const std::filesystem::path &path) {
    PngImage image;
    const std::string filename = path.string();
    if (!png_image_begin_read_from_file(&image.data, filename.c_str())) {
        throw std::runtime_error("Cannot open texture " + filename + ": " + image.data.message);
    }

    const unsigned size = image.data.width;
    if (!std::has_single_bit(size) || size != image.data.height || size > 4096) {
        throw std::runtime_error("Texture must be a square power of two and at most 4096 pixels per side: " +
                                 filename);
    }
    image.data.format = PNG_FORMAT_RGBA;
    Tile tile{std::vector<std::uint32_t>(static_cast<std::size_t>(size) * size), size};
    if (!png_image_finish_read(&image.data, nullptr, tile.pixels.data(), 0, nullptr)) {
        throw std::runtime_error("Cannot decode texture " + filename + ": " + image.data.message);
    }
    return tile;
}

void resize(const Tile &tile, unsigned size, std::span<std::uint32_t> output) {
    if (tile.size == size) {
        std::ranges::copy(tile.pixels, output.begin());
        return;
    }
    if (tile.size < size) {
        for (unsigned y = 0; y < size; ++y) {
            for (unsigned x = 0; x < size; ++x) {
                const unsigned sx = (2 * x + 1) * tile.size / (2 * size);
                const unsigned sy = (2 * y + 1) * tile.size / (2 * size);
                output[y * size + x] = tile.pixels[sy * tile.size + sx];
            }
        }
        return;
    }

    // Area filtering uses premultiplied weights so transparent texels do not
    // tint the edges of the crack overlays.
    const auto *source = reinterpret_cast<const unsigned char *>(tile.pixels.data());
    auto *target = reinterpret_cast<unsigned char *>(output.data());
    const auto area = static_cast<std::uint64_t>(tile.size) * tile.size;
    for (unsigned y = 0; y < size; ++y) {
        const unsigned top = y * tile.size;
        const unsigned bottom = top + tile.size;
        for (unsigned x = 0; x < size; ++x) {
            const unsigned left = x * tile.size;
            const unsigned right = left + tile.size;
            std::array<std::uint64_t, 4> sums{};
            for (unsigned sy = top / size; sy * size < bottom; ++sy) {
                const unsigned height = std::min(bottom, (sy + 1) * size) - std::max(top, sy * size);
                for (unsigned sx = left / size; sx * size < right; ++sx) {
                    const unsigned width = std::min(right, (sx + 1) * size) - std::max(left, sx * size);
                    const auto *pixel = source + 4 * (sy * tile.size + sx);
                    const auto alpha = static_cast<std::uint64_t>(width) * height * pixel[3];
                    for (int channel = 0; channel < 3; ++channel) {
                        sums[channel] += alpha * pixel[channel];
                    }
                    sums[3] += alpha;
                }
            }
            auto *pixel = target + 4 * (y * size + x);
            pixel[3] = static_cast<unsigned char>((sums[3] + area / 2) / area);
            if (sums[3] > 0) {
                for (int channel = 0; channel < 3; ++channel) {
                    pixel[channel] = static_cast<unsigned char>((sums[channel] + sums[3] / 2) / sums[3]);
                }
            }
        }
    }
}

} // namespace

std::vector<std::uint32_t> loadPack(const std::string &directory, unsigned size,
                                    const std::vector<std::string> &extra) {
    if (size < 8 || size > 512 || !std::has_single_bit(size)) {
        throw std::invalid_argument("Texture size must be a power of two from 8 to 512");
    }
    const auto path = std::filesystem::weakly_canonical(directory);
    constexpr std::size_t stoneLayer = 3;
    constexpr std::size_t legacyLayers = 21;
    bool legacy = path.filename() == "textures";
    for (std::size_t layer = legacyLayers; legacy && layer < textureNames.size(); ++layer) {
        if (std::filesystem::exists(path / (std::string(textureNames[layer]) + ".png"))) {
            legacy = false;
        }
    }

    const auto area = static_cast<std::size_t>(size) * size;
    std::vector<std::uint32_t> pixels(area * (textureNames.size() + extra.size()));
    const std::span output(pixels);
    for (std::size_t layer = 0; layer < textureNames.size(); ++layer) {
        const auto destination = output.subspan(layer * area, area);
        if (legacy && layer >= legacyLayers) {
            std::ranges::copy(output.subspan(stoneLayer * area, area), destination.begin());
            continue;
        }
        const auto tile = readPng(path / (std::string(textureNames[layer]) + ".png"));
        legacy = legacy && tile.size == 16;
        resize(tile, size, destination);
    }
    for (size_t i = 0; i < extra.size(); ++i)
        resize(readPng(extra[i]), size, output.subspan((textureNames.size() + i) * area, area));
    return pixels;
}

} // namespace mk
