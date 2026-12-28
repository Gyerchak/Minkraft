#pragma once
#include "gpu/gpu.hpp"
#include "world.hpp"
#include <climits>
#include <condition_variable>
#include <deque>
#include <set>
#include <thread>
namespace mk {
using Mesh = std::vector<Vertex>;
Mesh triangulate(const Terrain &, Patch &);
Mesh overview(const Rules &);
struct Stream {
    Terrain world;
    Edits edits;
    Edits lightSources;
    uint64_t lightVersion = 0;
    struct Result {
        Tile t;
        std::shared_ptr<Patch> patch;
        Mesh vertices;
        uint64_t generation;
        int low, high;
    };
    struct Resident {
        uint64_t id;
        std::shared_ptr<Patch> patch;
        int low, high;
        size_t count;
        bool stale = false;
    };
    Gpu &gpu;
    std::map<Tile, Resident> loaded;
    std::set<Tile> wanted;
    std::map<Tile, uint64_t> pending;
    std::mutex guard;
    std::condition_variable cv;
    struct Job {
        Tile t;
        uint64_t generation;
        Edits local;
        std::shared_ptr<Patch> snapshot;
    };
    std::deque<Job> jobs;
    std::deque<Result> results;
    bool stop = false;
    std::exception_ptr failure;
    uint64_t counter = 100;
    int lastX = INT_MIN, lastZ = INT_MIN, view = 0, quality = -1;
    std::set<Tile> dirty;
    // Near tiles occupy at most 12 x 12 slots in any one layout.
    std::array<Patch *, 256> nearTiles{};
    struct Bounds {
        uint64_t id;
        int x, z;
        V extent;
        float centerY;
    };
    std::vector<Bounds> bounds;
    std::vector<Draw> drawCache;
    D previousEye{};
    glm::mat4 previousVP{};
    bool changed = true, validView = false;
    std::vector<std::jthread> workers;
    Stream(const Rules &, Gpu &, Edits);
    ~Stream();
    void worker();
    void request(Tile, bool priority = false);
    void update(D pos, const Rules &);
    void set(Cell, int);
    Stack *stack(int x, int z);
    int block(Cell);
    int floor(int x, int z);
    void rebuildBounds();
    std::span<const Draw> visible(D eye, const glm::mat4 &vp);
    bool complete() const { return dirty.empty() && pending.empty() && !wanted.empty(); }
};
} // namespace mk
