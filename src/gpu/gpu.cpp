#include "gpu.hpp"
#include "compute/terrain_gpu.hpp"
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>
#include <vulkan/vulkan.h>

namespace mk {
namespace {
static_assert(sizeof(Vertex) == 20 && sizeof(Push) == 128);
void check(VkResult result, const char *call) {
    if (result != VK_SUCCESS)
        throw std::runtime_error(std::string(call) + " failed with VkResult " + std::to_string(result));
}
#define VK(call) check((call), #call)
template <class T, class F> std::vector<T> enumerate(F fn) {
    uint32_t count = 0;
    VK(fn(&count, nullptr));
    std::vector<T> values(count);
    VK(fn(&count, values.data()));
    values.resize(count);
    return values;
}
VkInstance createInstance() {
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "Minkraft";
    app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ci.pApplicationInfo = &app;
    ci.ppEnabledExtensionNames = SDL_Vulkan_GetInstanceExtensions(&ci.enabledExtensionCount);
    if (!ci.ppEnabledExtensionNames)
        throw std::runtime_error(SDL_GetError());
    VkInstance instance{};
    VK(vkCreateInstance(&ci, nullptr, &instance));
    return instance;
}

struct Adapter {
    VkPhysicalDevice gpu{};
    VkPhysicalDeviceProperties props{};
    int index{}, family = -1;
    uint32_t timestampBits{};
    bool hasBudget{}, terrainCapable{}, indirectCapable{};
    VkDeviceSize local{}, mappable{}, usage{}, budget{};

    void memory() {
        VkPhysicalDeviceMemoryBudgetPropertiesEXT stats{};
        stats.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT;
        VkPhysicalDeviceMemoryProperties2 info{};
        info.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2;
        if (hasBudget)
            info.pNext = &stats;
        vkGetPhysicalDeviceMemoryProperties2(gpu, &info);
        const auto &mem = info.memoryProperties;
        local = mappable = usage = budget = 0;
        for (uint32_t h = 0; h < mem.memoryHeapCount; ++h) {
            if (!(mem.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT))
                continue;
            local += mem.memoryHeaps[h].size;
            usage += stats.heapUsage[h];
            budget += stats.heapBudget[h];
            for (uint32_t j = 0; j < mem.memoryTypeCount; ++j) {
                const auto &type = mem.memoryTypes[j];
                constexpr auto flags =
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
                if (type.heapIndex == h && (type.propertyFlags & flags) == flags) {
                    mappable += mem.memoryHeaps[h].size;
                    break;
                }
            }
        }
    }
    auto score() const {
        int type = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU     ? 3
                   : props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2
                   : props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU            ? 0
                                                                                : 1;
        return std::tuple{type,
                          local,
                          props.limits.maxImageDimension2D,
                          props.limits.maxStorageBufferRange,
                          props.limits.maxComputeSharedMemorySize,
                          -index};
    }
    std::string summary() const {
        std::ostringstream text;
        text << "[" << index << "] " << props.deviceName << " | Vulkan "
             << VK_API_VERSION_MAJOR(props.apiVersion) << "." << VK_API_VERSION_MINOR(props.apiVersion)
             << " | local " << (local >> 20) << " MiB, mappable " << (mappable >> 20) << " MiB";
        if (hasBudget)
            text << ", used " << (usage >> 20) << " MiB, budget " << (budget >> 20) << " MiB";
        if (terrainCapable)
            text << " | FP64";
        if (family < 0)
            text << " | unavailable for rendering";
        return text.str();
    }
};

std::vector<Adapter> adapters(VkInstance instance, VkSurfaceKHR surface) {
    std::vector<Adapter> result;
    for (auto gpu : enumerate<VkPhysicalDevice>(
             [&](auto n, auto p) { return vkEnumeratePhysicalDevices(instance, n, p); })) {
        auto &a = result.emplace_back();
        a.index = int(result.size() - 1);
        a.gpu = gpu;
        vkGetPhysicalDeviceProperties(gpu, &a.props);
        auto exts = enumerate<VkExtensionProperties>(
            [&](auto n, auto p) { return vkEnumerateDeviceExtensionProperties(gpu, nullptr, n, p); });
        auto has = [&](const char *name) {
            return std::ranges::any_of(exts, [&](auto &e) { return !std::strcmp(e.extensionName, name); });
        };
        a.hasBudget = has(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
        a.memory();
        VkPhysicalDeviceFeatures available{};
        vkGetPhysicalDeviceFeatures(gpu, &available);
        a.terrainCapable = available.shaderFloat64;
        a.indirectCapable = available.multiDrawIndirect && available.drawIndirectFirstInstance;
        if (a.props.apiVersion < VK_API_VERSION_1_3 || !has(VK_KHR_SWAPCHAIN_EXTENSION_NAME))
            continue;
        VkPhysicalDeviceDynamicRenderingFeatures dyn{};
        dyn.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES;
        VkPhysicalDeviceFeatures2 features{};
        features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        features.pNext = &dyn;
        vkGetPhysicalDeviceFeatures2(gpu, &features);
        if (!dyn.dynamicRendering)
            continue;
        uint32_t count{};
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, nullptr);
        std::vector<VkQueueFamilyProperties> q(count);
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, q.data());
        for (uint32_t i = 0; i < count; ++i) {
            if (!(q[i].queueFlags & VK_QUEUE_GRAPHICS_BIT))
                continue;
            VkBool32 present{};
            if (surface)
                VK(vkGetPhysicalDeviceSurfaceSupportKHR(gpu, i, surface, &present));
            else
                present = SDL_Vulkan_GetPresentationSupport(instance, gpu, i);
            if (present) {
                a.family = int(i);
                a.timestampBits = q[i].timestampValidBits;
                break;
            }
        }
    }
    return result;
}
constexpr auto stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr auto depthFmt = VK_FORMAT_D32_SFLOAT;
struct Buffer {
    VkBuffer handle{};
    VkDeviceMemory memory{};
    std::byte *ptr{};
};
constexpr uint32_t quadsPerBatch = 1u << 14;
struct IndirectRecord {
    VkDrawIndexedIndirectCommand command;
    float xyz[3];
};
static_assert(sizeof(IndirectRecord) == 32 && offsetof(IndirectRecord, xyz) == 20);
struct Page {
    size_t group{};
    VkDeviceSize freeBytes{}, capacity{};
    Buffer buffer;
    std::map<VkDeviceSize, VkDeviceSize> holes;
};
struct Mesh {
    Page *page{};
    VkDeviceSize start{}, bytes{};
    bool quads{};
};
struct DrawGroup {
    Page *page{};
    uint32_t count{}, cursor{};
    const Mesh *direct{};
    const Draw *draw{};
};
struct BatchItem {
    const Mesh *mesh;
    const Draw *draw;
    size_t group;
};

struct Frame {
    VkCommandBuffer cmd{};
    VkFence fence{};
    VkSemaphore ready{};
    VkDescriptorSet set{};
    Buffer lightBuffer{}, indirect{};
    VkDeviceSize indirectBytes{};
    Mesh overlay{};
    bool measured{};
    std::vector<Mesh> retired;
};
struct Target {
    VkImage image{}, depth{};
    VkImageView colorView{}, depthView{};
    VkDeviceMemory memory{};
    VkSemaphore done{};
};
} // namespace

