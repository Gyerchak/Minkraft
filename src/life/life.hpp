#pragma once
#include "gpu/gpu.hpp"
#include <functional>
#include <string>
#include <vector>

namespace mk {
struct Actor {
  glm::dvec3 feet;
  double yaw;
  uint32_t color;
  std::string face{};
};

class Life {
public:
  explicit Life(uint64_t seed);
  ~Life();
  void step(double dt, glm::dvec3 player, std::function<int(int, int)> surface, bool peaceful);
  std::vector<Vertex> mesh(glm::dvec3 eye, std::span<const Actor> peers) const;
  void drawVisible(std::vector<Vertex> &out, glm::dvec3 eye, std::span<const Actor> peers,
                   const glm::mat4 &vp) const;
  int damage();
  bool hit(glm::dvec3 eye, glm::dvec3 unitDir, double reach);

private:
  struct State;
  std::unique_ptr<State> state;
};
} // namespace mk
