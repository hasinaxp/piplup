// piplup - the part of vulkan.hpp that lets shaders send rays through the scene. Only GPUs with ray queries have it:
// NVIDIA from RTX, AMD from RX 6000, Intel Arc.
// Each mesh gets a "ray shape" once (Vulkan: a bottom level acceleration structure), and each frame a "ray world"
// (top level) says where they stand.

#define PIP__RAY_FUNCTIONS(X) X(vkGetAccelerationStructureBuildSizesKHR) X(vkCreateAccelerationStructureKHR) X(vkDestroyAccelerationStructureKHR) \
                              X(vkCmdBuildAccelerationStructuresKHR) X(vkGetAccelerationStructureDeviceAddressKHR)
static struct {
    bool usable;
#define PIP__DECLARE(name) PFN_##name name;
    PIP__RAY_FUNCTIONS(PIP__DECLARE)
#undef PIP__DECLARE
    struct block { pip__buffer buffer; pip__pool pool; };
    std::vector<block> blocks;              // where the shapes are kept
} pip__rays;

static const char* const pip__ray_extensions[] = { VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, VK_KHR_RAY_QUERY_EXTENSION_NAME, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME };

static bool pip__find_rays() {
    uint32_t count = 0;
    vkEnumerateDeviceExtensionProperties(pip__vk.physical, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> there(count);
    vkEnumerateDeviceExtensionProperties(pip__vk.physical, nullptr, &count, there.data());
    for (const char* wanted : pip__ray_extensions)
        if (std::none_of(there.begin(), there.end(), [&](auto& e) { return !strcmp(e.extensionName, wanted); })) return false;
    VkPhysicalDeviceRayQueryFeaturesKHR query{ .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR };
    VkPhysicalDeviceAccelerationStructureFeaturesKHR shapes{ .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, .pNext = &query };
    VkPhysicalDeviceFeatures2 all{ .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &shapes };
    vkGetPhysicalDeviceFeatures2(pip__vk.physical, &all);
    return query.rayQuery && shapes.accelerationStructure;
}

static bool pip__gpu_has_rays() { return pip__rays.usable; }

static uint64_t pip__whole_256(uint64_t bytes) { return (bytes + 255) & ~255ull; }      // what Vulkan wants shapes to start at, and enough for scratch memory

static VkAccelerationStructureBuildSizesInfoKHR pip__ray_sizes(const VkAccelerationStructureBuildGeometryInfoKHR& build, uint32_t count) {
    VkAccelerationStructureBuildSizesInfoKHR sizes{ .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
    pip__rays.vkGetAccelerationStructureBuildSizesKHR(pip__vk.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build, &count, &sizes);
    return sizes;
}
static VkAccelerationStructureKHR pip__create_ray_structure(const pip__buffer& buffer, uint64_t offset, uint64_t bytes, VkAccelerationStructureTypeKHR type) {
    VkAccelerationStructureCreateInfoKHR info{ .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR, .buffer = (VkBuffer)buffer.handle, .offset = offset, .size = bytes, .type = type };
    VkAccelerationStructureKHR result;
    PIP__VK(pip__rays.vkCreateAccelerationStructureKHR(pip__vk.device, &info, nullptr, &result));
    return result;
}

static void pip__ray_barrier() {        // one build after another, then shaders
    pip__memory_barrier(pip__frame().cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR,
                        VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                        VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR);
}

static void pip__gpu_build_ray_shapes(std::vector<pip__ray_build>& builds, pip__buffer& scratch) {
    if (builds.empty()) return;
    const size_t n = builds.size();
    std::vector<VkAccelerationStructureGeometryKHR> shapes(n);
    std::vector<VkAccelerationStructureBuildGeometryInfoKHR> infos(n);
    std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges(n);
    std::vector<const VkAccelerationStructureBuildRangeInfoKHR*> range_pointers(n);
    std::vector<uint64_t> scratch_at(n);
    uint64_t scratch_bytes = 0;
    for (size_t i = 0; i < n; i++) {
        const pip__ray_build& b = builds[i];
        shapes[i] = { .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR, .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR };
        shapes[i].geometry.triangles = { .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR, .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
            .vertexData = { .deviceAddress = b.vertices }, .vertexStride = b.vertex_bytes, .maxVertex = b.last_vertex, .indexType = VK_INDEX_TYPE_UINT32, .indexData = { .deviceAddress = b.indices } };
        infos[i] = { .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR, .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
                     .flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR, .geometryCount = 1, .pGeometries = &shapes[i] };
        ranges[i] = { .primitiveCount = b.triangles };
        range_pointers[i] = &ranges[i];
        auto sizes = pip__ray_sizes(infos[i], b.triangles);
        scratch_at[i] = scratch_bytes;
        scratch_bytes += pip__whole_256(sizes.buildScratchSize);

        // shortcut: packing a shape after it is built would halve its memory; do that when many big levels are loaded
        uint64_t bytes = pip__whole_256(sizes.accelerationStructureSize), offset = 0;
        size_t which = 0;
        for (; which < pip__rays.blocks.size(); which++) {
            auto& block = pip__rays.blocks[which];
            offset = block.pool.place(bytes);
            if (offset + bytes <= block.buffer.capacity) break;
            block.pool.free({ offset, bytes });
        }
        if (which == pip__rays.blocks.size()) {
            pip__rays.blocks.push_back({ .buffer = pip__gpu_create_buffer(std::max<uint64_t>(bytes, 16 << 20), PIP__GPU_ONLY) });
            offset = pip__rays.blocks[which].pool.place(bytes);
        }
        auto structure = pip__create_ray_structure(pip__rays.blocks[which].buffer, offset, bytes, VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR);
        infos[i].dstAccelerationStructure = structure;
        VkAccelerationStructureDeviceAddressInfoKHR address{ .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR, .accelerationStructure = structure };
        *b.result = { .handle = (uint64_t)structure, .address = pip__rays.vkGetAccelerationStructureDeviceAddressKHR(pip__vk.device, &address), .offset = offset, .bytes = bytes, .block = (uint32_t)which };
    }
    pip__gpu_reserve(scratch, scratch_bytes + 256, PIP__GPU_ONLY);
    for (size_t i = 0; i < n; i++) infos[i].scratchData.deviceAddress = pip__whole_256(scratch.address) + scratch_at[i];
    pip__rays.vkCmdBuildAccelerationStructuresKHR(pip__frame().cmd, (uint32_t)n, infos.data(), range_pointers.data());
    pip__ray_barrier();
}

static void pip__gpu_free_ray_shape(const pip__ray_shape& shape) {
    if (!shape.handle) return;
    pip__rays.vkDestroyAccelerationStructureKHR(pip__vk.device, (VkAccelerationStructureKHR)shape.handle, nullptr);
    pip__rays.blocks[shape.block].pool.free({ shape.offset, shape.bytes });
}

static uint64_t pip__gpu_build_ray_world(pip__ray_world& world, const std::vector<pip__ray_place>& places) {
    static_assert(sizeof(pip__ray_place) == sizeof(VkAccelerationStructureInstanceKHR));
    pip__gpu_reserve(world.places, std::max<uint64_t>(places.size(), 1) * sizeof(pip__ray_place), PIP__CPU_WRITES);
    memcpy(world.places.mapped, places.data(), places.size() * sizeof(pip__ray_place));
    VkAccelerationStructureGeometryKHR all{ .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR, .geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR };
    all.geometry.instances = { .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR, .data = { .deviceAddress = world.places.address } };
    VkAccelerationStructureBuildGeometryInfoKHR info{ .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR, .type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
        .flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR, .geometryCount = 1, .pGeometries = &all };
    auto sizes = pip__ray_sizes(info, (uint32_t)places.size());
    if (world.handle) pip__rays.vkDestroyAccelerationStructureKHR(pip__vk.device, (VkAccelerationStructureKHR)world.handle, nullptr);      // of two frames ago
    pip__gpu_reserve(world.structure, sizes.accelerationStructureSize, PIP__GPU_ONLY);
    pip__gpu_reserve(world.scratch, sizes.buildScratchSize + 256, PIP__GPU_ONLY);
    auto structure = pip__create_ray_structure(world.structure, 0, sizes.accelerationStructureSize, VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR);
    world.handle = (uint64_t)structure;
    info.dstAccelerationStructure = structure;
    info.scratchData.deviceAddress = pip__whole_256(world.scratch.address);
    VkAccelerationStructureBuildRangeInfoKHR range{ .primitiveCount = (uint32_t)places.size() }, *ranges = &range;
    pip__rays.vkCmdBuildAccelerationStructuresKHR(pip__frame().cmd, 1, &info, &ranges);
    pip__ray_barrier();
    VkAccelerationStructureDeviceAddressInfoKHR address{ .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR, .accelerationStructure = structure };
    return pip__rays.vkGetAccelerationStructureDeviceAddressKHR(pip__vk.device, &address);
}

static void pip__gpu_free_ray_world(pip__ray_world& world) {
    if (world.handle) pip__rays.vkDestroyAccelerationStructureKHR(pip__vk.device, (VkAccelerationStructureKHR)world.handle, nullptr);
    for (auto* buffer : { &world.places, &world.structure, &world.scratch }) pip__gpu_destroy_buffer(*buffer);
    world = {};
}
