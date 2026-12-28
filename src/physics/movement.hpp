#pragma once
#include "world.hpp"
#include <functional>
#include <optional>

namespace mk {
struct Input {
  double right{}, forward{};
  bool up{}, down{}, sprint{};
};
struct Hit {
  Cell cell, previous;
  int block;
  double distance;
};
using Query = std::function<int(Cell)>;

struct Player {
  D pos{.5, 50, .5};
  double yaw = 0, pitch = -.12;
  bool flying = false, grounded = false, wet = false;
  double vy = 0;

  D eyes() const;
  D front() const;
  bool overlaps(Cell cell) const;
  void move(Input input, double dt, const Query &query);
  std::optional<Hit> ray(const Query &query, double reach) const;
};
} // namespace mk
