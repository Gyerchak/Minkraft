#include "terrain_gpu.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <vector>
#include <vulkan/vulkan.h>

namespace mk {
namespace {
constexpr std::uint32_t groupSize = 64;
constexpr double minimumScale = 0.1;
constexpr double coordinateLimit = 1010000000.0;

template <class T> T structure(VkStructureType type) {
    T value{};
    value.sType = type;
    return value;
}

void check(VkResult result, const char *operation) {
    if (result != VK_SUCCESS)
        throw std::runtime_error(std::string(operation) + " failed with Vulkan status " +
                                 std::to_string(result));
}

struct Settings {
    double scale, relief;
    std::uint32_t count, seed, endless;
    std::uint32_t padding = 0;
};

static_assert(sizeof(SurfacePoint) == 32 && offsetof(SurfacePoint, lat) == 24);
static_assert(sizeof(SurfaceResult) == 8 && offsetof(SurfaceResult, biome) == 4);
static_assert(sizeof(Settings) == 32 && offsetof(Settings, endless) == 24);

std::vector<std::uint32_t> shader_code() {
    namespace fs = std::filesystem;
    std::error_code error;
    const auto executable = fs::read_symlink("/proc/self/exe", error);
    auto path = executable.parent_path() / "shaders/surface.comp.spv";
    std::ifstream input;
    if (!error)
        input.open(path, std::ios::binary | std::ios::ate);
#ifdef MK_SHADER_DIR
    if (!input) {
        path = fs::path(MK_SHADER_DIR) / "surface.comp.spv";
        input.open(path, std::ios::binary | std::ios::ate);
    }
#endif
    if (!input)
        throw std::runtime_error("Cannot open terrain compute shader " + path.string());
    const auto bytes = input.tellg();
    if (bytes < 20 || bytes > 1024 * 1024 || bytes % 4 != 0)
        throw std::runtime_error("Invalid terrain compute shader size");
    std::vector<std::uint32_t> code(static_cast<std::size_t>(bytes) / sizeof(std::uint32_t));
    if (!input.seekg(0) || !input.read(reinterpret_cast<char *>(code.data()), bytes) ||
        code.front() != 0x07230203u)
        throw std::runtime_error("Invalid terrain compute shader contents");
    return code;
}

struct Buffer {
    VkBuffer buffer{};
    VkDeviceMemory memory{};
    void *mapped{};
    bool coherent{};
};
} // namespace

struct TerrainGpu::State {
    VkInstance instance{};
    VkPhysicalDevice physical{};
    VkDevice device{};
    VkQueue queue{};
    VkPhysicalDeviceMemoryProperties memoryProperties{};
    VkCommandPool commandPool{};
    VkCommandBuffer command{};
    VkFence fence{};
    VkShaderModule shader{};
    VkDescriptorSetLayout descriptorLayout{};
    VkDescriptorPool descriptorPool{};
    VkDescriptorSet descriptors{};
    VkPipelineLayout pipelineLayout{};
    VkPipeline pipeline{};
    Buffer input;
    Buffer output;
    std::string name;
    bool pending = false;
    bool failed = false;

    ~State() {
        if (device) {
            if (pending)
                vkDeviceWaitIdle(device);
            if (pipeline)
                vkDestroyPipeline(device, pipeline, nullptr);
            if (pipelineLayout)
                vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
            if (shader)
                vkDestroyShaderModule(device, shader, nullptr);
            if (descriptorPool)
                vkDestroyDescriptorPool(device, descriptorPool, nullptr);
            if (descriptorLayout)
                vkDestroyDescriptorSetLayout(device, descriptorLayout, nullptr);
            if (fence)
                vkDestroyFence(device, fence, nullptr);
            if (commandPool)
                vkDestroyCommandPool(device, commandPool, nullptr);
            release(input);
            release(output);
            vkDestroyDevice(device, nullptr);
        }
    }