struct Gpu::Impl {
    SDL_Window *window{};
    bool vsync{}, dirty = true, canRead{};
    VkInstance instance{};
    VkSurfaceKHR surface{};
    VkPhysicalDevice gpu{};
    Adapter selected;
    bool stageTerrain{};
    VkPhysicalDeviceMemoryProperties mem{};
    uint32_t family{};
    VkDevice device{};
    VkQueue queue{};
    VkCommandPool pool{};
    VkPipelineLayout layout{};
    VkPipeline sky{}, land{}, batchPipeline{}, hud{};
    uint32_t mdiThreshold{}, mdiCalls{};
    std::vector<DrawGroup> groups;
    std::vector<BatchItem> items;
    VkSwapchainKHR swap{};
    VkExtent2D size{};
    VkFormat format{};
    std::vector<Target> targets;
    std::array<Frame, 2> frames{};
    unsigned next = 0;
    std::vector<std::unique_ptr<Page>> pages;
    std::unordered_map<uint64_t, Mesh> chunks, pendingCopies;
    Buffer readback{}, quadIndices{};
    VkQueryPool timestamps{};
    uint64_t timestampMask{};
    double msPerTick{}, gpuMs{};

    void release(Buffer b) {
        if (b.ptr)
            vkUnmapMemory(device, b.memory);
        vkDestroyBuffer(device, b.handle, nullptr);
        vkFreeMemory(device, b.memory, nullptr);
    }
    void dropSwap() {
        for (auto &t : targets) {
            vkDestroySemaphore(device, t.done, nullptr);
            vkDestroyImageView(device, t.colorView, nullptr);
            vkDestroyImageView(device, t.depthView, nullptr);
            vkDestroyImage(device, t.depth, nullptr);
            vkFreeMemory(device, t.memory, nullptr);
        }
        targets.clear();
        vkDestroySwapchainKHR(device, swap, nullptr);
        swap = {};
    }
    ~Impl() {
        if (device) {
            vkDeviceWaitIdle(device);
            dropSwap();
            destroyTextures();
            release(readback);
            release(quadIndices);
            vkDestroyQueryPool(device, timestamps, nullptr);
            for (auto &p : pages)
                release(p->buffer);
            for (auto &f : frames) {
                release(f.lightBuffer);
                release(f.indirect);
                vkDestroyFence(device, f.fence, nullptr);
                vkDestroySemaphore(device, f.ready, nullptr);
            }
            for (auto p : {sky, land, batchPipeline, hud})
                vkDestroyPipeline(device, p, nullptr);
            vkDestroyPipelineLayout(device, layout, nullptr);
            vkDestroyCommandPool(device, pool, nullptr);
            vkDestroyDevice(device, nullptr);
        }
        if (surface)
            SDL_Vulkan_DestroySurface(instance, surface, nullptr);
        if (instance)
            vkDestroyInstance(instance, nullptr);
    }

