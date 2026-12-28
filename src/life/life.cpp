#include "life.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <random>
#include <string_view>
#include <utility>

namespace mk {
namespace {
using V = glm::dvec3;
using M = glm::dmat3;
using Color = uint32_t;
enum Kind { Cow, Sheep, Horse, Zombie, Skeleton, Player };
constexpr bool hostile(Kind k) { return k == Zombie || k == Skeleton; }
constexpr double tau = 2 * std::numbers::pi;
constexpr Color rgb(Color c) { return 0xff000000u | ((c & 255u) << 16) | (c & 0xff00u) | (c >> 16); }
constexpr Color dark = rgb(0x282431), white = rgb(0xffefd7);
constexpr Color shade(Color c) { return ((c & 0xfefefeu) >> 1) | 0xff000000u; }
struct Palette {
  Color skin, hair, trousers, boot;
};
constexpr Palette styles[] = {{rgb(0xaa6444), rgb(0x332332), rgb(0x304357), rgb(0x392937)},
                              {rgb(0xf3b282), rgb(0x9e4724), rgb(0x39435e), rgb(0x542e21)},
                              {rgb(0x784231), rgb(0x211c29), rgb(0x293949), rgb(0x251920)},
                              {rgb(0xe4a878), rgb(0x50302c), rgb(0x3c4748), rgb(0x3e3029)}};
M turn(double angle) {
  const double c = std::cos(angle), s = std::sin(angle);
  return {{c, 0, s}, {0, 1, 0}, {-s, 0, c}};
}
M tilt(double angle) {
  const double c = std::cos(angle), s = std::sin(angle);
  return {{1, 0, 0}, {0, c, s}, {0, -s, c}};
}
struct Mob {
  Kind kind;
  V feet;
  double yaw, heading, phase;
  double speed = 0, decision = 0, cooldown = 1, hurt = 0, flee = 0;
  int hp = 3;
};
struct Part {
  V center, half;
  M frame;
  Color color;
  std::string_view pixels{};
};

constexpr Color swatch[] = {rgb(0xffefd7), rgb(0x552825), rgb(0xae5028), rgb(0xf1ad78),
                            rgb(0x126568), rgb(0xc16d4b), rgb(0x832f3f), rgb(0x201e2a),
                            rgb(0xa06448), rgb(0xe4a13b), rgb(0x784128), rgb(0x602630),
                            rgb(0xf3da99), rgb(0x42934b), rgb(0x3381ce), rgb(0x423e47)};
constexpr std::string_view digits = "0123456789abcdef";
Color pixel(char code) { return swatch[digits.find(code)]; }

// Build the same jointed boxes for drawing and picking. Coordinates are local to the feet.
template <class Emit>
void model(Kind k, V feet, double yaw, double stride, double lift, double idle, Color tint, Emit emit,
           std::string_view pixels = {}) {
  const M root = turn(yaw);
  const V up{0, lift, 0};
  auto joint = [&](V pivot, M rot) {
    return [&, pivot, rot](V p, V extent, Color color) {
      emit(Part{feet + root * (up + pivot + rot * p), extent * .5, root * rot, color});
    };
  };
  auto body = joint({}, M(1));
  if (k == Player || hostile(k)) {
    bool bones = k == Skeleton, undead = k == Zombie;
    const Palette &style = styles[(tint ^ (tint >> 8) ^ (tint >> 16)) % std::size(styles)];
    Color skin = bones ? rgb(0xebdec0) : undead ? rgb(0x80a34b) : style.skin;
    Color cloth = bones ? rgb(0x695261) : undead ? rgb(0x893e57) : tint | 0xff000000u;
    Color pants = bones ? skin : undead ? rgb(0x3e3948) : style.trousers;
    const M look = turn(.12 * idle) * tilt(.06 * idle);
    auto head = joint({0, 1.37, 0}, look);
    if (k == Player && pixels.size() == 64 && pixels.find_first_not_of(digits) == std::string_view::npos) {
      skin = pixel(pixels[60]);
      head({0, .402, .014}, {.468, .117, .44}, pixel(pixels[0]));
      head({0, .249, .19}, {.468, .19, .1}, pixel(pixels[0]));
      emit(Part{feet + root * (up + V{0, 1.37, 0} + look * V{0, .22, 0}),
                {.23, .23, .23},
                root * look,
                skin,
                pixels});
    } else {
      head({0, .215, 0}, {.46, .45, .43}, skin);
      if (!bones) {
        Color hair = undead ? rgb(0x425231) : style.hair;
        head({0, .42, 0}, {.49, .12, .46}, hair);
        head({0, .26, .18}, {.48, .27, .11}, hair);
        head({-.13, .34, -.207}, {.18, .11, .04}, hair);
      }
      for (double s : {-1., 1.}) {
        head({s * .105, .214, -.22}, {.114, bones ? .122 : .067, .028}, bones ? dark : white);
        head({s * .105, .21, -.239}, {.052, .058, .021},
             undead  ? rgb(0xfb7227)
             : bones ? rgb(0xfaad3a)
                     : dark);
      }
      head({0, .075, -.217}, {.207, .042, .024}, hostile(k) ? dark : shade(skin));
    }
    if (bones) {
      body({0, 1.03, 0}, {.12, .66, .13}, skin);
      for (int i = 0; i < 4; i++)
        body({0, .88 + i * .13, 0}, {.44, .073, .23}, skin);
      body({0, 1.32, 0}, {.53, .1, .29}, rgb(0xc03930));
    } else {
      body({0, 1.035, 0}, {.46, .66, .267}, cloth);
      body({0, .785, 0}, {.47, .102, .28}, shade(cloth));
      body({0, .79, -.15}, {.102, .08, .04}, rgb(0xf8c665));
      body({-.11, 1.165, -.14}, {.11, .115, .025}, shade(cloth));
    }
    for (double s : {-1., 1.}) {
      auto arm = joint({.321 * s, 1.3, 0}, tilt((undead  ? 1.39
                                                 : bones ? .76
                                                         : 0) +
                                                stride * s * .61 + .037 * idle));
      double width = bones ? .104 : .161;
      arm({0, -.31, 0}, {width, .64, width}, skin);
      arm({0, -.095, 0}, {.194, .216, .213}, cloth);
      if (bones && s > 0) {
        arm({0, -.57, 0}, {.108, .104, .53}, rgb(0x915636));
        arm({0, -.57, -.25}, {.26, .15, .13}, rgb(0x958998));
      }
      auto leg = joint({s * .119, .71, 0}, tilt(-s * stride * .74));
      leg({0, -.31, 0}, {width + .025, .611, width + .037}, pants);
      leg({0, -.646, -.028}, {.198, .135, .281}, bones ? shade(skin) : style.boot);
    }
    return;
  }
  const bool sheep = k == Sheep, horse = k == Horse;
  Color coat = sheep ? rgb(0xf7eed4) : horse ? rgb(0x995032) : rgb(0x4a3231);
  Color face = sheep ? rgb(0x654340) : coat;
  double base = horse ? .874 : sheep ? .455 : .608;
  double length = horse ? 1.53 : sheep ? 1.01 : 1.289;
  double height = sheep ? .688 : .72;
  body({0, base + height * .5, 0}, {.82, height, length}, coat);
  if (horse) {
    body({0, base + .676, -.61}, {.43, .814, .44}, coat);
    body({0, base + .716, -.4}, {.15, .85, .132}, dark);
  } else if (!sheep) {
    body({0, base + .497, .267}, {.836, .452, .391}, white);
    body({0, base + .233, -.286}, {.838, .357, .227}, white);
  } else {
    body({0, base + .668, .004}, {.753, .192, .868}, white);
    body({0, base + .29, 0}, {.895, .462, .911}, coat);
  }
  auto tail = joint({0, base + height * .88, length * .49}, turn(.39 * idle) * tilt(-.27));
  tail({0, -.235, .06}, {.119, horse ? .696 : .44, .136}, horse ? dark : coat);
  auto head =
      joint({0, base + (horse ? 1.036 : .494), -length * .51}, turn(.18 * idle) * tilt(.12 * idle - .12));
  head({0, 0, -.126}, {.492, .47, .453}, face);
  head({0, -.119, -.37}, {.372, .192, horse ? .416 : .164},
       horse   ? rgb(0x5b3126)
       : sheep ? rgb(0xc4927b)
               : rgb(0xeea395));
  if (sheep)
    head({0, .213, -.113}, {.544, .157, .483}, coat);
  if (horse)
    head({0, .075, -.358}, {.079, .315, .026}, white);
  for (double s : {-1., 1.}) {
    head({s * .167, .065, -.35}, {.099, .089, .057}, dark);
    head({s * .15, .083, -.382}, {.032, .034, .021}, white);
    head({s * .099, -.121, horse ? -.586 : -.458}, {.049, .056, .021}, dark);
    head({s * (horse ? .168 : .279), horse ? .274 : .113, -.02},
         {horse ? .096 : .168, horse ? .227 : .093, .122}, face);
    if (!horse && !sheep)
      head({s * .19, .279, -.08}, {.093, .165, .099}, white);
    for (double d : {-1., 1.}) {
      auto leg = joint({s * .246, base, d * length * .33}, tilt(s * d * stride * .54));
      leg({0, -base * .46, 0}, {.168, base * .923, .192}, face);
      leg({0, -base + .076, -.02}, {.182, .154, .219}, dark);
      if (horse)
        leg({0, -base + .2, 0}, {.175, .101, .21}, white);
    }
  }
}

template <class Emit> void pose(const Mob &m, double time, V origin, Emit emit) {
  double amount = std::min(m.speed, 1.);
  model(m.kind, m.feet - origin, m.yaw, std::sin(m.phase) * amount,
        .036 * amount * std::abs(std::sin(m.phase)), std::sin(time * 1.74 + m.phase * .28), 0, emit);
}
// Eye-relative Vulkan clip volume, z between zero and w. Expand the planes
// by 5 m for limbs and the shader's downward bend (under 1.7 m at 182 m).
struct Frustum {
  std::array<glm::dvec4, 6> planes;
  explicit Frustum(const glm::mat4 &vp) {
    auto r = glm::transpose(glm::dmat4(vp));
    planes = {r[3] + r[0], r[3] - r[0], r[3] + r[1], r[3] - r[1], r[2], r[3] - r[2]};
    for (auto &p : planes)
      p.w += 5. * glm::length(V(p));
  }
  bool outside(V feet) const {
    for (const auto &plane : planes)
      if (glm::dot(plane, glm::dvec4(feet, 1.)) < 0.)
        return true;
    return false;
  }
};

// Curvature perturbs face orientation by roughly distance/radius. Use twice
// that error in the plane test plus a margin for limb extents and float rounding.
double tolerance(V feet) {
  const double d = glm::length(feet) + 3.;
  return .02 + 2. * d * d / 10000.;
}

void append(std::vector<Vertex> &out, const Part &p, bool hurt, double margin) {
  for (int axis = 0; axis < 3; ++axis)
    for (int sign : {1, -1}) {
      V normal = p.frame[axis] * double(sign);
      if (glm::dot(normal, p.center) + p.half[axis] > margin)
        continue;
      int major = 0;
      for (int i = 1; i < 3; i++)
        if (std::abs(normal[i]) > std::abs(normal[major]))
          major = i;
      uint32_t face = uint32_t(2 * major + (normal[major] < 0));
      const V center = p.center + normal * p.half[axis];
      const int b = (axis + 1) % 3, c = (axis + 2) % 3;
      const V u = p.frame[b] * (p.half[b] * sign), v = p.frame[c] * p.half[c];
      if (!p.pixels.empty() && axis == 2 && sign == -1) {
        // From the front, +X is screen left. Join adjacent pixels in each row.
        for (int row = 0; row < 8; ++row) {
          const auto line = p.pixels.substr(row * 8, 8);
          for (int col = 0; col < 8;) {
            int end = col + 1;
            while (end < 8 && line[end] == line[col])
              ++end;
            const V top = center + v * (1. - row * .25);
            const V a = top + u * (col * .25 - 1.), right = top + u * (end * .25 - 1.);
            const V down = .25 * v;
            Color color = pixel(line[col]);
            for (V point : {a - down, right - down, right, a - down, right, a})
              out.push_back({float(point.x), float(point.y), float(point.z), color, (face << 8) | 255u});
            col = end;
          }
        }
        continue;
      }
      for (auto point :
           {center - u - v, center + u - v, center + u + v, center - u - v, center + u + v, center - u + v})
        out.push_back({float(point.x), float(point.y), float(point.z), hurt ? rgb(0xff6759) : p.color,
                       (face << 8) | 255u});
    }
}
bool intersect(const Part &p, V ray, double &limit) {
  const M inv = glm::transpose(p.frame);
  V o = inv * (-p.center), d = inv * ray;
  double near = 0, far = limit;
  for (int i = 0; i < 3; i++) {
    if (std::abs(d[i]) < 1e-10) {
      if (std::abs(o[i]) > p.half[i])
        return false;
    } else {
      auto t1 = (-p.half[i] - o[i]) / d[i], t2 = (p.half[i] - o[i]) / d[i];
      near = std::max(near, std::min(t1, t2));
      far = std::min(far, std::max(t1, t2));
      if (near > far)
        return false;
    }
  }
  if (near >= limit)
    return false;
  limit = near;
  return true;
}
} // namespace
struct Life::State {
  std::mt19937_64 random;
  std::vector<Mob> mobs;
  double time = 0, spawnTimer = 0;
  int pending = 0;
  explicit State(uint64_t seed) : random(seed) {}
  double rand(double lo, double hi) { return std::uniform_real_distribution<double>(lo, hi)(random); }
};

Life::Life(uint64_t seed) : state(std::make_unique<State>(seed)) {}
Life::~Life() = default;
void Life::step(double dt, V player, std::function<int(int, int)> surface, bool peaceful) {
  auto &s = *state;
  dt = std::clamp(dt, 0., .1);
  s.time += dt;
  if (peaceful)
    s.pending = 0;
  auto floorAt = [&](V p) { return surface(int(std::floor(p.x)), int(std::floor(p.z))); };
  auto valid = [&](V pos, int h, Kind kind) {
    if (h < 0)
      return false;
    // Check the swept head and body footprint through turns, including
    // blocked trunk columns that can lie between the footprint corners.
    double reach = kind == Horse ? 1.44 : kind == Cow ? 1.2 : kind == Sheep ? 1.06 : .45;
    for (int x = int(std::floor(pos.x - reach)); x <= int(std::floor(pos.x + reach)); ++x)
      for (int z = int(std::floor(pos.z - reach)); z <= int(std::floor(pos.z + reach)); ++z) {
        double dx = std::max(0., std::abs(x + .5 - pos.x) - .5);
        double dz = std::max(0., std::abs(z + .5 - pos.z) - .5);
        if (dx * dx + dz * dz < reach * reach && surface(x, z) < 0)
          return false;
      }
    for (double x : {-.32, .32})
      for (double z : {-.32, .32}) {
        int other = floorAt(pos + V{x, 0, z});
        if (other < 0 || std::abs(other - h) > 1)
          return false;
      }
    return true;
  };
  std::erase_if(s.mobs, [&](const Mob &m) {
    return (peaceful && hostile(m.kind)) || glm::distance(m.feet, player) > 54 || floorAt(m.feet) < 0;
  });
  s.spawnTimer -= dt;
  if (s.spawnTimer <= 0) {
    s.spawnTimer = 2.;
    for (Kind kind : {Cow, Sheep, Horse, Zombie, Skeleton}) {
      if (peaceful && hostile(kind))
        continue;
      int count = int(std::ranges::count(s.mobs, kind, &Mob::kind));
      for (int attempt = 0; attempt < 14 && count < (hostile(kind) ? 1 : 2); ++attempt) {
        double angle = s.rand(0, tau);
        V pos = player + V{sin(angle), 0, -cos(angle)} * (hostile(kind) ? s.rand(13, 21) : s.rand(6, 17));
        int h = floorAt(pos);
        if (!valid(pos, h, kind))
          continue;
        pos.y = h + 1.;
        if (std::ranges::any_of(s.mobs, [&](const Mob &m) { return glm::distance(m.feet, pos) < 2.3; }))
          continue;
        double yaw = s.rand(-3., 3.);
        s.mobs.push_back({kind, pos, yaw, yaw, s.rand(0, tau)});
        ++count;
      }
    }
  }
  for (auto &m : s.mobs) {
    m.decision -= dt;
    m.cooldown -= dt;
    m.hurt -= dt;
    m.flee -= dt;
    V to = player - m.feet;
    double dy = to.y;
    to.y = 0;
    double dist = glm::length(to);
    bool chase = hostile(m.kind) && dist < 16 && std::abs(dy) < 5;
    if (chase || m.flee > 0) {
      m.heading = std::atan2(to.x, -to.z) + (chase ? 0. : tau * .5);
      m.speed = chase ? (dist < 1.09 ? 0. : m.kind == Zombie ? 1.43 : 1.75) : 3.;
      if (chase && m.cooldown <= 0 && dist < 1.55 && std::abs(dy) < 1.17 &&
          floorAt(m.feet + to * .5) < std::max(player.y, m.feet.y) + .5) {
        s.pending += m.kind == Zombie ? 2 : 1;
        m.cooldown = 1.65;
      }
    } else if (m.decision <= 0) {
      m.decision = s.rand(1.3, 4.4);
      m.heading = m.yaw + s.rand(-1.6, 1.6);
      m.speed = s.rand(0, 1) < .34 ? 0. : s.rand(.5, 1.06);
    }
    m.yaw = std::remainder(m.yaw + std::clamp(std::remainder(m.heading - m.yaw, tau), -dt * 4, dt * 4), tau);
    auto target = m.feet + V{sin(m.yaw), 0, -cos(m.yaw)} * (m.speed * dt);
    int h = floorAt(target);
    bool blocked = std::ranges::any_of(s.mobs, [&](const Mob &other) {
      return &other != &m && glm::distance(other.feet, target) < 1.18 &&
             glm::distance(other.feet, target) < glm::distance(other.feet, m.feet);
    });
    if (!blocked && valid(target, h, m.kind) && std::abs(h - floorAt(m.feet)) <= 1) {
      m.feet = target;
      m.phase += m.speed * dt * 5.2;
    } else {
      m.heading = m.yaw + s.rand(1.55, 3.8);
      m.decision = .66;
      m.speed = 0;
    }
    m.feet.y += std::clamp(floorAt(m.feet) + 1. - m.feet.y, -dt * 7, dt * 7);
  }
}
namespace {
void drawActors(std::vector<Vertex> &out, V eye, std::span<const Actor> peers, std::span<const Mob> mobs,
                double time, const Frustum *frustum) {
  out.clear();
  auto margin = [&](V relative) {
    return frustum ? tolerance(relative) : std::numeric_limits<double>::infinity();
  };
  for (const auto &m : mobs) {
    const V relative = m.feet - eye;
    if (frustum && frustum->outside(relative))
      continue;
    const auto bias = margin(relative);
    pose(m, time, eye, [&](const Part &p) { append(out, p, m.hurt > 0, bias); });
  }
  for (const auto &actor : peers) {
    const V relative = actor.feet - eye;
    if (glm::dot(relative, relative) > 180. * 180. || (frustum && frustum->outside(relative)))
      continue;
    const auto bias = margin(relative);
    double idle = std::sin(time * 1.6 + actor.color % 13);
    model(
        Player, relative, actor.yaw, 0, 0, idle, actor.color,
        [&](const Part &p) { append(out, p, false, bias); }, actor.face);
  }
}
} // namespace
std::vector<Vertex> Life::mesh(V eye, std::span<const Actor> peers) const {
  std::vector<Vertex> out;
  out.reserve((state->mobs.size() + peers.size()) * 36 * 30);
  drawActors(out, eye, peers, state->mobs, state->time, nullptr);
  return out;
}
void Life::drawVisible(std::vector<Vertex> &out, V eye, std::span<const Actor> peers,
                       const glm::mat4 &vp) const {
  const Frustum frustum(vp);
  drawActors(out, eye, peers, state->mobs, state->time, &frustum);
}
int Life::damage() { return std::exchange(state->pending, 0); }
bool Life::hit(V eye, V unitDir, double reach) {
  auto &s = *state;
  auto victim = s.mobs.end();
  for (auto it = s.mobs.begin(); it != s.mobs.end(); ++it) {
    pose(*it, s.time, eye, [&](const Part &p) {
      if (intersect(p, unitDir, reach))
        victim = it;
    });
  }
  if (victim == s.mobs.end())
    return false;
  victim->hurt = .14;
  if (!hostile(victim->kind))
    victim->flee = 2.;
  if (--victim->hp == 0)
    s.mobs.erase(victim);
  return true;
}
} // namespace mk
