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
    struct Result {
        Tile t;
        std::shared_ptr<Patch> patch;
        Mesh vertices;
        uint64_t generation;
    };
    struct Resident {
        uint64_t id;
        std::shared_ptr<Patch> patch;
        int low, high;
        size_t count;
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
    };
    std::deque<Job> jobs;
    std::deque<Result> results;
    bool stop = false;
    std::exception_ptr failure;
    uint64_t counter = 100;
    int lastX = INT_MIN, lastZ = INT_MIN, view = 0, quality = -1;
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
    std::vector<Draw> visible(D eye, const glm::mat4 &vp);
    bool complete() const { return pending.empty() && !wanted.empty(); }
};
} // namespace mk
