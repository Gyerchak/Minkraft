#ifdef MK_LIFE_SELFTEST
#include "life.hpp"
#include <cassert>
#include <cmath>
#include <cstring>
#include <glm/ext/matrix_clip_space.hpp>
#include <iostream>

int main() {
  using namespace mk;
  using V = glm::dvec3;
  Life sim(8173);
  V origin{0, 1, 0};
  auto ocean = [](int, int) { return -2000; };
  auto flat = [](int, int) { return 0; };
  sim.step(.05, origin, ocean, false);
  assert(sim.mesh(origin, {}).empty());
  Actor peer{origin, 0, 0x125abe};
  auto avatar = sim.mesh(origin, {&peer, 1});
  assert(!avatar.empty());
  peer.face = std::string(64, 'g');
  assert(sim.mesh(origin, {&peer, 1}).size() == avatar.size());
  peer.face = "1111111112222221123333213333333330433403333553333336633333333333";
  auto portrait = sim.mesh(origin, {&peer, 1});
  auto point = [](Vertex v) { return V{v.x, v.y, v.z}; };
  double top = 0, bottom = 2;
  int eyes = 0;
  for (size_t i = 0; i < portrait.size(); i += 3) {
    auto a = point(portrait[i]), b = point(portrait[i + 1]), c = point(portrait[i + 2]);
    unsigned face = portrait[i].info >> 8;
    assert(glm::cross(b - a, c - a)[face / 2] * (face % 2 ? -1 : 1) > 0);
    if (face != 5)
      continue;
    if (portrait[i].color == 0xff252855u)
      top = std::max(top, a.y);
    if (portrait[i].color == 0xff3f2f83u)
      bottom = std::min(bottom, a.y);
    if (portrait[i].color == 0xff686512u)
      ++eyes;
  }
  assert(eyes == 4 && top > 1.75 && bottom < 1.46);
  auto vp = glm::perspectiveRH_ZO(glm::radians(70.f), 1.6f, .06f, 1000.f);
  vp[1][1] *= -1;
  std::vector<Vertex> visible;
  peer.feet = {0, 0, 20};
  sim.drawVisible(visible, origin, {&peer, 1}, vp);
  assert(visible.empty());
  peer.feet = {100, 0, -10};
  sim.drawVisible(visible, origin, {&peer, 1}, vp);
  assert(visible.empty());
  auto compare = [&](const std::vector<Vertex> &full) {
    assert(!visible.empty() && visible.size() < full.size());
    size_t cursor = 0;
    for (size_t i = 0; i < full.size(); i += 3) {
      if (cursor < visible.size() && std::memcmp(&full[i], &visible[cursor], 3 * sizeof(Vertex)) == 0) {
        cursor += 3;
      } else {
        // Every skipped triangle on this in-view actor must be back-facing
        // both on a plane and at the smallest supported planetary radius.
        for (double radius : {0., 10000.}) {
          auto bend = [&](Vertex v) {
            V p = point(v);
            double d2 = p.x * p.x + p.z * p.z;
            if (radius)
              p.y -= d2 / (radius + std::sqrt(radius * radius - d2));
            return p;
          };
          V a = bend(full[i]), b = bend(full[i + 1]), c = bend(full[i + 2]);
          assert(glm::dot(a, glm::cross(b - a, c - a)) >= 0.);
        }
      }
    }
    assert(cursor == visible.size());
  };
  for (double distance : {3., 12., 60., 178.}) {
    peer.feet = {.11, 0., -distance};
    for (int angle = 0; angle < 30; angle++) {
      peer.yaw = .21 * angle;
      sim.step(.05, origin, ocean, false);
      auto full = sim.mesh(origin, {&peer, 1});
      sim.drawVisible(visible, origin, {&peer, 1}, vp);
      compare(full);
    }
  }
  auto capacity = visible.capacity();
  sim.drawVisible(visible, origin, {}, vp);
  assert(visible.empty() && visible.capacity() == capacity);
  for (int i = 0; i < 45; i++)
    sim.step(.05, origin, flat, true);
  auto animals = sim.mesh(origin, {});
  assert(!animals.empty() && sim.damage() == 0);
  for (size_t i = 0; i < animals.size(); i += 3) {
    auto a = point(animals[i]), b = point(animals[i + 1]), c = point(animals[i + 2]);
    auto face = animals[i].info >> 8;
    assert(face < 6 && (animals[i].info & 255) == 255);
    assert(glm::cross(b - a, c - a)[face / 2] * (face % 2 ? -1 : 1) > 0);
  }
  V behind{0, 2, 42};
  sim.drawVisible(visible, behind, {}, vp);
  compare(sim.mesh(behind, {}));
  V aim = glm::normalize(point(animals[0]) + point(animals[1]) + point(animals[2]));
  assert(!sim.hit(origin, aim, 1));
  for (int i = 0; i < 3; i++)
    assert(sim.hit(origin, aim, 22));
  assert(sim.mesh(origin, {}).size() < animals.size());
  Life island(432);
  for (int i = 0; i < 500; i++)
    island.step(
        .05, origin, [](int x, int z) { return std::abs(x) < 10 && std::abs(z) < 10 ? 0 : -2000; }, true);
  auto survivors = island.mesh(origin, {});
  assert(!survivors.empty());
  for (auto v : survivors)
    assert(std::abs(v.x) < 12 && std::abs(v.z) < 12);
  Life orchard(731);
  auto trunks = [](int x, int z) { return x % 6 == 0 && z % 6 == 0 ? -2000 : 0; };
  for (int tick = 0; tick < 200; tick++) {
    orchard.step(.05, origin, trunks, true);
    auto herd = orchard.mesh(origin, {});
    assert(!herd.empty());
    for (auto v : herd)
      assert(trunks(int(std::floor(v.x)), int(std::floor(v.z))) == 0);
  }
  Life combat(42);
  for (int i = 0; i < 400; i++)
    combat.step(.05, origin, flat, false);
  assert(combat.damage() > 0);
  assert(combat.damage() == 0);
  combat.step(.05, origin, flat, true);
  assert(combat.mesh(origin, {}).size() == animals.size());
  std::cout << "Life selftest passed\n";
}
#endif
