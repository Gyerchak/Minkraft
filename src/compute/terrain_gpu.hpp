#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vulkan/vulkan_core.h>

namespace mk {
struct SurfacePoint {
    double x, y, z, lat;
};

struct SurfaceResult {
    int h, biome;
};

class TerrainGpu {
  public:
    static constexpr std::size_t capacity = 16 * 34 * 34;

    explicit TerrainGpu(int deviceIndex, VkInstance rendererInstance);
    ~TerrainGpu();

    std::string description() const;
    void generate(std::span<const SurfacePoint> points, std::span<SurfaceResult> results, std::uint32_t seed,
                  double scale, double relief, bool endless);

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace mk
