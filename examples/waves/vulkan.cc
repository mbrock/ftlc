// MIT License, see LICENSE
// Linux test host. Only this translation unit needs the Vulkan SDK.
#include "waves.hh"
#include <vulkan/vulkan.h>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" const unsigned char shader_start[], shader_end[];
extern "C" const void* ftl_live_pending_symbol(const char*);

namespace {
constexpr unsigned n = 4099, lanes = (n + 63) / 64 * 64;
Sample cpu[lanes];
Water water{{cpu}, 0.25f};
World world{n, {&water}, 0.5f};
VkInstance instance;
VkDevice device;
VkQueue queue;
VkCommandPool pool;
VkCommandBuffer cmd;
VkPipelineLayout layout;
VkPipeline active, candidate;
VkBuffer buffer;
VkDeviceMemory memory;
VkDeviceAddress root;
unsigned char* mapped;
constexpr size_t water_at = 96, points_at = 256;
static_assert(offsetof(World, water) == 8 && offsetof(World, blend) == 16 && offsetof(Water, tide) == 8);

void check(VkResult r) {
    if (r != VK_SUCCESS) { fprintf(stderr, "Vulkan error %d\n", r); exit(1); }
}
}

extern "C" bool prepare_pipeline(unsigned long revision) {
    auto begin = std::chrono::steady_clock::now();
    const void* first = revision ? ftl_live_pending_symbol("shader_start") : shader_start;
    const void* end = revision ? ftl_live_pending_symbol("shader_end") : shader_end;
    if (!first || !end) {
        fprintf(stderr, "revision %lu: missing shader, retaining both halves\n", revision);
        return false;
    }
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.pCode = static_cast<const uint32_t*>(first);
    info.codeSize = uintptr_t(end) - uintptr_t(first);
    VkShaderModule shader;
    if (vkCreateShaderModule(device, &info, nullptr, &shader) != VK_SUCCESS) return false;
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.layout = layout;
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
                VK_SHADER_STAGE_COMPUTE_BIT, shader, "main"};
    VkResult r = vkCreateComputePipelines(device, {}, 1, &ci, nullptr, &candidate);
    vkDestroyShaderModule(device, shader, nullptr);
    auto elapsed = std::chrono::steady_clock::now() - begin;
    fprintf(stderr, "revision %lu: pipeline %.3f ms, result %d\n", revision,
            std::chrono::duration<double, std::milli>(elapsed).count(), r);
    return r == VK_SUCCESS;
}

extern "C" void finish_pipeline(bool accepted) {
    vkDestroyPipeline(device, accepted ? active : candidate, nullptr);
    if (accepted) active = candidate;
    candidate = {};
}