    void setup(bool timing, int requested) {
        instance = createInstance();
        if (!SDL_Vulkan_CreateSurface(window, instance, nullptr, &surface))
            throw std::runtime_error(SDL_GetError());
        for (const auto &a : adapters(instance, surface)) {
            if (a.family < 0 || (requested != -1 && requested != a.index))
                continue;
            if (!gpu || a.score() > selected.score()) {
                selected = a;
                gpu = a.gpu;
            }
        }
        if (!gpu) {
            if (requested != -1)
                throw std::runtime_error("Vulkan adapter " + std::to_string(requested) +
                                         " unavailable for presentation. Check --list-gpus.");
            throw std::runtime_error("Vulkan 1.3 with dynamic rendering and presentation required");
        }
        family = uint32_t(selected.family);
        uint32_t bits = selected.timestampBits;
        timestampMask = bits ? UINT64_MAX >> (64 - bits) : 0;
        msPerTick = selected.props.limits.timestampPeriod * 1e-6;
        const char *forceStage = std::getenv("MINKRAFT_STAGE_TERRAIN");
        stageTerrain = (forceStage && std::strcmp(forceStage, "1") == 0) ||
                       (selected.props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU &&
                        selected.mappable < selected.local / 2);
        vkGetPhysicalDeviceMemoryProperties(gpu, &mem);
        float priority = 1;
        VkDeviceQueueCreateInfo q{};
        q.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        q.queueFamilyIndex = family;
        q.queueCount = 1;
        q.pQueuePriorities = &priority;
        VkPhysicalDeviceDynamicRenderingFeatures dyn{};
        dyn.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES;
        dyn.dynamicRendering = true;
        const char *ext = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
        VkDeviceCreateInfo d{};
        d.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        d.pNext = &dyn;
        VkPhysicalDeviceFeatures enabled{};
        const char *mode = std::getenv("MINKRAFT_INDIRECT");
        if (selected.indirectCapable && (!mode || std::strcmp(mode, "0") != 0)) {
            enabled.multiDrawIndirect = VK_TRUE;
            enabled.drawIndirectFirstInstance = VK_TRUE;
            mdiThreshold = mode && !std::strcmp(mode, "1") ? 1u : 128u;
        }
        d.pEnabledFeatures = &enabled;
        d.queueCreateInfoCount = 1;
        d.pQueueCreateInfos = &q;
        d.enabledExtensionCount = 1;
        d.ppEnabledExtensionNames = &ext;
        VK(vkCreateDevice(gpu, &d, nullptr, &device));
        vkGetDeviceQueue(device, family, 0, &queue);
        if (timing && timestampMask) {
            VkQueryPoolCreateInfo qc{};
            qc.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
            qc.queryType = VK_QUERY_TYPE_TIMESTAMP;
            qc.queryCount = uint32_t(2 * frames.size());
            VK(vkCreateQueryPool(device, &qc, nullptr, &timestamps));
        }
        // Every batch uses this same local index range and a different base vertex.
        std::vector<uint16_t> indices;
        indices.reserve(6 * quadsPerBatch);
        for (uint32_t qid = 0; qid < quadsPerBatch; ++qid)
            for (unsigned offset : {0u, 1u, 2u, 0u, 2u, 3u})
                indices.push_back(uint16_t(qid * 4 + offset));
        auto bytes = indices.size() * sizeof(uint16_t);
        quadIndices = makeBuffer(bytes, false, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
        std::memcpy(quadIndices.ptr, indices.data(), bytes);
        VkCommandPoolCreateInfo pc{};
        pc.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pc.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pc.queueFamilyIndex = family;
        VK(vkCreateCommandPool(device, &pc, nullptr, &pool));
        VkPushConstantRange range{stages, 0, sizeof(Push)};
        VkPipelineLayoutCreateInfo lc{};
        lc.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        lc.pushConstantRangeCount = 1;
        lc.pPushConstantRanges = &range;
        prepareLayout(lc);
        VK(vkCreatePipelineLayout(device, &lc, nullptr, &layout));
        for (auto &f : frames) {
            VkCommandBufferAllocateInfo alloc{};
            alloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            alloc.commandPool = pool;
            alloc.commandBufferCount = 1;
            VK(vkAllocateCommandBuffers(device, &alloc, &f.cmd));
            VkFenceCreateInfo fc{};
            fc.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
            fc.flags = VK_FENCE_CREATE_SIGNALED_BIT;
            VK(vkCreateFence(device, &fc, nullptr, &f.fence));
            f.ready = semaphore();
        }
    }
    VkSemaphore semaphore() {
        VkSemaphoreCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        VkSemaphore s;
        VK(vkCreateSemaphore(device, &ci, nullptr, &s));
        return s;
    }
    VkDeviceMemory allocate(VkMemoryRequirements req, VkMemoryPropertyFlags required,
                            VkMemoryPropertyFlags prefer, bool preferAbsent = false) {
        VkMemoryAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        ai.allocationSize = req.size;
        VkDeviceMemory out{};
        VkResult result = VK_ERROR_FEATURE_NOT_PRESENT;
        for (int pass = 0; pass < 2; ++pass) {
            for (uint32_t i = 0; i < mem.memoryTypeCount; ++i) {
                auto flags = mem.memoryTypes[i].propertyFlags;
                if (!(req.memoryTypeBits & (1u << i)) || (flags & required) != required)
                    continue;
                if (((flags & prefer) == prefer) != ((pass == 0) != preferAbsent))
                    continue;
                ai.memoryTypeIndex = i;
                result = vkAllocateMemory(device, &ai, nullptr, &out);
                if (result == VK_SUCCESS)
                    return out;
            }
        }
        if (preferAbsent &&
            (result == VK_ERROR_OUT_OF_DEVICE_MEMORY || result == VK_ERROR_FEATURE_NOT_PRESENT))
            return {};
        check(result, "vkAllocateMemory");
        return {};
    }
    Buffer makeBuffer(VkDeviceSize bytes, bool read = false,
                      VkBufferUsageFlags usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, bool deviceOnly = false) {
        Buffer b;
        VkBufferCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        ci.size = bytes;
        ci.usage = read ? (VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT) : usage;
        VK(vkCreateBuffer(device, &ci, nullptr, &b.handle));
        try {
            VkMemoryRequirements req;
            vkGetBufferMemoryRequirements(device, b.handle, &req);
            if (deviceOnly) {
                // Save the small visible heap for dynamic geometry and uniforms.
                b.memory = allocate(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, true);
                if (b.memory) {
                    VK(vkBindBufferMemory(device, b.handle, b.memory, 0));
                    return b;
                }
                // Retry using a CPU-visible page when dedicated VRAM is exhausted.
                release(b);
                return {};
            }
            const bool staging = stageTerrain && (usage & VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
            b.memory = allocate(
                req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                (read || staging) ? VK_MEMORY_PROPERTY_HOST_CACHED_BIT : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            VK(vkBindBufferMemory(device, b.handle, b.memory, 0));
            void *p;
            VK(vkMapMemory(device, b.memory, 0, VK_WHOLE_SIZE, 0, &p));
            b.ptr = static_cast<std::byte *>(p);
        } catch (...) {
            release(b);
            throw;
        }
        return b;
    }
    // Suballocate contiguous ranges to keep the number of Vulkan allocations small.
    static constexpr VkDeviceSize pageSize = sizeof(Vertex) * (1u << 20);
    Mesh reserveRange(VkDeviceSize bytes, bool deviceOnly = false) {
        for (size_t i = 0;; i++) {
            if (i == pages.size()) {
                auto capacity = std::max(pageSize, bytes);
                auto &page = pages.emplace_back(std::make_unique<Page>());
                auto usage =
                    VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                    (deviceOnly ? VK_BUFFER_USAGE_TRANSFER_DST_BIT : VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
                page->buffer = makeBuffer(capacity, false, usage, deviceOnly);
                if (!page->buffer.handle) {
                    pages.pop_back();
                    return reserveRange(bytes, false);
                }
                page->capacity = page->freeBytes = capacity;
                page->holes[0] = capacity;
            }
            auto &p = *pages[i];
            if (p.freeBytes < bytes || (p.buffer.ptr == nullptr) != deviceOnly)
                continue;
            for (auto it = p.holes.begin(); it != p.holes.end(); ++it) {
                auto [start, available] = *it;
                if (available < bytes)
                    continue;
                p.freeBytes -= bytes;
                auto hole = p.holes.extract(it);
                if (available > bytes) {
                    hole.key() += bytes;
                    hole.mapped() -= bytes;
                    p.holes.insert(std::move(hole));
                }
                return {&p, start, bytes};
            }
        }
    }
    void reclaim(Mesh m) {
        m.page->freeBytes += m.bytes;
        auto &holes = m.page->holes;
        auto it = holes.lower_bound(m.start);
        if (it != holes.end() && it->first == m.start + m.bytes) {
            m.bytes += it->second;
            it = holes.erase(it);
        }
        if (it != holes.begin()) {
            auto prev = std::prev(it);
            if (prev->first + prev->second == m.start) {
                prev->second += m.bytes;
                return;
            }
        }
        holes.emplace_hint(it, m.start, m.bytes);
    }
    void trimPages() {
        // Retired ranges count as occupied until their fence completes. Keep one
        // normal-sized spare page in each pool to avoid reallocating on every edit.
        bool spare[2]{};
        std::erase_if(pages, [&](auto &page) {
            if (page->freeBytes != page->capacity)
                return false;
            auto &keep = spare[page->buffer.ptr != nullptr];
            if (!keep && page->capacity == pageSize) {
                keep = true;
                return false;
            }
            release(page->buffer);
            return true;
        });
    }
    void cancelCopy(uint64_t id) {
        auto it = pendingCopies.find(id);
        if (it == pendingCopies.end())
            return;
        reclaim(it->second);
        pendingCopies.erase(it);
    }
    void flushCopies(VkCommandBuffer cmd, Frame &frame) {
        if (pendingCopies.empty())
            return;
        for (auto &[id, src] : pendingCopies) {
            const auto &dst = chunks.at(id);
            VkBufferCopy region{src.start, dst.start, dst.bytes};
            vkCmdCopyBuffer(cmd, src.page->buffer.handle, dst.page->buffer.handle, 1, &region);
            frame.retired.push_back(src);
        }
        pendingCopies.clear();
        VkMemoryBarrier ready{};
        ready.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        ready.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        ready.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0, 1,
                             &ready, 0, nullptr, 0, nullptr);
    }
    void replace(uint64_t id, std::span<const Vertex> data, bool quads) {
        if (data.size() > INT32_MAX)
            throw std::length_error("Vertex count exceeds Vulkan base vertex range");
        Mesh mesh = reserveRange(data.size_bytes(), stageTerrain && quads);
        mesh.quads = quads;
        if (!pendingCopies.empty())
            cancelCopy(id);
        Mesh dst = mesh;
        if (!mesh.page->buffer.ptr) {
            dst = reserveRange(mesh.bytes);
            pendingCopies.emplace(id, dst);
        }
        std::memcpy(dst.page->buffer.ptr + dst.start, data.data(), mesh.bytes);
        auto [it, inserted] = chunks.try_emplace(id, mesh);
        if (!inserted) {
            frames[next ^ 1].retired.push_back(it->second);
            it->second = mesh;
        }
    }
    VkDescriptorSetLayout sets{};
    VkDescriptorPool descriptors{};
    std::array<glm::vec4, 16> points{};
    VkSampler sampler{};
    VkImage texture{};
    VkImageView textureView{};
    VkDeviceMemory textureMemory{};
    void destroyTextures() {
        vkDestroyDescriptorPool(device, descriptors, nullptr);
        vkDestroyDescriptorSetLayout(device, sets, nullptr);
        vkDestroySampler(device, sampler, nullptr);
        vkDestroyImageView(device, textureView, nullptr);
        vkDestroyImage(device, texture, nullptr);
        vkFreeMemory(device, textureMemory, nullptr);
    }
    void prepareLayout(VkPipelineLayoutCreateInfo &layoutInfo) {
        VkDescriptorSetLayoutBinding bindings[] = {
            {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
            {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
        VkDescriptorSetLayoutCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        ci.bindingCount = 2;
        ci.pBindings = bindings;
        VK(vkCreateDescriptorSetLayout(device, &ci, nullptr, &sets));
        layoutInfo.setLayoutCount = 1;
        layoutInfo.pSetLayouts = &sets;
    }
    VkImageView view(VkImage image, VkFormat fmt, VkImageAspectFlags aspect, uint32_t layers = 1,
                     uint32_t levels = 1) {
        VkImageViewCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ci.image = image;
        ci.format = fmt;
        ci.viewType = levels > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
        ci.subresourceRange = {aspect, 0, levels, 0, layers};
        VkImageView out;
        VK(vkCreateImageView(device, &ci, nullptr, &out));
        return out;
    }
    void makeImage(VkImage &image, VkDeviceMemory &memory, VkExtent2D extent, VkFormat fmt,
                   VkImageUsageFlags use, uint32_t layers = 1, uint32_t levels = 1) {
        VkImageCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ci.imageType = VK_IMAGE_TYPE_2D;
        ci.extent = {extent.width, extent.height, 1};
        ci.format = fmt;
        ci.samples = VK_SAMPLE_COUNT_1_BIT;
        ci.usage = use;
        ci.mipLevels = levels;
        ci.arrayLayers = layers;
        VK(vkCreateImage(device, &ci, nullptr, &image));
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(device, image, &req);
        memory = allocate(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
        VK(vkBindImageMemory(device, image, memory, 0));
    }
    static void transition(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to,
                           VkPipelineStageFlags src, VkPipelineStageFlags dst, VkAccessFlags before,
                           VkAccessFlags after,
                           VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}) {
        VkImageMemoryBarrier b{};
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.image = image;
        b.srcAccessMask = before;
        b.dstAccessMask = after;
        b.oldLayout = from;
        b.newLayout = to;
        b.subresourceRange = range;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        vkCmdPipelineBarrier(cmd, src, dst, 0, 0, nullptr, 0, nullptr, 1, &b);
    }
    void textures(std::span<const uint32_t> tiles, uint32_t tileSize) {
        if (!std::has_single_bit(tileSize) || tileSize < 8 || tileSize > 512)
            throw std::invalid_argument("Tile side must be a power of two from 8 to 512");
        const uint32_t area = tileSize * tileSize;
        const uint32_t levels = std::bit_width(tileSize);
        std::vector<uint32_t> white;
        if (tiles.empty()) {
            white.assign(area, ~0u);
            tiles = white;
        }
        if (tiles.size() % area)
            throw std::invalid_argument("Incomplete RGBA block tile");
        uint32_t layers = static_cast<uint32_t>(tiles.size() / area);
        constexpr auto fmt = VK_FORMAT_R8G8B8A8_UNORM;
        makeImage(texture, textureMemory, {tileSize, tileSize}, fmt,
                  VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, layers, levels);
        textureView = view(texture, fmt, VK_IMAGE_ASPECT_COLOR_BIT, layers, levels);
        // Pack each mip as a complete array. Average RGB using coverage to avoid dark borders.
        std::vector<uint32_t> pixels;
        pixels.reserve(tiles.size() * 4 / 3);
        pixels.insert(pixels.end(), tiles.begin(), tiles.end());
        std::vector<VkBufferImageCopy> copies(levels);
        size_t base = 0;
        for (unsigned l = 0, n = tileSize; l < levels; l++, n /= 2) {
            copies[l].bufferOffset = base * 4;
            copies[l].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l, 0, layers};
            copies[l].imageExtent = {n, n, 1};
            if (n == 1)
                break;
            const auto end = pixels.size();
            for (unsigned layer = 0; layer < layers; ++layer)
                for (unsigned y = 0; y < n; y += 2)
                    for (unsigned x = 0; x < n; x += 2) {
                        unsigned total[3]{}, a = 0;
                        for (auto k : {0u, 1u, n, n + 1}) {
                            auto pixel = pixels[base + (layer * n + y) * n + x + k];
                            auto alpha = pixel >> 24;
                            for (unsigned c = 0; c < 3; c++)
                                total[c] += ((pixel >> (8 * c)) & 255) * alpha;
                            a += alpha;
                        }
                        uint32_t out = ((a + 2) / 4) << 24;
                        if (a)
                            for (unsigned c = 0; c < 3; c++)
                                out |= ((total[c] + a / 2) / a) << (8 * c);
                        pixels.push_back(out);
                    }
            base = end;
        }
        readback = makeBuffer(pixels.size() * 4, true);
        std::memcpy(readback.ptr, pixels.data(), pixels.size() * 4);
        auto cmd = frames[0].cmd;
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        VK(vkBeginCommandBuffer(cmd, &begin));
        VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, layers};
        transition(cmd, texture, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                   VK_ACCESS_TRANSFER_WRITE_BIT, range);
        vkCmdCopyBufferToImage(cmd, readback.handle, texture, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, levels,
                               copies.data());
        transition(cmd, texture, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
                   VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                   VK_ACCESS_SHADER_READ_BIT, range);
        VK(vkEndCommandBuffer(cmd));
        VkSubmitInfo submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        VK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
        VK(vkQueueWaitIdle(queue));
        release(readback);
        readback = {};
        VkSamplerCreateInfo sc{};
        sc.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sc.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        sc.maxLod = float(levels - 1);
        VK(vkCreateSampler(device, &sc, nullptr, &sampler));
        VkDescriptorPoolSize ps[] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2},
                                     {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2}};
        VkDescriptorPoolCreateInfo pc{};
        pc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pc.maxSets = 2;
        pc.poolSizeCount = 2;
        pc.pPoolSizes = ps;
        VK(vkCreateDescriptorPool(device, &pc, nullptr, &descriptors));
        VkDescriptorSetAllocateInfo alloc{};
        alloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        alloc.descriptorPool = descriptors;
        alloc.descriptorSetCount = 1;
        alloc.pSetLayouts = &sets;
        for (auto &f : frames) {
            VK(vkAllocateDescriptorSets(device, &alloc, &f.set));
            f.lightBuffer = makeBuffer(sizeof(points), false, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
            VkDescriptorImageInfo info{sampler, textureView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkDescriptorBufferInfo buffer{f.lightBuffer.handle, 0, sizeof(points)};
            VkWriteDescriptorSet writes[2]{};
            for (unsigned i = 0; i < 2; ++i) {
                auto &write = writes[i];
                write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                write.dstSet = f.set;
                write.dstBinding = i;
                write.descriptorCount = 1;
                write.descriptorType = ps[i].type;
            }
            writes[0].pImageInfo = &info;
            writes[1].pBufferInfo = &buffer;
            vkUpdateDescriptorSets(device, 2, writes, 0, nullptr);
        }
    }
    static std::filesystem::path resolveShader(const std::string &file) {
        std::error_code ec;
        auto exe = std::filesystem::read_symlink("/proc/self/exe", ec);
        auto shaderPath = exe.parent_path() / "shaders" / (file + ".spv");
#ifdef MK_SHADER_DIR
        if (!std::filesystem::is_regular_file(shaderPath, ec))
            shaderPath = std::filesystem::path(MK_SHADER_DIR) / (file + ".spv");
#endif
        return shaderPath;
    }
    VkShaderModule shader(const std::string &file) {
        const auto path = resolveShader(file).string();
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        auto bytes = static_cast<std::streamoff>(in.tellg());
        if (bytes <= 0 || bytes % 4)
            throw std::runtime_error("Missing or invalid shader " + path);
        std::vector<uint32_t> code(bytes / 4);
        if (!in.seekg(0).read(reinterpret_cast<char *>(code.data()), bytes))
            throw std::runtime_error("Cannot read " + path);
        VkShaderModuleCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        ci.codeSize = bytes;
        ci.pCode = code.data();
        VkShaderModule out;
        VK(vkCreateShaderModule(device, &ci, nullptr, &out));
        return out;
    }
    void pipeline(VkPipeline &out, const std::string &name) {
        bool batch = name == "batch";
        bool terrain = name == "land" || batch;
        VkVertexInputBindingDescription bindings[] = {
            {0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX},
            {1, sizeof(IndirectRecord), VK_VERTEX_INPUT_RATE_INSTANCE}};
        VkVertexInputAttributeDescription attrs[] = {
            {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},
            {1, 0, VK_FORMAT_R8G8B8A8_UNORM, 12},
            {2, 0, VK_FORMAT_R32_UINT, 16},
            {3, 1, VK_FORMAT_R32G32B32_SFLOAT, offsetof(IndirectRecord, xyz)}};
        VkPipelineVertexInputStateCreateInfo vi{};
        vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        if (name != "sky") {
            vi.vertexBindingDescriptionCount = batch ? 2 : 1;
            vi.pVertexBindingDescriptions = bindings;
            vi.vertexAttributeDescriptionCount = batch ? 4 : 3;
            vi.pVertexAttributeDescriptions = attrs;
        }
        VkPipelineInputAssemblyStateCreateInfo ia{};
        ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo vp{};
        vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        vp.viewportCount = vp.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rs{};
        rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rs.cullMode = terrain ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE;
        rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.lineWidth = 1;
        VkPipelineMultisampleStateCreateInfo ms{};
        ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo ds{};
        ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        ds.depthTestEnable = terrain || name == "sky";
        ds.depthWriteEnable = terrain;
        ds.depthCompareOp = terrain ? VK_COMPARE_OP_GREATER : VK_COMPARE_OP_GREATER_OR_EQUAL;
        VkPipelineColorBlendAttachmentState a{};
        a.colorWriteMask = 15;
        a.blendEnable = name == "hud";
        a.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        a.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        a.dstColorBlendFactor = a.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        VkPipelineColorBlendStateCreateInfo blend{};
        blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        blend.attachmentCount = 1;
        blend.pAttachments = &a;
        VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dyn{};
        dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dyn.dynamicStateCount = 2;
        dyn.pDynamicStates = states;
        VkPipelineRenderingCreateInfo ri{};
        ri.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
        ri.colorAttachmentCount = 1;
        ri.pColorAttachmentFormats = &format;
        ri.depthAttachmentFormat = depthFmt;
        VkPipelineShaderStageCreateInfo shaders[2]{};
        for (auto &s : shaders) {
            s.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            s.pName = "main";
        }
        shaders[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        shaders[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        VkGraphicsPipelineCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        ci.pNext = &ri;
        ci.stageCount = 2;
        ci.pStages = shaders;
        ci.layout = layout;
        ci.pVertexInputState = &vi;
        ci.pInputAssemblyState = &ia;
        ci.pViewportState = &vp;
        ci.pRasterizationState = &rs;
        ci.pMultisampleState = &ms;
        ci.pDepthStencilState = &ds;
        ci.pColorBlendState = &blend;
        ci.pDynamicState = &dyn;
        shaders[0].module = shader(name + ".vert");
        try {
            shaders[1].module = shader(batch ? "land.frag" : name + ".frag");
        } catch (...) {
            vkDestroyShaderModule(device, shaders[0].module, nullptr);
            throw;
        }
        auto result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &ci, nullptr, &out);
        for (auto &s : shaders)
            vkDestroyShaderModule(device, s.module, nullptr);
        check(result, name.c_str());
    }
    bool rebuild(uint32_t w, uint32_t h) {
        VkSurfaceCapabilitiesKHR caps;
        VK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps));
        auto extent = caps.currentExtent;
        if (extent.width == UINT32_MAX)
            extent = {std::clamp(w, caps.minImageExtent.width, caps.maxImageExtent.width),
                      std::clamp(h, caps.minImageExtent.height, caps.maxImageExtent.height)};
        if (!extent.width || !extent.height)
            return false;
        VK(vkDeviceWaitIdle(device));
        dropSwap();
        size = extent;
        auto formats = enumerate<VkSurfaceFormatKHR>(
            [&](auto n, auto p) { return vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, n, p); });
        VkSurfaceFormatKHR chosen{};
        for (auto f : {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_SRGB,
                       VK_FORMAT_R8G8B8A8_SRGB}) {
            auto it = std::ranges::find(formats, f, &VkSurfaceFormatKHR::format);
            if (it != formats.end()) {
                chosen = *it;
                break;
            }
        }
        if (!chosen.format)
            throw std::runtime_error("No compatible RGBA surface format");
        if (format != chosen.format) {
            format = chosen.format;
            for (auto p : {&sky, &land, &batchPipeline, &hud}) {
                vkDestroyPipeline(device, *p, nullptr);
                *p = {};
            }
            pipeline(sky, "sky");
            pipeline(land, "land");
            if (mdiThreshold && std::filesystem::is_regular_file(resolveShader("batch.vert")))
                pipeline(batchPipeline, "batch");
            pipeline(hud, "hud");
        }
        auto modes = enumerate<VkPresentModeKHR>(
            [&](auto n, auto p) { return vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, n, p); });
        VkSwapchainCreateInfoKHR ci{};
        ci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
        ci.surface = surface;
        ci.minImageCount = std::max(3u, caps.minImageCount);
        if (caps.maxImageCount)
            ci.minImageCount = std::min(ci.minImageCount, caps.maxImageCount);
        ci.imageFormat = format;
        ci.imageColorSpace = chosen.colorSpace;
        ci.imageExtent = size;
        ci.imageArrayLayers = 1;
        ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        canRead = caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        if (canRead)
            ci.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        ci.preTransform = caps.currentTransform;
        for (auto a : {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
                       VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR})
            if (caps.supportedCompositeAlpha & a) {
                ci.compositeAlpha = a;
                break;
            }
        ci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        if (!vsync)
            for (auto mode : {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR})
                if (std::ranges::find(modes, mode) != modes.end()) {
                    ci.presentMode = mode;
                    break;
                }
        ci.clipped = true;
        VK(vkCreateSwapchainKHR(device, &ci, nullptr, &swap));
        for (auto image : enumerate<VkImage>(
                 [&](auto n, auto p) { return vkGetSwapchainImagesKHR(device, swap, n, p); })) {
            auto &t = targets.emplace_back();
            t.image = image;
            t.done = semaphore();
            t.colorView = view(image, format, VK_IMAGE_ASPECT_COLOR_BIT);
            makeImage(t.depth, t.memory, size, depthFmt, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
            t.depthView = view(t.depth, depthFmt, VK_IMAGE_ASPECT_DEPTH_BIT);
        }
        dirty = false;
        return true;
    }

    // Build page groups in first-visible order. Direct geometry delimits runs,
    // so actors and globe meshes remain in their original draw positions.
    bool prepareIndirect(std::span<const Draw> draws, Frame &frame) {
        if (!batchPipeline || draws.size() < mdiThreshold)
            return false;
        groups.clear();
        items.clear();
        size_t run = 0;
        uint64_t records = 0;
        for (const auto &d : draws) {
            auto it = chunks.find(d.id);
            if (it == chunks.end())
                continue;
            const auto &m = it->second;
            if (!m.quads) {
                groups.push_back({m.page, 0, 0, &m, &d});
                run = groups.size();
                continue;
            }
            auto &g = m.page->group;
            if (g < run || g >= groups.size() || groups[g].page != m.page) {
                g = groups.size();
                groups.push_back({m.page});
            }
            const auto quads = m.bytes / (4 * sizeof(Vertex));
            const auto count = uint32_t((quads + quadsPerBatch - 1) / quadsPerBatch);
            records += count;
            if (records > UINT32_MAX)
                return false;
            groups[g].count += count;
            items.push_back({&m, &d, g});
        }
        if (items.size() < mdiThreshold)
            return false;
        const VkDeviceSize required = records * sizeof(IndirectRecord);
        if (frame.indirectBytes < required) {
            // The frame fence completed before recording, so this allocation
            // cannot be referenced by an outstanding indirect submission.
            auto capacity = std::bit_ceil(std::max<VkDeviceSize>(required, 4096));
            auto replacement = makeBuffer(
                capacity, false, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
            release(frame.indirect);
            frame.indirect = replacement;
            frame.indirectBytes = capacity;
        }
        uint32_t first = 0;
        for (auto &g : groups) {
            g.cursor = first;
            first += g.count;
        }
        // Scatter stable runs into disjoint ranges. firstInstance fetches the
        // offset at byte 20 of the same record, even on a split indirect call.
        for (auto &item : items) {
            const auto &m = *item.mesh;
            auto &cursor = groups[item.group].cursor;
            auto base = uint32_t(m.start / sizeof(Vertex));
            const auto &p = item.draw->offset;
            auto quads = uint32_t(m.bytes / (4 * sizeof(Vertex)));
            while (quads) {
                auto n = std::min(quads, quadsPerBatch);
                IndirectRecord record{{6 * n, 1, 0, int32_t(base), cursor}, {p.x, p.y, p.z}};
                std::memcpy(frame.indirect.ptr + sizeof(record) * cursor, &record, sizeof(record));
                ++cursor;
                base += 4 * n;
                quads -= n;
            }
        }
        return true;
    }

    void draw(VkCommandBuffer cmd, Target &t, const Push &push, std::span<const Draw> draws, Mesh overlay) {
        transition(cmd, t.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                   VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                   VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                   VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT);
        constexpr auto tests =
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        transition(cmd, t.depth, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                   tests, tests, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                   VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                   {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1});
        VkRenderingAttachmentInfo color{};
        color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        color.imageView = t.colorView;
        color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        auto depth = color;
        depth.imageView = t.depthView;
        depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depth.clearValue.depthStencil.depth = 0;
        depth.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        VkRenderingInfo ri{};
        ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
        ri.renderArea.extent = size;
        ri.layerCount = 1;
        ri.colorAttachmentCount = 1;
        ri.pColorAttachments = &color;
        ri.pDepthAttachment = &depth;
        vkCmdBeginRendering(cmd, &ri);
        VkViewport vp{0, 0, float(size.width), float(size.height), 0, 1};
        vkCmdSetViewport(cmd, 0, 1, &vp);
        vkCmdSetScissor(cmd, 0, 1, &ri.renderArea);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &frames[next].set, 0,
                                nullptr);
        vkCmdPushConstants(cmd, layout, stages, 0, sizeof(Push), &push);
        vkCmdBindIndexBuffer(cmd, quadIndices.handle, 0, VK_INDEX_TYPE_UINT16);
        Page *bound = nullptr;
        auto emit = [&](Mesh m) {
            if (bound != m.page) {
                bound = m.page;
                VkDeviceSize zero = 0;
                vkCmdBindVertexBuffers(cmd, 0, 1, &bound->buffer.handle, &zero);
            }
            const auto count = uint32_t(m.bytes / sizeof(Vertex));
            const auto first = uint32_t(m.start / sizeof(Vertex));
            if (!m.quads) {
                vkCmdDraw(cmd, count, 1, first, 0);
                return;
            }
            for (uint32_t q = 0; q < count / 4; q += quadsPerBatch) {
                auto batch = std::min(count / 4 - q, quadsPerBatch);
                vkCmdDrawIndexed(cmd, batch * 6, 1, 0, int32_t(first + 4 * q), 0);
            }
        };
        mdiCalls = 0;
        auto &frame = frames[next];
        if (prepareIndirect(draws, frame)) {
            VkDeviceSize zero = 0;
            vkCmdBindVertexBuffers(cmd, 1, 1, &frame.indirect.handle, &zero);
            VkPipeline current{};
            for (const auto &g : groups) {
                auto pipelineHandle = g.direct ? land : batchPipeline;
                if (current != pipelineHandle) {
                    current = pipelineHandle;
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, current);
                }
                if (g.direct) {
                    vkCmdPushConstants(cmd, layout, stages, offsetof(Push, offset), 12, &g.draw->offset);
                    emit(*g.direct);
                    continue;
                }
                bound = g.page;
                vkCmdBindVertexBuffers(cmd, 0, 1, &bound->buffer.handle, &zero);
                uint32_t start = g.cursor - g.count;
                while (start < g.cursor) {
                    auto count = std::min(g.cursor - start, selected.props.limits.maxDrawIndirectCount);
                    vkCmdDrawIndexedIndirect(cmd, frame.indirect.handle, sizeof(IndirectRecord) * start,
                                             count, sizeof(IndirectRecord));
                    ++mdiCalls;
                    start += count;
                }
            }
        } else {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, land);
            for (auto &d : draws) {
                auto it = chunks.find(d.id);
                if (it == chunks.end())
                    continue;
                vkCmdPushConstants(cmd, layout, stages, offsetof(Push, offset), 12, &d.offset);
                emit(it->second);
            }
        }
        // The sky at reversed depth zero fills only pixels not covered by opaque geometry.
        vkCmdPushConstants(cmd, layout, stages, offsetof(Push, offset), 16, &push.offset);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sky);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        if (overlay.page) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, hud);
            emit(overlay);
        }
        vkCmdEndRendering(cmd);
    }
    void save(const char *path) {
        std::ofstream out(path, std::ios::binary);
        out << "P6\n" << size.width << " " << size.height << "\n255\n";
        bool bgra = format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB;
        auto p = reinterpret_cast<char *>(readback.ptr);
        std::vector<char> row(3 * size.width);
        for (unsigned y = 0; y < size.height; ++y) {
            for (unsigned x = 0; x < size.width; ++x, p += 4) {
                row[3 * x] = p[bgra ? 2 : 0];
                row[3 * x + 1] = p[1];
                row[3 * x + 2] = p[bgra ? 0 : 2];
            }
            out.write(row.data(), row.size());
        }
        out.close();
        if (!out)
            throw std::runtime_error(std::string("Cannot save screenshot ") + path);
        release(readback);
        readback = {};
    }

    void render(const Push &push, std::span<const Draw> draws, std::span<const Vertex> ui, const char *path,
                uint64_t savedHud) {
        int w{}, h{};
        if (!SDL_GetWindowSizeInPixels(window, &w, &h) || w < 1 || h < 1 ||
            (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED))
            return;
        if ((dirty || size.width != unsigned(w) || size.height != unsigned(h)) && !rebuild(w, h))
            return;
        auto &f = frames[next];
        VK(vkWaitForFences(device, 1, &f.fence, true, UINT64_MAX));
        // The frame fence already covers both queries. Never wait for profiling.
        if (f.measured) {
            uint64_t ticks[2]{};
            auto status = vkGetQueryPoolResults(device, timestamps, 2 * next, 2, sizeof(ticks), ticks,
                                                sizeof(uint64_t), VK_QUERY_RESULT_64_BIT);
            if (status == VK_SUCCESS)
                gpuMs = double((ticks[1] - ticks[0]) & timestampMask) * msPerTick;
            else if (status != VK_NOT_READY)
                check(status, "vkGetQueryPoolResults");
            f.measured = false;
        }
        for (auto m : f.retired)
            reclaim(m);
        if (!f.retired.empty())
            trimPages();
        f.retired.clear();
        std::memcpy(f.lightBuffer.ptr, points.data(), sizeof(points));
        uint32_t index{};
        auto r = vkAcquireNextImageKHR(device, swap, UINT64_MAX, f.ready, VK_NULL_HANDLE, &index);
        if (r == VK_ERROR_OUT_OF_DATE_KHR) {
            dirty = true;
            return;
        }
        if (r == VK_SUBOPTIMAL_KHR)
            dirty = true;
        else
            check(r, "vkAcquireNextImageKHR");
        auto &t = targets[index];
        Mesh overlay{};
        if (savedHud) {
            overlay = chunks.at(savedHud);
        } else if (!ui.empty()) {
            // Keep a reusable HUD range per fenced frame, growing in vertex units.
            if (f.overlay.bytes < ui.size_bytes()) {
                if (f.overlay.page)
                    reclaim(f.overlay);
                f.overlay = reserveRange(sizeof(Vertex) * std::bit_ceil(ui.size()));
            }
            overlay = f.overlay;
            overlay.bytes = ui.size_bytes();
            std::memcpy(overlay.page->buffer.ptr + overlay.start, ui.data(), overlay.bytes);
        }
        auto cmd = f.cmd;
        VK(vkResetCommandBuffer(cmd, 0));
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VK(vkBeginCommandBuffer(cmd, &begin));
        flushCopies(cmd, f);
        if (timestamps) {
            vkCmdResetQueryPool(cmd, timestamps, 2 * next, 2);
            vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, timestamps, 2 * next);
        }
        draw(cmd, t, push, draws, overlay);
        if (timestamps)
            vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, timestamps, 2 * next + 1);
        constexpr auto output = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        if (path) {
            if (!canRead)
                throw std::runtime_error("Surface does not support screenshot transfer");
            readback = makeBuffer(VkDeviceSize(size.width) * size.height * 4, true);
            transition(cmd, t.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, output, VK_PIPELINE_STAGE_TRANSFER_BIT,
                       VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
            VkBufferImageCopy copy{};
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageExtent = {size.width, size.height, 1};
            vkCmdCopyImageToBuffer(cmd, t.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.handle, 1,
                                   &copy);
            VkMemoryBarrier host{};
            host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
            host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host,
                                 0, nullptr, 0, nullptr);
            transition(cmd, t.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                       VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                       VK_ACCESS_TRANSFER_READ_BIT, 0);
        } else
            transition(cmd, t.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                       VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, output, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                       VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0);
        VK(vkEndCommandBuffer(cmd));
        VkSubmitInfo submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        VkPipelineStageFlags wait = output;
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &f.ready;
        submit.pWaitDstStageMask = &wait;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &t.done;
        VK(vkResetFences(device, 1, &f.fence));
        VK(vkQueueSubmit(queue, 1, &submit, f.fence));
        f.measured = timestamps != VK_NULL_HANDLE;
        next ^= 1;
        VkPresentInfoKHR present{};
        present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &t.done;
        present.swapchainCount = 1;
        present.pSwapchains = &swap;
        present.pImageIndices = &index;
        r = vkQueuePresentKHR(queue, &present);
        if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR)
            dirty = true;
        else
            check(r, "vkQueuePresentKHR");
        if (path) {
            VK(vkWaitForFences(device, 1, &f.fence, true, UINT64_MAX));
            save(path);
        }
    }
};