    void open(int index, VkInstance rendererInstance) {
        // Share the renderer instance so adapter indices cannot change between
        // device enumerations. The rendering context outlives the stream.
        instance = rendererInstance;
        std::uint32_t count = 0;
        check(vkEnumeratePhysicalDevices(instance, &count, nullptr), "Counting Vulkan devices");
        if (index < 0 || static_cast<std::uint32_t>(index) >= count)
            throw std::runtime_error("Invalid terrain compute device index " + std::to_string(index));
        std::vector<VkPhysicalDevice> devices(count);
        check(vkEnumeratePhysicalDevices(instance, &count, devices.data()), "Enumerating Vulkan devices");
        if (static_cast<std::uint32_t>(index) >= count)
            throw std::runtime_error("Terrain compute device disappeared during enumeration");
        physical = devices[static_cast<std::size_t>(index)];

        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(physical, &properties);
        name = properties.deviceName;
        VkPhysicalDeviceFeatures available{};
        vkGetPhysicalDeviceFeatures(physical, &available);
        if (!available.shaderFloat64)
            throw std::runtime_error(name + " does not support shaderFloat64");
        vkGetPhysicalDeviceMemoryProperties(physical, &memoryProperties);

        std::uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, families.data());
        std::optional<std::uint32_t> family;
        for (std::uint32_t i = 0; i < familyCount; ++i) {
            if (families[i].queueCount == 0 || !(families[i].queueFlags & VK_QUEUE_COMPUTE_BIT))
                continue;
            if (!family)
                family = i;
            if (!(families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) {
                family = i;
                break;
            }
        }
        if (!family)
            throw std::runtime_error(name + " has no compute-capable Vulkan queue");

        const float priority = 1.0f;
        auto queueInfo = structure<VkDeviceQueueCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO);
        queueInfo.queueFamilyIndex = *family;
        queueInfo.queueCount = 1;
        queueInfo.pQueuePriorities = &priority;
        VkPhysicalDeviceFeatures features{};
        features.shaderFloat64 = VK_TRUE;
        auto deviceInfo = structure<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);
        deviceInfo.queueCreateInfoCount = 1;
        deviceInfo.pQueueCreateInfos = &queueInfo;
        deviceInfo.pEnabledFeatures = &features;
        check(vkCreateDevice(physical, &deviceInfo, nullptr, &device), "Opening terrain compute device");
        vkGetDeviceQueue(device, *family, 0, &queue);

        auto pool = structure<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
        pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pool.queueFamilyIndex = *family;
        check(vkCreateCommandPool(device, &pool, nullptr, &commandPool), "Creating terrain command pool");
        auto allocation =
            structure<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
        allocation.commandPool = commandPool;
        allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocation.commandBufferCount = 1;
        check(vkAllocateCommandBuffers(device, &allocation, &command), "Allocating terrain commands");
        auto fenceInfo = structure<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
        check(vkCreateFence(device, &fenceInfo, nullptr, &fence), "Creating terrain compute fence");

        allocate(input, capacity * sizeof(SurfacePoint), VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        allocate(output, capacity * sizeof(SurfaceResult), VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
        create_pipeline();
    }

    void release(Buffer &storage) {
        if (storage.mapped)
            vkUnmapMemory(device, storage.memory);
        if (storage.buffer)
            vkDestroyBuffer(device, storage.buffer, nullptr);
        if (storage.memory)
            vkFreeMemory(device, storage.memory, nullptr);
    }

    void allocate(Buffer &storage, VkDeviceSize size, VkMemoryPropertyFlags preferred) {
        auto info = structure<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
        info.size = size;
        info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        check(vkCreateBuffer(device, &info, nullptr, &storage.buffer), "Creating terrain storage buffer");

        VkMemoryRequirements requirements{};
        vkGetBufferMemoryRequirements(device, storage.buffer, &requirements);
        std::optional<std::uint32_t> selected;
        int bestScore = -1;
        for (std::uint32_t i = 0; i < memoryProperties.memoryTypeCount; ++i) {
            const auto flags = memoryProperties.memoryTypes[i].propertyFlags;
            if (!(requirements.memoryTypeBits & (1u << i)) || !(flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))
                continue;
            const int score = 2 * static_cast<int>((flags & preferred) != 0) +
                              static_cast<int>((flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0);
            if (score > bestScore) {
                selected = i;
                bestScore = score;
            }
        }
        if (!selected)
            throw std::runtime_error(name + " has no host-visible terrain buffer memory");
        storage.coherent = (memoryProperties.memoryTypes[*selected].propertyFlags &
                            VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;

        auto memory = structure<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
        memory.allocationSize = requirements.size;
        memory.memoryTypeIndex = *selected;
        check(vkAllocateMemory(device, &memory, nullptr, &storage.memory),
              "Allocating terrain buffer memory");
        check(vkBindBufferMemory(device, storage.buffer, storage.memory, 0), "Binding terrain buffer memory");
        check(vkMapMemory(device, storage.memory, 0, VK_WHOLE_SIZE, 0, &storage.mapped),
              "Mapping terrain buffer");
    }

    void create_pipeline() {
        const auto code = shader_code();
        auto module = structure<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
        module.codeSize = code.size() * sizeof(code[0]);
        module.pCode = code.data();
        check(vkCreateShaderModule(device, &module, nullptr, &shader), "Creating terrain shader");

        const VkDescriptorSetLayoutBinding bindings[] = {
            {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
        auto layout =
            structure<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
        layout.bindingCount = 2;
        layout.pBindings = bindings;
        check(vkCreateDescriptorSetLayout(device, &layout, nullptr, &descriptorLayout),
              "Creating terrain descriptor layout");

        const VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2};
        auto pool = structure<VkDescriptorPoolCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
        pool.maxSets = 1;
        pool.poolSizeCount = 1;
        pool.pPoolSizes = &poolSize;
        check(vkCreateDescriptorPool(device, &pool, nullptr, &descriptorPool),
              "Creating terrain descriptor pool");

        auto allocate =
            structure<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
        allocate.descriptorPool = descriptorPool;
        allocate.descriptorSetCount = 1;
        allocate.pSetLayouts = &descriptorLayout;
        check(vkAllocateDescriptorSets(device, &allocate, &descriptors), "Allocating terrain descriptors");
        const VkDescriptorBufferInfo buffers[] = {{input.buffer, 0, VK_WHOLE_SIZE},
                                                  {output.buffer, 0, VK_WHOLE_SIZE}};
        VkWriteDescriptorSet writes[2]{};
        for (std::uint32_t i = 0; i < 2; ++i) {
            auto &write = writes[i];
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = descriptors;
            write.dstBinding = i;
            write.descriptorCount = 1;
            write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            write.pBufferInfo = &buffers[i];
        }
        vkUpdateDescriptorSets(device, 2, writes, 0, nullptr);

        const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Settings)};
        auto pipelineInfo =
            structure<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
        pipelineInfo.setLayoutCount = 1;
        pipelineInfo.pSetLayouts = &descriptorLayout;
        pipelineInfo.pushConstantRangeCount = 1;
        pipelineInfo.pPushConstantRanges = &push;
        check(vkCreatePipelineLayout(device, &pipelineInfo, nullptr, &pipelineLayout),
              "Creating terrain pipeline layout");
        auto stage =
            structure<VkPipelineShaderStageCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO);
        stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        stage.module = shader;
        stage.pName = "main";
        auto compute = structure<VkComputePipelineCreateInfo>(VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO);
        compute.stage = stage;
        compute.layout = pipelineLayout;
        check(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &compute, nullptr, &pipeline),
              "Creating terrain compute pipeline");
    }

