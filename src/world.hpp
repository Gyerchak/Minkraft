#pragma once
#include "config.hpp"
#include "earth/earth.hpp"
#include <glm/glm.hpp>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>
namespace mk {
using D = glm::dvec3;
using V = glm::vec3;
using I = glm::ivec3;
struct Cell {
    int x, y, z;
    auto operator<=>(const Cell &) const = default;
};
using Edits = std::map<Cell, int>;
struct Biome {
    std::string name;
    int cover;
    uint32_t color;
    double forest;
};
struct Column {
    int h;
    int biome;
    int caveLo = 1, caveHi = 0;
};
struct Frame {
    D center, east, south;
    explicit Frame(double lat, double lon);
    D direction(double x, double z, double radius) const;
    static glm::dvec2 location(D direction);
};
struct Tree {
    int x, z, y, length, type;
};
struct Tile;
struct Terrain {
    Rules r;
    Frame frame;
    int circumference;
    Cell canonical(Cell) const;
    Cell nearby(Cell, int x, int z) const;
    Edits window(const Edits &, Tile) const;
    std::vector<Biome> biomes;
    std::unique_ptr<Earth> raster;
    mutable std::mutex io;
    explicit Terrain(const Rules &config, bool preview = false);
    Column column(int x, int z, bool caves = true) const;
    Column sample(D p, double lat, double hOverride = 1e9, bool caves = true) const;
    int mineral(int x, int y, int z) const;
    std::vector<Tree> trees(int x, int z, int size) const;
    bool inside(int x, int z) const;
};
struct Run {
    // Every legal world height fits in 16 bits. Keep eight bands per column
    // resident without turning the inline buffer into a large memory cost.
    int16_t lo, hi;
    uint8_t b;
    bool placed;
    Run() = default;
    constexpr Run(int bottom, int top, int material, bool edited = false)
        : lo(int16_t(bottom)), hi(int16_t(top)), b(uint8_t(material)), placed(edited) {}
};
// Generated columns generally fit inline. Repeated edits can split them into
// more runs, so grow only those columns that exceed the inline capacity.
static_assert(Bottom >= INT16_MIN && Top <= INT16_MAX && sizeof(Block) == 1);
class RunList {
  public:
    RunList() = default;
    RunList(const RunList &);
    RunList &operator=(const RunList &);

    Run *begin() { return overflow_ ? overflow_.get() : inlineRuns_.data(); }
    const Run *begin() const { return overflow_ ? overflow_.get() : inlineRuns_.data(); }
    Run *end() { return begin() + size_; }
    const Run *end() const { return begin() + size_; }
    auto rbegin() const { return std::reverse_iterator(end()); }
    auto rend() const { return std::reverse_iterator(begin()); }
    const Run &back() const { return *(end() - 1); }
    Run &operator[](std::size_t i) { return begin()[i]; }
    const Run &operator[](std::size_t i) const { return begin()[i]; }
    std::size_t size() const { return size_; }
    bool empty() const { return size_ == 0; }

  private:
    void resize(std::size_t);

    std::array<Run, 8> inlineRuns_;
    std::unique_ptr<Run[]> overflow_;
    uint32_t size_ = 0;
    uint32_t capacity_ = inlineRuns_.size();

    friend struct Stack;
    friend struct Patch;
};
struct Stack {
    RunList runs;
    int biome = 0, base = 0;
    void put(int lo, int hi, int b, bool placed = false);
    int at(int y) const;
    int floor() const;
};
constexpr int N = 32;
struct Tile {
    int x, z, step = 1;
    auto operator<=>(const Tile &) const = default;
    bool contains(int px, int pz, int margin = 0) const {
        return px >= x - margin && px < x + N * step + margin && pz >= z - margin &&
               pz < z + N * step + margin;
    }
};
inline int snap(int a, int step) {
    return a >= 0 ? a / step * step : ((a + 1) / step - 1) * step;
}
struct Patch {
    Tile t;
    std::array<Stack, (N + 2) * (N + 2)> stacks;
    Stack &at(int x, int z) { return stacks[(z + 1) * (N + 2) + x + 1]; }
    Patch(const Terrain &, Tile, const Edits &, std::span<const Column> supplied = {});
};
struct Clock {
    double day, light, winter;
    int season, hour, minute;
};
Clock daylight(const Rules &, double seconds);
std::vector<Tile> layout(int x, int z, const Rules &);
void saveEdits(const std::filesystem::path &, const Edits &);
Edits loadEdits(const std::filesystem::path &, const Rules &);
} // namespace mk