Gpu::Gpu(SDL_Window *window, bool vsync, std::span<const uint32_t> tiles, uint32_t tileSize, bool timing,
         int deviceIndex)
    : impl(std::make_unique<Impl>()) {
    impl->window = window;
    impl->vsync = vsync;
    impl->setup(timing, deviceIndex);
    impl->textures(tiles, tileSize);
}
Gpu::~Gpu() = default;
std::string Gpu::devices() {
    if (!SDL_Vulkan_LoadLibrary(nullptr))
        throw std::runtime_error(SDL_GetError());
    struct Loader {
        VkInstance instance{};
        ~Loader() {
            if (instance)
                vkDestroyInstance(instance, nullptr);
            SDL_Vulkan_UnloadLibrary();
        }
    } loader;
    loader.instance = createInstance();
    std::string result;
    for (const auto &a : adapters(loader.instance, VK_NULL_HANDLE))
        result += a.summary() + "\n";
    return result;
}
std::unique_ptr<TerrainGpu> Gpu::terrainDevice(int requested) const {
    if (requested == -2) {
        // Select a physically separate discrete card only. Do not spend the
        // rendering card's frame budget or silently switch to a CPU driver.
        std::optional<Adapter> best;
        for (auto &a : adapters(impl->instance, impl->surface)) {
            if (a.gpu == impl->gpu || !a.terrainCapable ||
                a.props.deviceType != VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)
                continue;
            if (!best || a.score() > best->score())
                best = a;
        }
        if (!best)
            return {};
        requested = best->index;
    }
    return std::make_unique<TerrainGpu>(requested, impl->instance);
}
int Gpu::deviceIndex() const {
    return impl->selected.index;
}
std::string Gpu::description() const {
    auto info = impl->selected;
    info.memory();
    return info.summary() + (impl->stageTerrain ? " | staged terrain" : " | mapped terrain");
}
void Gpu::lights(std::span<const glm::vec4> points) {
    impl->points.fill(glm::vec4(0.f));
    std::copy_n(points.begin(), std::min(points.size(), impl->points.size()), impl->points.begin());
}
void Gpu::erase(uint64_t id) {
    auto it = impl->chunks.find(id);
    if (it == impl->chunks.end())
        return;
    if (!impl->pendingCopies.empty())
        impl->cancelCopy(id);
    // The last submission's fence also covers earlier uses on this queue.
    impl->frames[impl->next ^ 1].retired.push_back(it->second);
    impl->chunks.erase(it);
}
void Gpu::upload(uint64_t id, std::span<const Vertex> data) {
    if (data.empty())
        return erase(id);
    impl->replace(id, data, false);
}
void Gpu::uploadQuads(uint64_t id, std::span<const Vertex> data) {
    if (data.empty())
        return erase(id);
    if (data.size() % 4)
        throw std::invalid_argument("Incomplete terrain quad");
    impl->replace(id, data, true);
}
uint32_t Gpu::lastMdiCalls() const {
    return impl->mdiCalls;
}
double Gpu::lastGpuMs() const {
    return impl->gpuMs;
}
void Gpu::render(const Push &push, std::span<const Draw> draws, std::span<const Vertex> hud,
                 const char *screenshot, uint64_t savedHud) {
    impl->render(push, draws, hud, screenshot, savedHud);
}
} // namespace mk