extern "C" World* start() {
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_2;
    VkInstanceCreateInfo ii{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ii.pApplicationInfo = &app;
    check(vkCreateInstance(&ii, nullptr, &instance));
    VkPhysicalDevice gpu{};
    uint32_t count = 1;
    VkResult r = vkEnumeratePhysicalDevices(instance, &count, &gpu);
    if (r != VK_INCOMPLETE) check(r);
    if (!gpu) exit(1);
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    fprintf(stderr, "%s: %u samples, %u spare lanes\n", props.deviceName, n, lanes - n);
    VkQueueFamilyProperties families[32];
    count = 32;
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, families);
    uint32_t family = 0;
    while (family < count && !(families[family].queueFlags & VK_QUEUE_COMPUTE_BIT)) ++family;
    if (family == count) exit(1);
    float priority = 1;
    VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, family, 1, &priority};
    VkPhysicalDeviceBufferDeviceAddressFeatures addr{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES};
    addr.bufferDeviceAddress = true;
    VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &addr, 0, 1, &q};
    check(vkCreateDevice(gpu, &di, nullptr, &device));
    vkGetDeviceQueue(device, family, 0, &queue);
    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, 0, family};
    check(vkCreateCommandPool(device, &pi, nullptr, &pool));
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    check(vkAllocateCommandBuffers(device, &ca, &cmd));
    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(root)};
    VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 0, nullptr, 1, &range};
    check(vkCreatePipelineLayout(device, &li, nullptr, &layout));
    if (!prepare_pipeline(0)) exit(1);
    finish_pipeline(true);

    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = points_at + sizeof(cpu);
    bi.usage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    check(vkCreateBuffer(device, &bi, nullptr, &buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(device, buffer, &req);
    VkPhysicalDeviceMemoryProperties mem;
    vkGetPhysicalDeviceMemoryProperties(gpu, &mem);
    constexpr unsigned flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    unsigned k = 0;
    while (k < mem.memoryTypeCount && (!(req.memoryTypeBits & (1u << k)) || (mem.memoryTypes[k].propertyFlags & flags) != flags)) ++k;
    if (k == mem.memoryTypeCount) exit(1);
    VkMemoryAllocateFlagsInfo af{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, nullptr, VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT};
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &af, req.size, k};
    check(vkAllocateMemory(device, &ai, nullptr, &memory));
    check(vkBindBufferMemory(device, buffer, memory, 0));
    void* data;
    check(vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &data));
    mapped = static_cast<unsigned char*>(data);
    VkBufferDeviceAddressInfo ba{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr, buffer};
    root = vkGetBufferDeviceAddress(device, &ba);
    for (unsigned i = 0; i < lanes; ++i)
        cpu[i] = {float(i % 301) / 17 - 3, float(i % 47) / 46, -7, -0.125f};
    cpu[0] = {1.75f, 1, -7, 0};
    // Replace both pointer fields with device addresses, never cast a host pointer.
    VkDeviceAddress w = root + water_at, s = root + points_at;
    memcpy(mapped + offsetof(World, count), &world.count, sizeof(world.count));
    memcpy(mapped + offsetof(World, water), &w, sizeof(w));
    memcpy(mapped + offsetof(World, blend), &world.blend, sizeof(world.blend));
    memcpy(mapped + water_at + offsetof(Water, samples), &s, sizeof(s));
    memcpy(mapped + water_at + offsetof(Water, tide), &water.tide, sizeof(water.tide));
    memcpy(mapped + points_at, cpu, sizeof(cpu));
    return &world;
}

extern "C" void dispatch_and_compare(unsigned long revision) {
    check(vkResetCommandPool(device, pool, 0));
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    check(vkBeginCommandBuffer(cmd, &begin));
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, active);
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(root), &root);
    vkCmdDispatch(cmd, lanes / 64, 1, 1);
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT,
                            VK_ACCESS_HOST_READ_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 1, &barrier, 0, nullptr, 0, nullptr);
    check(vkEndCommandBuffer(cmd));
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    check(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    check(vkQueueWaitIdle(queue));
    for (unsigned i = 0; i < lanes; ++i) {
        Sample actual;
        memcpy(&actual, mapped + points_at + i * sizeof(Sample), sizeof(Sample));
        if (memcmp(&actual, cpu + i, sizeof(Sample)) || !std::isfinite(actual.height) || (i < n && actual.scale < 0)) {
            fprintf(stderr, "lane %u: CPU %.9g %.9g, Vulkan %.9g %.9g\n", i,
                    cpu[i].scale, cpu[i].height, actual.scale, actual.height);
            exit(1);
        }
    }
    printf("%lu %.9g %.9g\n", revision, cpu[0].scale, cpu[0].height);
    fflush(stdout);
}

extern "C" void stop() {
    vkUnmapMemory(device, memory);
    vkDestroyBuffer(device, buffer, nullptr);
    vkFreeMemory(device, memory, nullptr);
    vkDestroyCommandPool(device, pool, nullptr);
    vkDestroyPipeline(device, active, nullptr);
    vkDestroyPipelineLayout(device, layout, nullptr);
    vkDestroyDevice(device, nullptr);
    vkDestroyInstance(instance, nullptr);
}
