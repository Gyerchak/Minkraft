#ifdef MK_PHYSICS_SELFTEST
#include "movement.hpp"
#include <cassert>
#include <cmath>
#include <iostream>
#include <numbers>

int main() {
  using namespace mk;
  constexpr double halfPi = std::numbers::pi / 2;
  auto close = [](double a, double b) { return std::abs(a - b) < 1e-6; };
  auto floor = [](Cell c) { return c.y < 0 ? Stone : Air; };
  Player p;
  p.pos = {-.5, 0, -.5};
  p.pitch = -halfPi;
  auto hit = p.ray(floor, 4);
  assert((hit && hit->cell == Cell{-1, -1, -1} && hit->previous == Cell{-1, 0, -1} &&
          close(hit->distance, 1.62)));
  assert(!p.ray(floor, 1.6));
  p.pitch = halfPi;
  hit = p.ray([](Cell c) { return c.y == 3 ? Brick : Air; }, 2);
  assert(hit && hit->cell.y == 3 && hit->previous.y == 2 && close(hit->distance, 1.38));
  p.pitch = 0;
  hit = p.ray([](Cell c) { return c.z == -2 ? Water : c.z == -3 ? Torch : Air; }, 2);
  assert(hit && hit->block == Torch && close(hit->distance, 1.5));
  p.yaw = -halfPi;
  auto wall = [](Cell c) { return c.x < -2 ? Bedrock : c.y < 0 ? Stone : Air; };
  p.move({.forward = 1, .sprint = true}, .7, wall);
  assert(close(p.pos.x, -1.7) && p.grounded && !p.overlaps({-3, 0, -1}) && p.overlaps({-2, 0, -1}));
  p.flying = true;
  p.move({.forward = 1, .up = true, .sprint = true}, .5, wall);
  assert(close(p.pos.x, -1.7) && p.pos.y > 20 && !p.grounded);
  p.pos.y = 9089;
  p.move({.up = true}, .3, wall);
  assert(close(p.pos.y, 9090));
  Player a, b;
  a.pos = b.pos = {.5, 0, .5};
  for (int i = 0; i < 15; i++)
    a.move({.forward = 1, .up = i == 0}, 1. / 30, floor);
  for (int i = 0; i < 72; i++)
    b.move({.forward = 1, .up = i == 0}, 1. / 144, floor);
  assert(glm::distance(a.pos, b.pos) < 1e-6 && a.pos.y > .9);
  a.move({}, 1, floor);
  assert(a.grounded && close(a.pos.y, 0) && a.vy == 0);
  auto ceiling = [](Cell c) { return c.y < 0 || c.y == 2 ? Stone : Air; };
  a.move({.up = true}, .03, ceiling);
  assert(a.pos.y <= .200001 && a.vy == 0);
  a.pos = {.5, 0, .5};
  a.move({.forward = 1, .down = true}, 1, [](Cell c) { return c.z >= 0 && c.y < 0 ? Dirt : Air; });
  assert(a.grounded && a.pos.z >= -.3 && a.pos.z < 0);
  a.move({.up = true}, .25, [](Cell) { return Water; });
  assert(a.wet && !a.grounded && a.pos.y > .45);
  a.pos = {.5, 100, .5};
  a.move({}, 1.5, floor);
  a.move({}, 2, floor);
  assert(a.grounded && close(a.pos.y, 0));
  std::cout << "Physics selftest passed\n";
}
#endif
