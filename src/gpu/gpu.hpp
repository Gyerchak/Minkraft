#pragma once

#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <span>
#include <string>

struct SDL_Window;

namespace mk {
struct Vertex {
  float x, y, z;
  uint32_t color, info;
};
struct Push {
  glm::mat4 vp;
  glm::vec4 offset, sun, params, extra;
};
struct Draw {
  uint64_t id;
  glm::vec3 offset;
};

class TerrainGpu;
class Gpu {
public:
  explicit Gpu(SDL_Window *window, bool vsync = true, std::span<const uint32_t> tiles = {},
               uint32_t tileSize = 16, bool timing = false, int deviceIndex = -1);
  static std::string devices();
  int deviceIndex() const;
  std::unique_ptr<TerrainGpu> terrainDevice(int requested) const;
  std::string description() const;
  ~Gpu();
  void upload(uint64_t id, std::span<const Vertex> triangles);
  void uploadQuads(uint64_t id, std::span<const Vertex> quads);
  double lastGpuMs() const;
  uint32_t lastMdiCalls() const;
  void lights(std::span<const glm::vec4> points);
  void erase(uint64_t id);
  void render(const Push &push, std::span<const Draw> draws, std::span<const Vertex> hud,
              const char *screenshot = nullptr, uint64_t savedHud = 0);

private:
  struct Impl;
  std::unique_ptr<Impl> impl;
};
} // namespace mk