    void dispatch(const Settings &settings) {
        check(vkResetCommandBuffer(command, 0), "Resetting terrain commands");
        auto begin = structure<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vkBeginCommandBuffer(command, &begin), "Recording terrain commands");
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout, 0, 1, &descriptors,
                                0, nullptr);
        vkCmdPushConstants(command, pipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(settings),
                           &settings);
        vkCmdDispatch(command, (settings.count + groupSize - 1) / groupSize, 1, 1);

        auto barrier = structure<VkBufferMemoryBarrier>(VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER);
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer = output.buffer;
        barrier.size = VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0,
                             nullptr, 1, &barrier, 0, nullptr);
        check(vkEndCommandBuffer(command), "Finishing terrain commands");
        check(vkResetFences(device, 1, &fence), "Resetting terrain fence");

        auto submit = structure<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &command;
        check(vkQueueSubmit(queue, 1, &submit, fence), "Submitting terrain compute dispatch");
        pending = true;
        check(vkWaitForFences(device, 1, &fence, VK_TRUE, std::numeric_limits<std::uint64_t>::max()),
              "Waiting for terrain compute dispatch");
        pending = false;
    }
};

TerrainGpu::TerrainGpu(int deviceIndex, VkInstance instance) : state_(std::make_unique<State>()) {
    state_->open(deviceIndex, instance);
}

TerrainGpu::~TerrainGpu() = default;

std::string TerrainGpu::description() const {
    return state_->name;
}

void TerrainGpu::generate(std::span<const SurfacePoint> points, std::span<SurfaceResult> results,
                          std::uint32_t seed, double scale, double relief, bool endless) {
    if (points.size() != results.size() || points.size() > capacity)
        throw std::invalid_argument("Invalid terrain compute batch size");
    if (points.empty())
        return;
    if (!std::isfinite(scale) || scale < minimumScale || !std::isfinite(relief))
        throw std::invalid_argument("Invalid terrain compute scale or relief");
    if (std::ranges::any_of(points, [endless](const SurfacePoint &point) {
            return !(std::abs(point.x) <= coordinateLimit && std::abs(point.y) <= coordinateLimit &&
                     std::abs(point.z) <= coordinateLimit && (endless || std::abs(point.lat) <= 90.0));
        }))
        throw std::invalid_argument("Terrain compute point outside supported bounds");

    auto &local = *state_;
    if (local.failed)
        throw std::runtime_error("Terrain compute device failed a previous dispatch");
    try {
        std::memcpy(local.input.mapped, points.data(), points.size_bytes());
        auto range = structure<VkMappedMemoryRange>(VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE);
        range.size = VK_WHOLE_SIZE;
        if (!local.input.coherent) {
            range.memory = local.input.memory;
            check(vkFlushMappedMemoryRanges(local.device, 1, &range), "Flushing terrain compute input");
        }
        local.dispatch({scale, relief, static_cast<std::uint32_t>(points.size()), seed,
                        static_cast<std::uint32_t>(endless)});
        if (!local.output.coherent) {
            range.memory = local.output.memory;
            check(vkInvalidateMappedMemoryRanges(local.device, 1, &range),
                  "Invalidating terrain compute output");
        }
        std::memcpy(results.data(), local.output.mapped, results.size_bytes());
    } catch (...) {
        local.failed = true;
        throw;
    }
}
} // namespace mk
