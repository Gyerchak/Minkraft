#include "movement.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace mk {
namespace {
constexpr double radius = .3, height = 1.8, epsilon = 1e-7;
constexpr D low{-radius, 0, -radius}, high{radius, height, radius};
bool solid(int b) { return b != Air && b != Water && b != Torch; }
Cell cellAt(I p) { return {p.x, p.y, p.z}; }

// Query only occupied voxel layers, excluding faces in exact contact.
template <class Predicate> bool anyBlock(D lower, D upper, const Query &query, Predicate test) {
  I a = glm::floor(lower + epsilon), b = glm::floor(upper - epsilon);
  for (int x = a.x; x <= b.x; ++x)
    for (int z = a.z; z <= b.z; ++z)
      for (int y = a.y; y <= b.y; ++y)
        if (test(query({x, y, z})))
          return true;
  return false;
}
bool support(D pos, const Query &query) {
  return anyBlock(pos + low - D{0, .001, 0}, pos + D{radius, 0, radius}, query, solid);
}
bool inWater(D pos, const Query &query) {
  return anyBlock(pos + low, pos + high, query, [](int b) { return b == Water; });
}

// Each substep travels less than a block. Check the newly entered slab and
// clamp against its boundary, allowing the other axes to slide independently.
bool advance(D &pos, int axis, double distance, const Query &query, bool guard = false) {
  if (distance == 0)
    return false;
  D next = pos;
  next[axis] += distance;
  bool positive = distance > 0;
  double edge = positive ? high[axis] : low[axis];
  double bias = positive ? -epsilon : epsilon;
  double plane = std::floor(next[axis] + edge + bias);
  bool collision = false;
  if (plane != std::floor(pos[axis] + edge + bias)) {
    D lower = next + low, upper = next + high;
    lower[axis] = plane;
    upper[axis] = plane + 1;
    if (anyBlock(lower, upper, query, solid)) {
      next[axis] = plane + (positive ? 0. : 1.) - edge;
      collision = true;
    }
  }
  if (!guard || support(next, query))
    pos = next;
  return collision;
}
} // namespace

D Player::eyes() const { return pos + D{0, 1.62, 0}; }
D Player::front() const {
  return {std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch)};
}
bool Player::overlaps(Cell cell) const {
  const D p{cell.x, cell.y, cell.z};
  return glm::all(glm::greaterThan(pos + high, p + epsilon)) &&
         glm::all(glm::lessThan(pos + low, p + (1. - epsilon)));
}

void Player::move(Input input, double dt, const Query &query) {
  const double c = std::cos(yaw), s = std::sin(yaw);
  D wish{c * input.right + s * input.forward, 0, s * input.right - c * input.forward};
  wish /= std::max(1., glm::length(wish));
  grounded = support(pos, query);
  wet = inWater(pos, query);
  if (flying)
    vy = 0;
  if (!(dt > 0) || !std::isfinite(dt))
    return;
  const double duration = std::min(dt, 2.);
  const int steps = int(std::ceil(duration * 120.));
  const double h = duration / steps;
  for (int i = 0; i < steps; i++) {
    const bool sneak = input.down && !flying && !wet;
    const double speed = flying         ? (input.sprint ? 45. : 13.)
                         : wet          ? 3.1
                         : sneak        ? 1.55
                         : input.sprint ? 6.6
                                        : 4.45;
    const bool guard = sneak && grounded && !input.up;
    advance(pos, 0, wish.x * speed * h, query, guard);
    advance(pos, 2, wish.z * speed * h, query, guard);

    double dy;
    if (flying) {
      dy = (int(input.up) - int(input.down)) * speed * h;
    } else if (wet) {
      const double target = input.up ? 4.7 : input.down ? -4. : -1.35;
      vy += (target - vy) * (1. - std::exp(-8. * h));
      dy = vy * h;
    } else {
      if (i == 0 && grounded && input.up)
        vy = 8.5;
      const double initial = vy;
      vy = std::max(vy - 26. * h, -48.);
      dy = (initial + vy) * .5 * h;
    }
    if (advance(pos, 1, dy, query))
      vy = 0;
    if (pos.y > 9090.) {
      pos.y = 9090.;
      vy = 0;
    }
    grounded = support(pos, query);
    wet = inWater(pos, query);
  }
}

std::optional<Hit> Player::ray(const Query &query, double reach) const {
  if (!std::isfinite(reach) || reach < 0)
    return {};
  const D origin = eyes(), direction = front();
  I cell = glm::floor(origin), step{};
  D delta{}, boundary{};
  for (int axis = 0; axis < 3; ++axis) {
    double d = direction[axis];
    if (std::abs(d) < 1e-14) {
      delta[axis] = boundary[axis] = std::numeric_limits<double>::infinity();
      continue;
    }
    step[axis] = d > 0 ? 1 : -1;
    delta[axis] = std::abs(1. / d);
    boundary[axis] = (cell[axis] + (d > 0 ? 1. : 0.) - origin[axis]) / d;
  }
  Cell previous = cellAt(cell);
  double distance = 0;
  while (distance <= reach) {
    Cell current = cellAt(cell);
    int id = query(current);
    if (id != Air && id != Water)
      return Hit{current, previous, id, distance};
    previous = current;
    // Single-axis steps preserve an adjacent placement cell even at corner ties.
    int axis = boundary.x <= boundary.y ? 0 : 1;
    if (boundary.z < boundary[axis])
      axis = 2;
    distance = boundary[axis];
    boundary[axis] += delta[axis];
    cell[axis] += step[axis];
  }
  return {};
}
} // namespace mk
