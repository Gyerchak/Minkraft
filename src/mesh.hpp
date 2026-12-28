#pragma once
#include "compute/terrain_gpu.hpp"
#include "gpu/gpu.hpp"
#include "world.hpp"
#include <climits>
#include <condition_variable>
#include <deque>
#include <list>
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
        bool computed;
    };
    struct Resident {
        uint64_t id;
        std::shared_ptr<Patch> patch;
        int low, high;
        size_t count;
        bool stale = false;
    };
    // Retired tiles can re-enter without a new terrain job or a GPU upload.
    struct Cached {
        Resident tile;
        uint64_t revision;
        size_t bytes;
        std::list<Tile>::iterator age;
    };
    std::list<Tile> ages;
    std::map<Tile, Cached> cache;
    uint64_t cacheHits = 0, computeTiles = 0, revision = 0;
    size_t cacheBytes = 0, cacheLimit = 0, maxReady = 32;
    void retire(Tile, Resident &);
    bool restore(Tile);
    void evict(std::map<Tile, Cached>::iterator);
    Gpu &gpu;
    std::map<Tile, Resident> loaded;
    std::set<Tile> wanted;
    std::map<Tile, uint64_t> pending;
    std::mutex guard;
    std::condition_variable cv, workForGpu;
    using Grid = std::array<Column, (N + 2) * (N + 2)>;
    std::unique_ptr<TerrainGpu> compute;
    struct Job {
        Tile t;
        uint64_t generation;
        Edits local;
        std::shared_ptr<Patch> snapshot;
        std::unique_ptr<Grid> supplied;
    };
    std::deque<Job> jobs, prepared;
    std::deque<Result> results;
    bool stop = false;
    std::exception_ptr failure;
    uint64_t counter = 100;
    int lastX = INT_MIN, lastZ = INT_MIN, view = 0, quality = -1;
    std::set<Tile> dirty;
    // The full-resolution disk can span over 16 tiles on the highest setting.
    std::array<Patch *, 32 * 32> nearTiles{};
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
    std::jthread accelerator;
    size_t workerCount() const { return workers.size(); }
    void computeWorker();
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
