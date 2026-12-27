// piplup - the Vulkan 1.3 backend. No API of its own: see backend.hpp.
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_VULKAN_IMPL)
#define PIP_VULKAN_IMPL

#if defined(_WIN32) && !defined(VK_USE_PLATFORM_WIN32_KHR)
#define VK_USE_PLATFORM_WIN32_KHR
#endif
#include <vulkan/vulkan.h>
#ifdef _MSC_VER
#pragma comment(lib, "vulkan-1.lib")
#endif

#define PIP__MAX_STAGES 64      // timed per frame, all windows together; more than that go untimed
#define PIP__SAMPLES VK_SAMPLE_COUNT_4_BIT
#define PIP__LINEAR_FORMAT VK_FORMAT_R16G16B16A16_SFLOAT     // light that is not tone mapped yet
#define PIP__DEPTH_FORMAT VK_FORMAT_D32_SFLOAT
#define PIP__VK(call) do { VkResult r_ = (call); if (r_ < 0) pip__fatal(#call, r_); } while (0)

struct pip__image { VkImage handle; VkDeviceMemory memory; VkImageView view; int width, height; };

// One window's side of the GPU.
struct pip__surface {
    VkSurfaceKHR   handle;
    VkSwapchainKHR swapchain;
    bool           vsync, stale;
    int            width, height;
    std::vector<VkImage>     images;
    std::vector<VkImageView> views;
    std::vector<VkSemaphore> presentable;   // per image: present may still hold one when its frame is reused
    VkSemaphore    acquired[PIP__FRAMES];
    uint32_t       color_texture, depth_texture;    // the scene, multisampled; 0 until the first frame
    uint32_t       bloom_textures[PIP__BLOOM_LEVELS];   // 0 = not made
    pip__image     mirror_color, mirror_depth;      // multisampled, resolved into textures[mirror_texture]
    uint32_t       mirror_texture;          // 0 until something mirrors the scene
    int            mirror_width, mirror_height;
    uint32_t       image;
    bool           active, drawn;           // this frame: does it take part, has anything been drawn
    // Offscreen: no swapchain; its only image belongs to this texture, and views[0] is the first level of that.
    uint32_t       picture;                 // 0 = an ordinary window
    bool           readable;                // finished: shaders can read it, until something more is drawn
};

// What every in-flight frame owns. Safe to touch again once its fence has signalled.
struct pip__frame_slot {
    VkCommandBuffer cmd;
    VkFence         done;
    VkQueryPool     timestamps;
    std::vector<std::function<void()>> when_done;
    bool            submitted;
    float           milliseconds;
    struct stage { uint32_t window; pip__stage_id id; float milliseconds; };
    std::vector<stage> finished_stages;
    std::vector<stage> stages;              // in the order recorded; timestamp i + 1 is the end of stages[i]
};

struct pip__upload_batch {
    VkCommandBuffer cmd;
    std::vector<pip__buffer> garbage;       // to destroy when it is done
    std::vector<pip__buffer> pieces;        // the memory that data waits in; used again
    uint64_t buffer;                        // the piece of memory being filled
    uint8_t* mapped;
    uint64_t used, size, total;
};

static struct {
    VkInstance instance;
    VkPhysicalDevice physical;
    VkPhysicalDeviceMemoryProperties memory;
    float timestamp_ms, anisotropy;
    VkSurfaceFormatKHR format;
    VkDevice device;
    uint32_t queue_family;
    VkQueue queue;
    VkCommandPool pool;
    VkPipelineLayout layout;                // one for every shader: the texture table and an address
    VkDescriptorSet texture_table;
    std::vector<pip__image> textures;       // index = texture id
    std::vector<uint32_t> unused_textures;  // ids that are free again
    VkSampler samplers[4];                  // pixelated + 2 * clamp
    std::vector<pip__surface> surfaces;     // index = window id
    pip__upload_batch uploads;
    std::vector<pip__buffer> spare_pieces;
    pip__frame_slot slots[PIP__FRAMES];
    bool can_compress;                      // BC7 textures
    uint64_t frame_number;
    bool recording;
    std::vector<std::pair<uint32_t, std::vector<uint8_t>*>> captures;
} pip__vk;

static pip__frame_slot& pip__frame() { return pip__vk.slots[pip__vk.frame_number % PIP__FRAMES]; }

static bool     pip__gpu_ready()        { return pip__vk.device != nullptr; }
static bool     pip__gpu_recording()    { return pip__vk.recording; }
static uint32_t pip__gpu_slot()         { return pip__vk.frame_number % PIP__FRAMES; }
static uint64_t pip__gpu_frame_number() { return pip__vk.frame_number; }
static float    pip__gpu_milliseconds() { return pip__frame().milliseconds; }
static void     pip__gpu_wait_idle()    { if (pip__vk.device) vkDeviceWaitIdle(pip__vk.device); }
static bool     pip__gpu_window_active(uint32_t id) { return id < pip__vk.surfaces.size() && pip__vk.surfaces[id].active; }
static void     pip__gpu_window_size(uint32_t id, int* width, int* height) {
    if (id >= pip__vk.surfaces.size()) return;
    *width = pip__vk.surfaces[id].width;
    *height = pip__vk.surfaces[id].height;
}

static void pip__memory_barrier(VkCommandBuffer cmd, VkPipelineStageFlags2 before, VkAccessFlags2 wrote, VkPipelineStageFlags2 after, VkAccessFlags2 access);
#include "vulkan_rays.hpp"

// ---- memory ----
static uint32_t pip__memory_type(uint32_t allowed, VkMemoryPropertyFlags flags) {
    for (uint32_t i = 0; i < pip__vk.memory.memoryTypeCount; i++)
        if ((allowed >> i & 1) && (pip__vk.memory.memoryTypes[i].propertyFlags & flags) == flags) return i;
    return UINT32_MAX;
}

// Tries each memory kind in turn, so a full or missing one falls back to the next.
static VkDeviceMemory pip__allocate(const VkMemoryRequirements& need, std::initializer_list<VkMemoryPropertyFlags> kinds, bool address) {
    VkMemoryAllocateFlagsInfo flags{ .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,
                                     .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT };
    VkResult result = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    for (VkMemoryPropertyFlags kind : kinds) {
        VkMemoryAllocateInfo info{ .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = address ? &flags : nullptr,
                                   .allocationSize = need.size, .memoryTypeIndex = pip__memory_type(need.memoryTypeBits, kind) };
        VkDeviceMemory memory;
        if (info.memoryTypeIndex == UINT32_MAX) continue;
        result = vkAllocateMemory(pip__vk.device, &info, nullptr, &memory);
        if (result == VK_SUCCESS) return memory;
    }
    pip_log("piplup: could not allocate %.1f MB", need.size / 1048576.0);
    pip__fatal("out of memory", result);
}

static pip__buffer pip__gpu_create_buffer(uint64_t capacity, pip__memory memory) {
    VkBufferCreateInfo info{ .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = capacity,
        .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                 VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT };
    if (pip__rays.usable) info.usage |= VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR;
    VkBuffer handle;
    PIP__VK(vkCreateBuffer(pip__vk.device, &info, nullptr, &handle));
    VkMemoryRequirements need;
    vkGetBufferMemoryRequirements(pip__vk.device, handle, &need);
    const VkMemoryPropertyFlags GPU = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    const VkMemoryPropertyFlags CPU = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    // The CPU writes straight into GPU memory where it can, but reading that back would be slow.
    VkDeviceMemory allocation = memory == PIP__GPU_ONLY   ? pip__allocate(need, { GPU }, true)
                              : memory == PIP__CPU_WRITES ? pip__allocate(need, { CPU | GPU, CPU }, true)
                              : pip__allocate(need, { CPU | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, CPU }, true);
    PIP__VK(vkBindBufferMemory(pip__vk.device, handle, allocation, 0));
    pip__buffer b{ .handle = (uint64_t)handle, .memory = (uint64_t)allocation, .capacity = capacity };
    if (memory != PIP__GPU_ONLY) PIP__VK(vkMapMemory(pip__vk.device, allocation, 0, VK_WHOLE_SIZE, 0, &b.mapped));
    VkBufferDeviceAddressInfo address{ .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = handle };
    b.address = vkGetBufferDeviceAddress(pip__vk.device, &address);
    return b;
}

static void pip__gpu_destroy_buffer(pip__buffer& b) {
    vkDestroyBuffer(pip__vk.device, (VkBuffer)b.handle, nullptr);
    vkFreeMemory(pip__vk.device, (VkDeviceMemory)b.memory, nullptr);
    b = {};
}

static void pip__gpu_reserve(pip__buffer& b, uint64_t capacity, pip__memory memory) {
    if (b.capacity >= capacity) return;
    pip__gpu_destroy_buffer(b);
    b = pip__gpu_create_buffer(capacity + capacity / 2, memory);
}

static VkImageView pip__create_view(VkImage image, VkFormat format, VkImageAspectFlags aspect, uint32_t levels = VK_REMAINING_MIP_LEVELS) {
    VkImageViewCreateInfo info{ .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image, .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                .format = format, .subresourceRange = { aspect, 0, levels, 0, 1 } };
    VkImageView view;
    PIP__VK(vkCreateImageView(pip__vk.device, &info, nullptr, &view));
    return view;
}

static pip__image pip__create_image(VkFormat format, int width, int height, uint32_t mips, VkSampleCountFlagBits samples,
                                    VkImageUsageFlags usage, VkImageAspectFlags aspect) {
    pip__image image{ .width = width, .height = height };
    VkImageCreateInfo info{ .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format,
                            .extent = { (uint32_t)width, (uint32_t)height, 1 }, .mipLevels = mips, .arrayLayers = 1,
                            .samples = samples, .usage = usage };
    PIP__VK(vkCreateImage(pip__vk.device, &info, nullptr, &image.handle));
    VkMemoryRequirements need;
    vkGetImageMemoryRequirements(pip__vk.device, image.handle, &need);
    image.memory = pip__allocate(need, { VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0 }, false);
    PIP__VK(vkBindImageMemory(pip__vk.device, image.handle, image.memory, 0));
    image.view = pip__create_view(image.handle, format, aspect);
    return image;
}

static void pip__destroy_image(pip__image& image) {
    vkDestroyImageView(pip__vk.device, image.view, nullptr);
    vkDestroyImage(pip__vk.device, image.handle, nullptr);
    vkFreeMemory(pip__vk.device, image.memory, nullptr);
    image = {};
}

// ---- synchronisation ----
static void pip__image_barrier(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect, VkImageLayout from, VkImageLayout to,
                               VkPipelineStageFlags2 before, VkAccessFlags2 wrote, VkPipelineStageFlags2 after, VkAccessFlags2 access,
                               uint32_t mip = 0, uint32_t mip_count = 1) {
    VkImageMemoryBarrier2 barrier{ .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = before, .srcAccessMask = wrote, .dstStageMask = after, .dstAccessMask = access,
        .oldLayout = from, .newLayout = to, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image, .subresourceRange = { aspect, mip, mip_count, 0, 1 } };
    VkDependencyInfo info{ .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &barrier };
    vkCmdPipelineBarrier2(cmd, &info);
}

static void pip__memory_barrier(VkCommandBuffer cmd, VkPipelineStageFlags2 before, VkAccessFlags2 wrote,
                                VkPipelineStageFlags2 after, VkAccessFlags2 access) {
    VkMemoryBarrier2 barrier{ .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = before, .srcAccessMask = wrote,
                              .dstStageMask = after, .dstAccessMask = access };
    VkDependencyInfo info{ .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &barrier };
    vkCmdPipelineBarrier2(cmd, &info);
}

static void pip__gpu_sync(uint32_t written_by, uint32_t used_by) {
    VkPipelineStageFlags2 before = 0, after = 0;
    if (written_by & PIP__USE_COPY)    before |= VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    if (written_by & PIP__USE_COMPUTE) before |= VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    if (used_by & PIP__USE_COPY)       after |= VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    if (used_by & PIP__USE_COMPUTE)    after |= VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    if (used_by & PIP__USE_INDIRECT)   after |= VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT;
    if (used_by & PIP__USE_VERTEX)     after |= VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT;
    if (used_by & PIP__USE_FRAGMENT)   after |= VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    if (used_by & PIP__USE_CPU)        after |= VK_PIPELINE_STAGE_2_HOST_BIT;
    pip__memory_barrier(pip__frame().cmd, before, VK_ACCESS_2_MEMORY_WRITE_BIT, after, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
}

// ---- uploads ----
static VkCommandBuffer pip__create_cmd() {
    VkCommandBufferAllocateInfo info{ .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pip__vk.pool,
                                      .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    VkCommandBuffer cmd;
    PIP__VK(vkAllocateCommandBuffers(pip__vk.device, &info, &cmd));
    return cmd;
}
static void pip__begin_cmd(VkCommandBuffer cmd) {
    VkCommandBufferBeginInfo info{ .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                   .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    PIP__VK(vkBeginCommandBuffer(cmd, &info));
}

#define PIP__UPLOAD_PIECE (16ull << 20)

// Uploads collect in a command buffer of their own, which goes to the GPU right before the frame's. So they are done when
// the frame draws, and the CPU never waits for them.
static VkCommandBuffer pip__upload_cmd() {
    if (!pip__vk.uploads.cmd) pip__begin_cmd(pip__vk.uploads.cmd = pip__create_cmd());
    return pip__vk.uploads.cmd;
}
static void pip__free_uploads(pip__upload_batch& batch) {       // once the GPU is done with it
    for (auto& buffer : batch.garbage) pip__gpu_destroy_buffer(buffer);
    for (auto& piece : batch.pieces) {
        if (piece.capacity == PIP__UPLOAD_PIECE && pip__vk.spare_pieces.size() < 4) pip__vk.spare_pieces.push_back(piece);
        else pip__gpu_destroy_buffer(piece);
    }
    vkFreeCommandBuffers(pip__vk.device, pip__vk.pool, 1, &batch.cmd);
    batch = {};
}
// Sends them now, and waits.
static void pip__finish_uploads() {
    pip__upload_batch& batch = pip__vk.uploads;
    if (!batch.cmd) return;
    PIP__VK(vkEndCommandBuffer(batch.cmd));
    VkSubmitInfo submit{ .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &batch.cmd };
    PIP__VK(vkQueueSubmit(pip__vk.queue, 1, &submit, nullptr));
    PIP__VK(vkQueueWaitIdle(pip__vk.queue));
    pip__free_uploads(batch);
}
static void pip__gpu_when_done(std::function<void()> task) {
    if (!pip__vk.recording) pip__finish_uploads();      // between frames the task runs before these would be sent
    pip__frame().when_done.push_back(std::move(task));
}

// Copies data to where the GPU can fetch it from. Call pip__upload_cmd after this, not before.
struct pip__staged { VkBuffer buffer; uint64_t offset; };
static pip__staged pip__stage_data(const void* data, uint64_t bytes) {
    const uint64_t MOST = 256 << 20;
    pip__upload_batch& batch = pip__vk.uploads;
    if (batch.total > MOST) pip__finish_uploads();      // a whole level at once: keep the memory within bounds
    if (!batch.mapped || batch.used + bytes > batch.size) {
        pip__buffer piece;
        if (bytes <= PIP__UPLOAD_PIECE && !pip__vk.spare_pieces.empty()) { piece = pip__vk.spare_pieces.back(); pip__vk.spare_pieces.pop_back(); }
        else piece = pip__gpu_create_buffer(std::max<uint64_t>(PIP__UPLOAD_PIECE, bytes), PIP__CPU_WRITES);
        batch.pieces.push_back(piece);
        batch.buffer = piece.handle;
        batch.mapped = (uint8_t*)piece.mapped;
        batch.size = piece.capacity;
        batch.used = 0;
        batch.total += piece.capacity;
        pip__upload_cmd();
    }
    pip__staged staged{ (VkBuffer)batch.buffer, batch.used };
    memcpy(batch.mapped + batch.used, data, (size_t)bytes);
    batch.used = (batch.used + bytes + 15) & ~15ull;    // 16: what a compressed block needs
    return staged;
}

static void pip__gpu_write(pip__buffer& b, uint64_t offset, const void* data, uint64_t bytes) {
    if (!bytes) return;
    pip__staged staged = pip__stage_data(data, bytes);
    VkCommandBuffer cmd = pip__upload_cmd();
    const auto COPY = VK_PIPELINE_STAGE_2_COPY_BIT, ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    const auto READ_WRITE = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    if (offset + bytes > b.capacity) {
        pip__buffer bigger = pip__gpu_create_buffer(std::max(b.capacity * 2, offset + bytes), PIP__GPU_ONLY);
        bigger.size = b.size;
        if (b.size) {
            VkBufferCopy all{ 0, 0, b.size };
            vkCmdCopyBuffer(cmd, (VkBuffer)b.handle, (VkBuffer)bigger.handle, 1, &all);
            pip__memory_barrier(cmd, COPY, VK_ACCESS_2_TRANSFER_WRITE_BIT, ALL, READ_WRITE);
        }
        // Commands recorded earlier in this frame still read the old one, and uploads can be sent before those.
        if (b.handle && pip__vk.recording) pip__gpu_when_done([old = b]() mutable { pip__gpu_destroy_buffer(old); });
        else if (b.handle) pip__vk.uploads.garbage.push_back(b);
        b = bigger;
    }
    VkBufferCopy copy{ staged.offset, offset, bytes };
    vkCmdCopyBuffer(cmd, staged.buffer, (VkBuffer)b.handle, 1, &copy);
    pip__memory_barrier(cmd, COPY, VK_ACCESS_2_TRANSFER_WRITE_BIT, ALL, READ_WRITE);
    b.size = std::max(b.size, offset + bytes);
}

// ---- textures ----
static void pip__copy_to_image(VkCommandBuffer cmd, const pip__staged& pixels, VkImage image, int width, int top, int rows) {
    VkBufferImageCopy copy{ .bufferOffset = pixels.offset, .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageOffset = { 0, top, 0 },
                            .imageExtent = { (uint32_t)width, (uint32_t)rows, 1 } };
    vkCmdCopyBufferToImage(cmd, pixels.buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
}

static VkSampler pip__sampler(bool pixelated, bool clamp) {
    VkSampler& sampler = pip__vk.samplers[pixelated + 2 * clamp];
    if (!sampler) {
        VkSamplerAddressMode edge = clamp ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
        VkSamplerCreateInfo info{ .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .magFilter = pixelated ? VK_FILTER_NEAREST : VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
            .mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR, .addressModeU = edge, .addressModeV = edge, .addressModeW = edge,
            .anisotropyEnable = pip__vk.anisotropy > 1 && !pixelated, .maxAnisotropy = pip__vk.anisotropy, .maxLod = VK_LOD_CLAMP_NONE };
        PIP__VK(vkCreateSampler(pip__vk.device, &info, nullptr, &sampler));
    }
    return sampler;
}

// A place in the table, or UINT32_MAX when it is full.
static uint32_t pip__take_texture_id() {
    if (!pip__vk.unused_textures.empty()) {
        uint32_t id = pip__vk.unused_textures.back();
        pip__vk.unused_textures.pop_back();
        return id;
    }
    if (pip__vk.textures.size() == PIP__MAX_TEXTURES) { pip__error("more than %d textures at once: free some with pip_free_texture or pip_free_model", PIP__MAX_TEXTURES); return UINT32_MAX; }
    pip__vk.textures.emplace_back();
    return (uint32_t)pip__vk.textures.size() - 1;
}

// Frees a texture the GPU is no longer using. 0 is ignored, and what is left behind.
static void pip__drop_texture(uint32_t& id) {
    if (!id) return;
    pip__destroy_image(pip__vk.textures[id]);
    pip__vk.unused_textures.push_back(id);
    id = 0;
}
static void pip__gpu_free_texture(uint32_t id) { pip__gpu_when_done([id]() mutable { pip__drop_texture(id); }); }

// Fills a place in the table. The GPU must not be using what was there.
static void pip__put_in_table(uint32_t id, VkSampler sampler, const pip__image& image, VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
    VkDescriptorImageInfo entry{ sampler, image.view, layout };
    VkWriteDescriptorSet write{ .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = pip__vk.texture_table, .dstArrayElement = id,
                                .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &entry };
    vkUpdateDescriptorSets(pip__vk.device, 1, &write, 0, nullptr);
    pip__vk.textures[id] = image;
}

// Fills all levels from the first: each is the one before at half size. They must be ready to be copied to, and end up readable.
static void pip__make_mips(VkCommandBuffer cmd, VkImage image, int width, int height, uint32_t mips) {
    const auto COPY = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    const auto WRITE = VK_ACCESS_2_TRANSFER_WRITE_BIT, READ = VK_ACCESS_2_TRANSFER_READ_BIT;
    for (uint32_t mip = 0; mip < mips; mip++) {
        bool last = mip + 1 == mips;
        if (!last) {
            pip__image_barrier(cmd, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, COPY, WRITE, COPY, READ, mip);
            VkImageBlit blit{ .srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1 }, .dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, mip + 1, 0, 1 } };
            blit.srcOffsets[1] = { std::max(width >> mip, 1), std::max(height >> mip, 1), 1 };
            blit.dstOffsets[1] = { std::max(width >> (mip + 1), 1), std::max(height >> (mip + 1), 1), 1 };
            vkCmdBlitImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           1, &blit, VK_FILTER_LINEAR);
        }
        pip__image_barrier(cmd, image, VK_IMAGE_ASPECT_COLOR_BIT,
                           last ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COPY, last ? WRITE : READ,
                           VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, mip);
    }
}

static uint32_t pip__gpu_create_texture(const void* pixels, int width, int height, pip__texture_format f) {
    uint32_t id = pip__take_texture_id();
    if (id == UINT32_MAX) return 0;
    uint32_t mips = 1;
    if (f.mipmaps) while (std::max(width, height) >> mips) mips++;
    VkFormat format = f.one_channel ? VK_FORMAT_R8_UNORM : f.srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    pip__image image = pip__create_image(format, width, height, mips, VK_SAMPLE_COUNT_1_BIT,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT);

    pip__staged staging = pip__stage_data(pixels, (uint64_t)width * height * (f.one_channel ? 1 : 4));
    VkCommandBuffer cmd = pip__upload_cmd();
    pip__image_barrier(cmd, image.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       VK_PIPELINE_STAGE_2_NONE, 0, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, 0, mips);
    pip__copy_to_image(cmd, staging, image.handle, width, 0, height);
    pip__make_mips(cmd, image.handle, width, height, mips);

    pip__put_in_table(id, pip__sampler(f.pixelated, f.clamp), image);
    return id;
}

static bool pip__gpu_can_compress() { return pip__vk.can_compress; }
static uint32_t pip__gpu_create_bc7_texture(const void* blocks, int width, int height, int levels, pip__texture_format f) {
    uint32_t id = pip__take_texture_id();
    if (id == UINT32_MAX) return 0;
    pip__image image = pip__create_image(f.srgb ? VK_FORMAT_BC7_SRGB_BLOCK : VK_FORMAT_BC7_UNORM_BLOCK, width, height, levels, VK_SAMPLE_COUNT_1_BIT,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    std::vector<VkBufferImageCopy> copies;
    uint64_t bytes = 0;
    for (int level = 0; level < levels; level++) {
        uint32_t w = std::max(width >> level, 1), h = std::max(height >> level, 1);
        copies.push_back({ .bufferOffset = bytes, .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, (uint32_t)level, 0, 1 }, .imageExtent = { w, h, 1 } });
        bytes += (uint64_t)((w + 3) / 4) * ((h + 3) / 4) * 16;
    }
    pip__staged staging = pip__stage_data(blocks, bytes);
    for (auto& copy : copies) copy.bufferOffset += staging.offset;
    VkCommandBuffer cmd = pip__upload_cmd();
    pip__image_barrier(cmd, image.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       VK_PIPELINE_STAGE_2_NONE, 0, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, 0, levels);
    vkCmdCopyBufferToImage(cmd, staging.buffer, image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, levels, copies.data());
    pip__image_barrier(cmd, image.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, 0, levels);
    pip__put_in_table(id, pip__sampler(f.pixelated, f.clamp), image);
    return id;
}

static uint32_t pip__gpu_create_depth_texture(int size) {
    uint32_t id = pip__take_texture_id();
    if (id == UINT32_MAX) return 0;
    pip__image image = pip__create_image(PIP__DEPTH_FORMAT, size, size, 1, VK_SAMPLE_COUNT_1_BIT,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
    VkSamplerCreateInfo info{ .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE };
    VkSampler sampler;      // nearest: averaging depths means nothing, the shader averages the comparisons
    PIP__VK(vkCreateSampler(pip__vk.device, &info, nullptr, &sampler));
    pip__put_in_table(id, sampler, image);
    return id;
}

static uint32_t pip__gpu_create_light_texture(int width, int height, int channels) {
    uint32_t id = pip__take_texture_id();
    if (id == UINT32_MAX) return 0;
    pip__image image = pip__create_image(channels == 4 ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R16G16_SFLOAT, width, height, 1, VK_SAMPLE_COUNT_1_BIT,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    pip__image_barrier(pip__upload_cmd(), image.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_NONE, 0, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    pip__put_in_table(id, pip__sampler(false, true), image);
    return id;
}
static void pip__gpu_copy_to_texture(const pip__buffer& from, uint32_t texture, uint32_t texel_bytes, uint32_t top, uint32_t rows) {
    const pip__image& image = pip__vk.textures[texture];
    VkCommandBuffer cmd = pip__frame().cmd;
    const auto READERS = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    pip__image_barrier(cmd, image.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       READERS, 0, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkBufferImageCopy copy{ .bufferOffset = (uint64_t)top * image.width * texel_bytes, .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
                            .imageOffset = { 0, (int)top, 0 }, .imageExtent = { (uint32_t)image.width, rows, 1 } };
    vkCmdCopyBufferToImage(cmd, (VkBuffer)from.handle, image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    pip__image_barrier(cmd, image.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, READERS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

static void pip__destroy_mirror(pip__surface& s) {
    if (!s.mirror_texture) return;
    pip__destroy_image(s.mirror_color);
    pip__destroy_image(s.mirror_depth);
    pip__drop_texture(s.mirror_texture);
}

static int pip__gpu_bloom_textures(uint32_t window, uint32_t ids[PIP__BLOOM_LEVELS]) {
    pip__surface& s = pip__vk.surfaces[window];
    int count = 0, width = s.width / 2, height = s.height / 2;
    for (; count < PIP__BLOOM_LEVELS && std::min(width, height) >= 4; count++, width /= 2, height /= 2) {
        uint32_t& id = s.bloom_textures[count];
        if (!id) {
            uint32_t taken = pip__take_texture_id();
            if (taken == UINT32_MAX) break;
            id = taken;
            pip__put_in_table(id, pip__sampler(false, true), pip__create_image(PIP__LINEAR_FORMAT, width, height, 1, VK_SAMPLE_COUNT_1_BIT,
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT));
        }
        ids[count] = id;
    }
    return count;
}

static uint32_t pip__gpu_reflection_texture(uint32_t window) {
    pip__surface& s = pip__vk.surfaces[window];
    int width = std::max(s.width / 2, 1), height = std::max(s.height / 2, 1);
    if (s.mirror_texture && s.mirror_width == width && s.mirror_height == height) return s.mirror_texture;
    if (s.mirror_texture) {
        PIP__VK(vkDeviceWaitIdle(pip__vk.device));
        pip__destroy_mirror(s);
    }
    uint32_t id = pip__take_texture_id();
    if (id == UINT32_MAX) return 0;
    s.mirror_color = pip__create_image(PIP__LINEAR_FORMAT, width, height, 1, PIP__SAMPLES, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    s.mirror_depth = pip__create_image(PIP__DEPTH_FORMAT, width, height, 1, PIP__SAMPLES, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
    pip__put_in_table(id, pip__sampler(false, true), pip__create_image(PIP__LINEAR_FORMAT, width, height, 1, VK_SAMPLE_COUNT_1_BIT,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT));
    s.mirror_width = width;
    s.mirror_height = height;
    return s.mirror_texture = id;
}

static void pip__gpu_update_texture_rows(uint32_t id, const void* pixels, int width, int top, int rows) {
    pip__staged staging = pip__stage_data((const uint8_t*)pixels + (size_t)top * width, (uint64_t)width * rows);
    VkImage image = pip__vk.textures[id].handle;
    VkCommandBuffer cmd = pip__upload_cmd();
    const auto FRAGMENT = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, COPY = VK_PIPELINE_STAGE_2_COPY_BIT;
    pip__image_barrier(cmd, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       FRAGMENT, 0, COPY, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    pip__copy_to_image(cmd, staging, image, width, top, rows);
    pip__image_barrier(cmd, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       COPY, VK_ACCESS_2_TRANSFER_WRITE_BIT, FRAGMENT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

// ---- pipelines ----
static VkPipelineShaderStageCreateInfo pip__stage(VkShaderStageFlagBits stage, const uint32_t* spirv, size_t bytes) {
    VkShaderModuleCreateInfo info{ .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes, .pCode = spirv };
    VkShaderModule module;
    PIP__VK(vkCreateShaderModule(pip__vk.device, &info, nullptr, &module));
    return { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = stage, .module = module, .pName = "main" };
}

static pip__pipeline pip__gpu_compute_pipeline(const uint32_t* spirv, size_t bytes) {
    VkComputePipelineCreateInfo info{ .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = pip__stage(VK_SHADER_STAGE_COMPUTE_BIT, spirv, bytes), .layout = pip__vk.layout };
    VkPipeline pipeline;
    PIP__VK(vkCreateComputePipelines(pip__vk.device, nullptr, 1, &info, nullptr, &pipeline));
    vkDestroyShaderModule(pip__vk.device, info.stage.module, nullptr);
    return { (uint64_t)pipeline };
}

static pip__pipeline pip__gpu_graphics_pipeline(const uint32_t* vertex, size_t vertex_bytes, const uint32_t* fragment, size_t fragment_bytes, pip__pass pass, pip__look look, bool extras) {
    bool overlay = pass == PIP__PASS_OVERLAY, shadow = pass == PIP__PASS_SHADOW, flat = overlay || pass == PIP__PASS_TEXTURE;     // flat: no depth
    std::vector<VkPipelineShaderStageCreateInfo> stages = { pip__stage(VK_SHADER_STAGE_VERTEX_BIT, vertex, vertex_bytes) };
    if (fragment) stages.push_back(pip__stage(VK_SHADER_STAGE_FRAGMENT_BIT, fragment, fragment_bytes));
    const uint32_t values[] = { (uint32_t)look, extras };
    const VkSpecializationMapEntry entries[] = { { 0, 0, 4 }, { 1, 4, 4 } };
    VkSpecializationInfo constants{ 2, entries, sizeof values, values };
    if (fragment) stages.back().pSpecializationInfo = &constants;
    VkPipelineVertexInputStateCreateInfo input{ .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo assembly{ .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                                                     .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkPipelineViewportStateCreateInfo viewport{ .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
                                                .viewportCount = 1, .scissorCount = 1 };
    VkPipelineRasterizationStateCreateInfo raster{ .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
                                                   .lineWidth = 1 };   // which faces to draw is set per draw
    VkPipelineMultisampleStateCreateInfo samples{ .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                                                  .rasterizationSamples = flat || shadow ? VK_SAMPLE_COUNT_1_BIT : PIP__SAMPLES,
                                                  .alphaToCoverageEnable = look == PIP__LOOK_CUTOUT };
    // Reversed depth: 1 at the near plane, 0 at infinity. Float precision then stays good at any distance.
    VkPipelineDepthStencilStateCreateInfo depth{ .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
                                                 .depthTestEnable = !flat, .depthWriteEnable = !flat && look != PIP__LOOK_SEE_THROUGH, .depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL };
    VkPipelineColorBlendAttachmentState target{ .blendEnable = overlay || look == PIP__LOOK_SEE_THROUGH, .srcColorBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, .colorWriteMask = 0xF };
    VkPipelineColorBlendStateCreateInfo blend{ .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                                               .attachmentCount = shadow ? 0u : 1u, .pAttachments = &target };
    VkDynamicState dynamic_states[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_FRONT_FACE };
    VkPipelineDynamicStateCreateInfo dynamic{ .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                              .dynamicStateCount = 4, .pDynamicStates = dynamic_states };
    VkFormat color_format = overlay ? pip__vk.format.format : PIP__LINEAR_FORMAT;
    VkPipelineRenderingCreateInfo rendering{ .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = shadow ? 0u : 1u,
        .pColorAttachmentFormats = &color_format, .depthAttachmentFormat = flat ? VK_FORMAT_UNDEFINED : PIP__DEPTH_FORMAT };
    VkGraphicsPipelineCreateInfo info{ .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &rendering,
        .stageCount = (uint32_t)stages.size(), .pStages = stages.data(), .pVertexInputState = &input, .pInputAssemblyState = &assembly,
        .pViewportState = &viewport, .pRasterizationState = &raster, .pMultisampleState = &samples,
        .pDepthStencilState = &depth, .pColorBlendState = &blend, .pDynamicState = &dynamic, .layout = pip__vk.layout };
    VkPipeline pipeline;
    PIP__VK(vkCreateGraphicsPipelines(pip__vk.device, nullptr, 1, &info, nullptr, &pipeline));
    for (auto& stage : stages) vkDestroyShaderModule(pip__vk.device, stage.module, nullptr);
    return { (uint64_t)pipeline };
}

static void pip__gpu_destroy_pipeline(pip__pipeline& pipeline) {
    vkDestroyPipeline(pip__vk.device, (VkPipeline)pipeline.handle, nullptr);
    pipeline = {};
}

// ---- start-up ----
static VKAPI_ATTR VkBool32 VKAPI_CALL pip__validation_message(VkDebugUtilsMessageSeverityFlagBitsEXT,
        VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
    pip__error("Vulkan validation: %s", data->pMessage);
    return VK_FALSE;
}

// The only part of the backend that knows about operating systems.
#if defined(_WIN32)
#define PIP__SURFACE_EXTENSION VK_KHR_WIN32_SURFACE_EXTENSION_NAME
static VkSurfaceKHR pip__create_surface(uint32_t id) {
    VkWin32SurfaceCreateInfoKHR info{ .sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR,
                                      .hinstance = GetModuleHandleW(nullptr), .hwnd = (HWND)pip__windows[id].native };
    VkSurfaceKHR surface;
    PIP__VK(vkCreateWin32SurfaceKHR(pip__vk.instance, &info, nullptr, &surface));
    return surface;
}
#endif

static void pip__create_instance(bool validate) {
#ifdef _DEBUG
    validate = true;
#endif
    if (const char* forced = pip__getenv("PIP_VALIDATE")) validate = strcmp(forced, "0") != 0;

    const char* layer = "VK_LAYER_KHRONOS_validation";
    if (validate) {
        uint32_t count = 0;
        PIP__VK(vkEnumerateInstanceLayerProperties(&count, nullptr));
        std::vector<VkLayerProperties> layers(count);
        PIP__VK(vkEnumerateInstanceLayerProperties(&count, layers.data()));
        validate = std::any_of(layers.begin(), layers.end(), [&](auto& l) { return !strcmp(l.layerName, layer); });
        if (!validate) pip_log("piplup: Vulkan validation layer not installed, running without it");
    }

    VkApplicationInfo app{ .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pEngineName = "piplup", .apiVersion = VK_API_VERSION_1_3 };
    const char* extensions[] = { VK_KHR_SURFACE_EXTENSION_NAME, PIP__SURFACE_EXTENSION, VK_EXT_DEBUG_UTILS_EXTENSION_NAME };
    VkInstanceCreateInfo info{ .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app,
                               .enabledLayerCount = validate ? 1u : 0u, .ppEnabledLayerNames = &layer,
                               .enabledExtensionCount = validate ? 3u : 2u, .ppEnabledExtensionNames = extensions };
    PIP__VK(vkCreateInstance(&info, nullptr, &pip__vk.instance));
    if (!validate) return;
    VkDebugUtilsMessengerCreateInfoEXT messenger{
        .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT, .pfnUserCallback = pip__validation_message };
    auto create = (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(pip__vk.instance, "vkCreateDebugUtilsMessengerEXT");
    VkDebugUtilsMessengerEXT handle;
    PIP__VK(create(pip__vk.instance, &messenger, nullptr, &handle));
}

static bool pip__contains_ignoring_case(std::string text, std::string part) {
    for (auto* s : { &text, &part }) for (char& c : *s) c = (char)tolower((unsigned char)c);
    return text.find(part) != std::string::npos;
}

static void pip__pick_gpu(VkSurfaceKHR surface) {
    uint32_t count = 0;
    PIP__VK(vkEnumeratePhysicalDevices(pip__vk.instance, &count, nullptr));
    std::vector<VkPhysicalDevice> gpus(count);
    PIP__VK(vkEnumeratePhysicalDevices(pip__vk.instance, &count, gpus.data()));

    const char* wanted = pip__getenv("PIP_GPU");
    bool have_discrete = false;
    for (VkPhysicalDevice gpu : gpus) {
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(gpu, &props);
        bool discrete = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
        if (props.apiVersion < VK_API_VERSION_1_3) continue;
        if (wanted && !pip__contains_ignoring_case(props.deviceName, wanted)) continue;
        if (pip__vk.physical && (have_discrete || !discrete)) continue;

        uint32_t family_count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &family_count, nullptr);
        std::vector<VkQueueFamilyProperties> families(family_count);
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &family_count, families.data());
        for (uint32_t i = 0; i < family_count; i++) {
            VkBool32 can_present = false;
            PIP__VK(vkGetPhysicalDeviceSurfaceSupportKHR(gpu, i, surface, &can_present));
            const VkQueueFlags needed = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
            if (!can_present || (families[i].queueFlags & needed) != needed) continue;
            pip__vk.physical = gpu;
            pip__vk.queue_family = i;
            pip__vk.timestamp_ms = props.limits.timestampPeriod / 1e6f;
            pip__vk.anisotropy = std::min(props.limits.maxSamplerAnisotropy, 8.0f);
            have_discrete = discrete;
            break;
        }
    }
    if (!pip__vk.physical) pip__fatal(wanted ? "no Vulkan 1.3 GPU matches PIP_GPU" : "no GPU supports Vulkan 1.3: update the graphics driver", 0);
    vkGetPhysicalDeviceMemoryProperties(pip__vk.physical, &pip__vk.memory);

    PIP__VK(vkGetPhysicalDeviceSurfaceFormatsKHR(pip__vk.physical, surface, &count, nullptr));
    std::vector<VkSurfaceFormatKHR> formats(count);
    PIP__VK(vkGetPhysicalDeviceSurfaceFormatsKHR(pip__vk.physical, surface, &count, formats.data()));
    for (auto f : formats)  // sRGB, so the GPU does the gamma encoding; captures rely on 8 bits too
        if (f.format == VK_FORMAT_B8G8R8A8_SRGB || f.format == VK_FORMAT_R8G8B8A8_SRGB) { pip__vk.format = f; break; }
    if (!pip__vk.format.format) pip__fatal("the window supports no 8-bit sRGB format", 0);
}

static void pip__create_device() {
    float priority = 1;
    VkDeviceQueueCreateInfo queue{ .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = pip__vk.queue_family,
                                   .queueCount = 1, .pQueuePriorities = &priority };
    // The texture table needs descriptor indexing, which Vulkan 1.3 leaves optional, though almost every 1.3 GPU has it.
    VkPhysicalDeviceVulkan11Features has11{ .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES };
    VkPhysicalDeviceVulkan12Features has{ .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .pNext = &has11 };
    VkPhysicalDeviceFeatures2 has_all{ .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &has };
    vkGetPhysicalDeviceFeatures2(pip__vk.physical, &has_all);
    if (!has.runtimeDescriptorArray || !has.descriptorBindingPartiallyBound || !has.shaderSampledImageArrayNonUniformIndexing ||
        !has.descriptorBindingSampledImageUpdateAfterBind || !has.descriptorBindingUpdateUnusedWhilePending)
        pip__fatal("this GPU has no descriptor indexing", 0);
    const VkPhysicalDeviceFeatures& can = has_all.features;
    if (!has.drawIndirectCount || !can.multiDrawIndirect || !can.drawIndirectFirstInstance || !can.fullDrawIndexUint32 ||
        !has11.shaderDrawParameters)
        pip__fatal("this GPU cannot take its draw commands from a buffer", 0);
    if (!has_all.features.shaderClipDistance) pip__fatal("this GPU has no clip distances", 0);
    if (!has_all.features.samplerAnisotropy) pip__vk.anisotropy = 1;

    VkPhysicalDeviceVulkan13Features v13{ .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
                                          .synchronization2 = true, .dynamicRendering = true, .maintenance4 = true };
    VkPhysicalDeviceVulkan11Features v11{ .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, .pNext = &v13, .shaderDrawParameters = true };
    VkPhysicalDeviceVulkan12Features v12{ .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .pNext = &v11, .drawIndirectCount = true,
                                          .shaderSampledImageArrayNonUniformIndexing = true,
                                          .descriptorBindingSampledImageUpdateAfterBind = true,
                                          .descriptorBindingUpdateUnusedWhilePending = true,
                                          .descriptorBindingPartiallyBound = true, .runtimeDescriptorArray = true,
                                          .bufferDeviceAddress = true };
    VkPhysicalDeviceFeatures basic{ .fullDrawIndexUint32 = true, .multiDrawIndirect = true, .drawIndirectFirstInstance = true,
                                    .samplerAnisotropy = has_all.features.samplerAnisotropy, .textureCompressionBC = has_all.features.textureCompressionBC, .shaderClipDistance = true };
    pip__vk.can_compress = has_all.features.textureCompressionBC;
    std::vector<const char*> extensions = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
    VkPhysicalDeviceRayQueryFeaturesKHR ray_query{ .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR, .rayQuery = true };
    VkPhysicalDeviceAccelerationStructureFeaturesKHR ray_shapes{ .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, .pNext = &ray_query, .accelerationStructure = true };
    pip__rays.usable = pip__find_rays();
    if (pip__rays.usable) {
        extensions.insert(extensions.end(), std::begin(pip__ray_extensions), std::end(pip__ray_extensions));
        v13.pNext = &ray_shapes;
    }
    VkDeviceCreateInfo info{ .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &v12,
                             .queueCreateInfoCount = 1, .pQueueCreateInfos = &queue, .enabledExtensionCount = (uint32_t)extensions.size(),
                             .ppEnabledExtensionNames = extensions.data(), .pEnabledFeatures = &basic };
    PIP__VK(vkCreateDevice(pip__vk.physical, &info, nullptr, &pip__vk.device));
    vkGetDeviceQueue(pip__vk.device, pip__vk.queue_family, 0, &pip__vk.queue);
#define PIP__LOAD(name) pip__rays.name = (PFN_##name)vkGetDeviceProcAddr(pip__vk.device, #name);
    if (pip__rays.usable) { PIP__RAY_FUNCTIONS(PIP__LOAD) }
#undef PIP__LOAD

    VkCommandPoolCreateInfo pool{ .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                  .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = pip__vk.queue_family };
    PIP__VK(vkCreateCommandPool(pip__vk.device, &pool, nullptr, &pip__vk.pool));
    for (auto& slot : pip__vk.slots) {
        slot.cmd = pip__create_cmd();
        VkFenceCreateInfo fence{ .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags = VK_FENCE_CREATE_SIGNALED_BIT };
        PIP__VK(vkCreateFence(pip__vk.device, &fence, nullptr, &slot.done));
        VkQueryPoolCreateInfo queries{ .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = PIP__MAX_STAGES + 2 };
        PIP__VK(vkCreateQueryPool(pip__vk.device, &queries, nullptr, &slot.timestamps));
    }
}

static void pip__create_layout() {
    VkDescriptorBindingFlags flags = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT |
                                     VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT;
    VkDescriptorSetLayoutBindingFlagsCreateInfo binding_flags{ .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO,
                                                               .bindingCount = 1, .pBindingFlags = &flags };
    VkDescriptorSetLayoutBinding binding{ 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, PIP__MAX_TEXTURES, VK_SHADER_STAGE_ALL, nullptr };
    VkDescriptorSetLayoutCreateInfo table{ .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .pNext = &binding_flags,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT, .bindingCount = 1, .pBindings = &binding };
    VkDescriptorSetLayout table_layout;
    PIP__VK(vkCreateDescriptorSetLayout(pip__vk.device, &table, nullptr, &table_layout));
    VkDescriptorPoolSize size{ VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, PIP__MAX_TEXTURES };
    VkDescriptorPoolCreateInfo pool{ .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT,
                                     .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &size };
    VkDescriptorPool descriptors;
    PIP__VK(vkCreateDescriptorPool(pip__vk.device, &pool, nullptr, &descriptors));
    VkDescriptorSetAllocateInfo allocate{ .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptors,
                                          .descriptorSetCount = 1, .pSetLayouts = &table_layout };
    PIP__VK(vkAllocateDescriptorSets(pip__vk.device, &allocate, &pip__vk.texture_table));

    VkPushConstantRange push{ VK_SHADER_STAGE_ALL, 0, 16 };      // the scene address, then the first command of a pip__gpu_draw_commands
    VkPipelineLayoutCreateInfo layout{ .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &table_layout,
                                       .pushConstantRangeCount = 1, .pPushConstantRanges = &push };
    PIP__VK(vkCreatePipelineLayout(pip__vk.device, &layout, nullptr, &pip__vk.layout));
}

// ---- windows ----
static VkSemaphore pip__create_semaphore() {
    VkSemaphoreCreateInfo info{ .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    VkSemaphore semaphore;
    PIP__VK(vkCreateSemaphore(pip__vk.device, &info, nullptr, &semaphore));
    return semaphore;
}

static void pip__destroy_swapchain(pip__surface& s) {
    PIP__VK(vkDeviceWaitIdle(pip__vk.device));
    for (auto view : s.views) vkDestroyImageView(pip__vk.device, view, nullptr);
    for (auto semaphore : s.presentable) vkDestroySemaphore(pip__vk.device, semaphore, nullptr);
    pip__drop_texture(s.color_texture);
    pip__drop_texture(s.depth_texture);
    for (uint32_t& id : s.bloom_textures) pip__drop_texture(id);
    if (s.swapchain) vkDestroySwapchainKHR(pip__vk.device, s.swapchain, nullptr);
    s.views.clear();
    s.presentable.clear();
    s.swapchain = nullptr;
}

// What the scene is drawn into, at the size of the window.
static void pip__create_scene_textures(pip__surface& s) {
    s.color_texture = pip__take_texture_id();
    s.depth_texture = pip__take_texture_id();
    if (s.color_texture == UINT32_MAX || s.depth_texture == UINT32_MAX) pip__fatal("so many textures that there is no room for what a window needs", PIP__MAX_TEXTURES);
    pip__put_in_table(s.color_texture, pip__sampler(false, true), pip__create_image(PIP__LINEAR_FORMAT, s.width, s.height, 1, PIP__SAMPLES,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT));
    pip__put_in_table(s.depth_texture, pip__sampler(false, true), pip__create_image(PIP__DEPTH_FORMAT, s.width, s.height, 1, PIP__SAMPLES,
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_DEPTH_BIT), VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL);
}

// Builds the swapchain and render targets for the window's size. False while minimised.
static bool pip__create_swapchain(uint32_t id) {
    pip__surface& s = pip__vk.surfaces[id];
    VkSurfaceCapabilitiesKHR caps;
    PIP__VK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(pip__vk.physical, s.handle, &caps));
    VkExtent2D extent = caps.currentExtent;
    if (extent.width == UINT32_MAX) {       // some systems (Wayland) let us choose
        int width = 0, height = 0;
        pip__platform_window_size(id, &width, &height);
        extent = { (uint32_t)width, (uint32_t)height };
    }
    if (!extent.width || !extent.height) return false;
    pip__destroy_swapchain(s);
    s.width = (int)extent.width;
    s.height = (int)extent.height;

    VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;       // vsync; the only mode always available
    uint32_t count = 0;
    if (!s.vsync) {
        PIP__VK(vkGetPhysicalDeviceSurfacePresentModesKHR(pip__vk.physical, s.handle, &count, nullptr));
        std::vector<VkPresentModeKHR> modes(count);
        PIP__VK(vkGetPhysicalDeviceSurfacePresentModesKHR(pip__vk.physical, s.handle, &count, modes.data()));
        for (auto wanted : { VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR })
            if (std::find(modes.begin(), modes.end(), wanted) != modes.end()) mode = wanted;
    }
    count = caps.minImageCount + 1;
    if (caps.maxImageCount) count = std::min(count, caps.maxImageCount);
    VkSwapchainCreateInfoKHR info{ .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = s.handle,
        .minImageCount = count, .imageFormat = pip__vk.format.format, .imageColorSpace = pip__vk.format.colorSpace,
        .imageExtent = extent, .imageArrayLayers = 1,
        .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,    // copied for screenshots
        .preTransform = caps.currentTransform, .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        .presentMode = mode, .clipped = true };
    PIP__VK(vkCreateSwapchainKHR(pip__vk.device, &info, nullptr, &s.swapchain));
    PIP__VK(vkGetSwapchainImagesKHR(pip__vk.device, s.swapchain, &count, nullptr));
    s.images.resize(count);
    PIP__VK(vkGetSwapchainImagesKHR(pip__vk.device, s.swapchain, &count, s.images.data()));
    for (VkImage image : s.images) {
        s.views.push_back(pip__create_view(image, pip__vk.format.format, VK_IMAGE_ASPECT_COLOR_BIT));
        s.presentable.push_back(pip__create_semaphore());
    }
    pip__create_scene_textures(s);
    s.stale = false;
    return true;
}

static void pip__setup_window(uint32_t id, VkSurfaceKHR surface, bool vsync) {
    if (id >= pip__vk.surfaces.size()) pip__vk.surfaces.resize(id + 1);
    pip__surface& s = pip__vk.surfaces[id];
    s = { .handle = surface, .vsync = vsync };
    pip__platform_window_size(id, &s.width, &s.height);
    for (auto& semaphore : s.acquired) semaphore = pip__create_semaphore();
}

static void pip__gpu_start(bool validate, bool vsync) {
    pip__create_instance(validate);
    VkSurfaceKHR surface = pip__create_surface(0);
    pip__pick_gpu(surface);
    pip__create_device();
    pip__create_layout();
    pip__setup_window(0, surface, vsync);
}

static void pip__gpu_add_window(uint32_t id, bool vsync) {
    VkSurfaceKHR surface = pip__create_surface(id);
    VkBool32 can_present = false;
    PIP__VK(vkGetPhysicalDeviceSurfaceSupportKHR(pip__vk.physical, pip__vk.queue_family, surface, &can_present));
    if (!can_present) pip__fatal("the GPU cannot draw to this window", 0);
    pip__setup_window(id, surface, vsync);
}

static uint32_t pip__gpu_add_offscreen(uint32_t id, int width, int height) {
    uint32_t picture = pip__take_texture_id(), mips = 1;
    if (picture == UINT32_MAX) return 0;
    if (id >= pip__vk.surfaces.size()) pip__vk.surfaces.resize(id + 1);
    pip__surface& s = pip__vk.surfaces[id];
    s = { .width = width, .height = height, .picture = picture, .readable = true };
    while (std::max(width, height) >> mips) mips++;
    pip__image image = pip__create_image(pip__vk.format.format, width, height, mips, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    pip__put_in_table(picture, pip__sampler(false, true), image);
    s.images = { image.handle };
    s.views = { pip__create_view(image.handle, pip__vk.format.format, VK_IMAGE_ASPECT_COLOR_BIT, 1) };
    pip__create_scene_textures(s);

    // black, for whoever shows it before anything was drawn
    VkCommandBuffer cmd = pip__upload_cmd();
    pip__image_barrier(cmd, image.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       VK_PIPELINE_STAGE_2_NONE, 0, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, 0, mips);
    VkClearColorValue black{};
    VkImageSubresourceRange all{ VK_IMAGE_ASPECT_COLOR_BIT, 0, mips, 0, 1 };
    vkCmdClearColorImage(cmd, image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &all);
    pip__image_barrier(cmd, image.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, 0, mips);
    return picture;
}

static void pip__gpu_finish_offscreen(uint32_t id) {
    pip__surface& s = pip__vk.surfaces[id];
    if (!s.picture || !s.drawn || s.readable) return;
    VkCommandBuffer cmd = pip__frame().cmd;
    uint32_t mips = 1;
    while (std::max(s.width, s.height) >> mips) mips++;
    pip__image_barrier(cmd, s.images[0], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    if (mips > 1) pip__image_barrier(cmd, s.images[0], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, 0, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, 1, mips - 1);
    pip__make_mips(cmd, s.images[0], s.width, s.height, mips);
    s.readable = true;
}

static void pip__gpu_remove_window(uint32_t id) {
    pip__surface& s = pip__vk.surfaces[id];
    pip__destroy_swapchain(s);
    pip__destroy_mirror(s);
    if (s.picture) { pip__gpu_free_texture(s.picture); s = {}; return; }
    for (auto semaphore : s.acquired) vkDestroySemaphore(pip__vk.device, semaphore, nullptr);
    vkDestroySurfaceKHR(pip__vk.instance, s.handle, nullptr);
    s = {};
}

// ---- a frame ----
static bool pip__gpu_begin_frame() {
    pip__frame_slot& slot = pip__frame();
    PIP__VK(vkWaitForFences(pip__vk.device, 1, &slot.done, true, UINT64_MAX));
    bool any = false;
    for (uint32_t id = 0; id < pip__vk.surfaces.size(); id++) {
        pip__surface& s = pip__vk.surfaces[id];
        s.active = s.picture != 0;
        s.drawn = false;
        while (s.handle && !s.active) {
            if ((!s.swapchain || s.stale) && !pip__create_swapchain(id)) break;
            VkResult result = vkAcquireNextImageKHR(pip__vk.device, s.swapchain, UINT64_MAX, s.acquired[pip__gpu_slot()], nullptr, &s.image);
            if (result == VK_ERROR_OUT_OF_DATE_KHR) { s.stale = true; continue; }
            PIP__VK(result);
            any = s.active = true;
        }
    }
    if (!any) return false;

    PIP__VK(vkResetFences(pip__vk.device, 1, &slot.done));
    if (slot.submitted) {
        uint64_t ticks[PIP__MAX_STAGES + 2];        // start, the end of each stage, the end of the frame
        uint32_t count = (uint32_t)slot.stages.size() + 2;
        PIP__VK(vkGetQueryPoolResults(pip__vk.device, slot.timestamps, 0, count, count * 8, ticks, 8, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
        slot.milliseconds = (float)(ticks[count - 1] - ticks[0]) * pip__vk.timestamp_ms;
        for (size_t i = 0; i < slot.stages.size(); i++) slot.stages[i].milliseconds = (float)(ticks[i + 1] - ticks[i]) * pip__vk.timestamp_ms;
        slot.finished_stages = std::move(slot.stages);
        slot.stages.clear();
    }
    for (auto& task : slot.when_done) task();
    slot.when_done.clear();

    pip__begin_cmd(slot.cmd);
    vkCmdResetQueryPool(slot.cmd, slot.timestamps, 0, PIP__MAX_STAGES + 2);
    vkCmdWriteTimestamp2(slot.cmd, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, slot.timestamps, 0);
    pip__vk.recording = true;
    return true;
}

static void pip__gpu_end_stage(uint32_t window, pip__stage_id id) {
    pip__frame_slot& slot = pip__frame();
    if (slot.stages.size() == PIP__MAX_STAGES) return;
    slot.stages.push_back({ window, id, 0 });
    vkCmdWriteTimestamp2(slot.cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, slot.timestamps, (uint32_t)slot.stages.size());
}
static float pip__gpu_stage_milliseconds(uint32_t window, pip__stage_id id) {
    float sum = 0;
    for (auto& stage : pip__frame().finished_stages) if (stage.window == window && stage.id == id) sum += stage.milliseconds;
    return sum;
}

static const VkPipelineStageFlags2 PIP__DEPTH_STAGES = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
static const VkAccessFlags2 PIP__DEPTH_WRITE = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
static const VkPipelineStageFlags2 PIP__COLOR_STAGE = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
static const VkAccessFlags2 PIP__COLOR_WRITE = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;

static void pip__gpu_viewport(int x, int y, int width, int height) {
    VkViewport viewport{ (float)x, (float)y, (float)width, (float)height, 0, 1 };
    VkRect2D area{ { x, y }, { (uint32_t)width, (uint32_t)height } };
    vkCmdSetViewport(pip__frame().cmd, 0, 1, &viewport);
    vkCmdSetScissor(pip__frame().cmd, 0, 1, &area);
}

static void pip__gpu_clear_depth(int x, int y, int width, int height) {
    VkClearAttachment what{ .aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT };      // to 0 = infinitely far
    VkClearRect where{ { { x, y }, { (uint32_t)width, (uint32_t)height } }, 0, 1 };
    vkCmdClearAttachments(pip__frame().cmd, 1, &what, 1, &where);
}

static void pip__gpu_scissor(int x, int y, int width, int height) {
    VkRect2D area{ { x, y }, { (uint32_t)width, (uint32_t)height } };
    vkCmdSetScissor(pip__frame().cmd, 0, 1, &area);
}

static void pip__gpu_begin_shadow_pass(uint32_t texture, int size, bool keep) {
    VkCommandBuffer cmd = pip__frame().cmd;
    const pip__image& image = pip__vk.textures[texture];
    // One map serves every window and frame: wait until the last user has finished reading it.
    pip__image_barrier(cmd, image.handle, VK_IMAGE_ASPECT_DEPTH_BIT, keep ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                       VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | PIP__DEPTH_STAGES, PIP__DEPTH_WRITE,
                       PIP__DEPTH_STAGES, PIP__DEPTH_WRITE | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT);
    VkRenderingAttachmentInfo depth{ .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = image.view,
        .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, .loadOp = keep ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE };
    VkRenderingInfo rendering{ .sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = { { 0, 0 }, { (uint32_t)size, (uint32_t)size } },
                               .layerCount = 1, .pDepthAttachment = &depth };
    vkCmdBeginRendering(cmd, &rendering);
    pip__gpu_viewport(0, 0, size, size);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pip__vk.layout, 0, 1, &pip__vk.texture_table, 0, nullptr);
}
static void pip__gpu_end_shadow_pass(uint32_t texture) {
    vkCmdEndRendering(pip__frame().cmd);
    pip__image_barrier(pip__frame().cmd, pip__vk.textures[texture].handle, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                       VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, PIP__DEPTH_STAGES, PIP__DEPTH_WRITE,
                       VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

static void pip__gpu_begin_texture_pass(uint32_t texture, bool keep) {
    VkCommandBuffer cmd = pip__frame().cmd;
    const pip__image& image = pip__vk.textures[texture];
    pip__image_barrier(cmd, image.handle, VK_IMAGE_ASPECT_COLOR_BIT, keep ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                       VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | PIP__COLOR_STAGE, PIP__COLOR_WRITE,
                       PIP__COLOR_STAGE, PIP__COLOR_WRITE | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT);
    VkRenderingAttachmentInfo color{ .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = image.view, .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp = keep ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE, .storeOp = VK_ATTACHMENT_STORE_OP_STORE };
    VkRenderingInfo rendering{ .sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = { { 0, 0 }, { (uint32_t)image.width, (uint32_t)image.height } },
                               .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &color };
    vkCmdBeginRendering(cmd, &rendering);
    pip__gpu_viewport(0, 0, image.width, image.height);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pip__vk.layout, 0, 1, &pip__vk.texture_table, 0, nullptr);
}
static void pip__gpu_end_texture_pass(uint32_t texture) {
    vkCmdEndRendering(pip__frame().cmd);
    pip__image_barrier(pip__frame().cmd, pip__vk.textures[texture].handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                       VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, PIP__COLOR_STAGE, PIP__COLOR_WRITE, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

static void pip__gpu_begin_reflection_pass(uint32_t window) {
    pip__surface& s = pip__vk.surfaces[window];
    VkCommandBuffer cmd = pip__frame().cmd;
    const pip__image& result = pip__vk.textures[s.mirror_texture];
    pip__image_barrier(cmd, s.mirror_color.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                       PIP__COLOR_STAGE, PIP__COLOR_WRITE, PIP__COLOR_STAGE, PIP__COLOR_WRITE);
    pip__image_barrier(cmd, result.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                       VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | PIP__COLOR_STAGE, PIP__COLOR_WRITE, PIP__COLOR_STAGE, PIP__COLOR_WRITE);
    pip__image_barrier(cmd, s.mirror_depth.handle, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                       PIP__DEPTH_STAGES, PIP__DEPTH_WRITE, PIP__DEPTH_STAGES, PIP__DEPTH_WRITE | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT);
    VkRenderingAttachmentInfo color{ .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = s.mirror_color.view,
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT, .resolveImageView = result.view,
        .resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE };
    VkRenderingAttachmentInfo depth{ .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = s.mirror_depth.view,
        .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE };
    VkRenderingInfo rendering{ .sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = { { 0, 0 }, { (uint32_t)s.mirror_width, (uint32_t)s.mirror_height } },
                               .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &color, .pDepthAttachment = &depth };
    vkCmdBeginRendering(cmd, &rendering);
    pip__gpu_viewport(0, 0, s.mirror_width, s.mirror_height);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pip__vk.layout, 0, 1, &pip__vk.texture_table, 0, nullptr);
}
static void pip__gpu_end_reflection_pass(uint32_t window) {
    vkCmdEndRendering(pip__frame().cmd);
    pip__image_barrier(pip__frame().cmd, pip__vk.textures[pip__vk.surfaces[window].mirror_texture].handle, VK_IMAGE_ASPECT_COLOR_BIT,
                       VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, PIP__COLOR_STAGE, PIP__COLOR_WRITE,
                       VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

static void pip__gpu_scene_textures(uint32_t window, uint32_t* color, uint32_t* depth) {
    *color = pip__vk.surfaces[window].color_texture;
    *depth = pip__vk.surfaces[window].depth_texture;
}

static void pip__begin_window_rendering(pip__surface& s, const VkRenderingAttachmentInfo& color, const VkRenderingAttachmentInfo* depth) {
    VkRenderingInfo rendering{ .sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = { { 0, 0 }, { (uint32_t)s.width, (uint32_t)s.height } },
                               .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &color, .pDepthAttachment = depth };
    vkCmdBeginRendering(pip__frame().cmd, &rendering);
    pip__gpu_viewport(0, 0, s.width, s.height);
    vkCmdBindDescriptorSets(pip__frame().cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pip__vk.layout, 0, 1, &pip__vk.texture_table, 0, nullptr);
}

// The first part starts empty, the next ones go on with the same picture; the last (see_through) only reads the depth.
static void pip__begin_scene_part(pip__surface& s, bool keep, bool see_through) {
    VkImageLayout depth_layout = see_through ? VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    VkAttachmentLoadOp load = keep ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;    // depth clears to 0 = infinitely far
    VkRenderingAttachmentInfo color{ .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = pip__vk.textures[s.color_texture].view,
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .loadOp = load, .storeOp = VK_ATTACHMENT_STORE_OP_STORE };
    VkRenderingAttachmentInfo depth{ .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = pip__vk.textures[s.depth_texture].view,
        .imageLayout = depth_layout, .loadOp = load, .storeOp = see_through ? VK_ATTACHMENT_STORE_OP_NONE : VK_ATTACHMENT_STORE_OP_STORE };
    pip__begin_window_rendering(s, color, &depth);
}

static void pip__gpu_begin_pass(uint32_t window, pip__pass pass) {
    pip__surface& s = pip__vk.surfaces[window];
    VkCommandBuffer cmd = pip__frame().cmd;
    if (pass == PIP__PASS_SCENE) {
        // The frame before this one may still be using these shared targets, so wait for it.
        pip__image_barrier(cmd, pip__vk.textures[s.color_texture].handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                           PIP__COLOR_STAGE | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, PIP__COLOR_WRITE, PIP__COLOR_STAGE, PIP__COLOR_WRITE);
        pip__image_barrier(cmd, pip__vk.textures[s.depth_texture].handle, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                           PIP__DEPTH_STAGES | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, PIP__DEPTH_WRITE, PIP__DEPTH_STAGES, PIP__DEPTH_WRITE | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT);
        pip__begin_scene_part(s, false, false);
        return;
    }
    VkRenderingAttachmentInfo color{ .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = s.views[s.image],
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp = s.drawn ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE };
    VkImageLayout now = !s.drawn ? VK_IMAGE_LAYOUT_UNDEFINED : s.readable ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    pip__image_barrier(cmd, s.images[s.image], VK_IMAGE_ASPECT_COLOR_BIT, now, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                       PIP__COLOR_STAGE | (s.picture ? VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT : 0), PIP__COLOR_WRITE,
                       PIP__COLOR_STAGE, PIP__COLOR_WRITE | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT);
    s.drawn = true;
    s.readable = false;
    pip__begin_window_rendering(s, color, nullptr);
}

static void pip__gpu_pause_scene_pass(uint32_t window) {
    vkCmdEndRendering(pip__frame().cmd);
    pip__image_barrier(pip__frame().cmd, pip__vk.textures[pip__vk.surfaces[window].depth_texture].handle, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                       VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL, PIP__DEPTH_STAGES, PIP__DEPTH_WRITE, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}
static void pip__gpu_resume_scene_pass(uint32_t window) {
    pip__surface& s = pip__vk.surfaces[window];
    VkCommandBuffer cmd = pip__frame().cmd;
    pip__image_barrier(cmd, pip__vk.textures[s.color_texture].handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                       VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, PIP__COLOR_STAGE, PIP__COLOR_WRITE, PIP__COLOR_STAGE, PIP__COLOR_WRITE | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT);
    pip__image_barrier(cmd, pip__vk.textures[s.depth_texture].handle, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL,
                       VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, 0, PIP__DEPTH_STAGES, PIP__DEPTH_WRITE | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT);
    pip__begin_scene_part(s, true, false);
}

static void pip__gpu_go_see_through(uint32_t window) {
    pip__surface& s = pip__vk.surfaces[window];
    VkCommandBuffer cmd = pip__frame().cmd;
    vkCmdEndRendering(cmd);
    pip__image_barrier(cmd, pip__vk.textures[s.color_texture].handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                       VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, PIP__COLOR_STAGE, PIP__COLOR_WRITE, PIP__COLOR_STAGE, PIP__COLOR_WRITE | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT);
    pip__image_barrier(cmd, pip__vk.textures[s.depth_texture].handle, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                       VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL, PIP__DEPTH_STAGES, PIP__DEPTH_WRITE, PIP__DEPTH_STAGES | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                       VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    pip__begin_scene_part(s, true, true);
}

static void pip__gpu_end_scene_pass(uint32_t window) {
    vkCmdEndRendering(pip__frame().cmd);
    pip__image_barrier(pip__frame().cmd, pip__vk.textures[pip__vk.surfaces[window].color_texture].handle, VK_IMAGE_ASPECT_COLOR_BIT,
                       VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, PIP__COLOR_STAGE, PIP__COLOR_WRITE,
                       VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}
static void pip__gpu_read_scene_depth(uint32_t window, bool was_see_through) {
    pip__image_barrier(pip__frame().cmd, pip__vk.textures[pip__vk.surfaces[window].depth_texture].handle, VK_IMAGE_ASPECT_DEPTH_BIT,
                       was_see_through ? VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL,
                       PIP__DEPTH_STAGES, PIP__DEPTH_WRITE, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}
static void pip__gpu_end_pass() { vkCmdEndRendering(pip__frame().cmd); }

static VkCommandBuffer pip__use_pipeline(VkPipelineBindPoint kind, pip__pipeline pipeline, uint64_t address) {
    VkCommandBuffer cmd = pip__frame().cmd;
    vkCmdBindPipeline(cmd, kind, (VkPipeline)pipeline.handle);
    vkCmdPushConstants(cmd, pip__vk.layout, VK_SHADER_STAGE_ALL, 0, sizeof address, &address);
    return cmd;
}
static void pip__gpu_dispatch(pip__pipeline pipeline, uint64_t address, uint32_t groups, uint32_t first) {
    VkCommandBuffer cmd = pip__use_pipeline(VK_PIPELINE_BIND_POINT_COMPUTE, pipeline, address);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pip__vk.layout, 0, 1, &pip__vk.texture_table, 0, nullptr);
    vkCmdPushConstants(cmd, pip__vk.layout, VK_SHADER_STAGE_ALL, 8, sizeof first, &first);
    vkCmdDispatch(cmd, groups, 1, 1);
}
static void pip__gpu_draw(pip__pipeline pipeline, uint64_t address, uint32_t vertices, uint32_t instances, uint32_t first) {
    VkCommandBuffer cmd = pip__use_pipeline(VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline, address);
    vkCmdSetCullMode(cmd, VK_CULL_MODE_NONE);
    vkCmdSetFrontFace(cmd, VK_FRONT_FACE_COUNTER_CLOCKWISE);
    vkCmdPushConstants(cmd, pip__vk.layout, VK_SHADER_STAGE_ALL, 8, sizeof first, &first);
    vkCmdDraw(cmd, vertices, instances, 0, 0);
}
static void pip__gpu_draw_in_order(pip__pipeline pipeline, uint64_t address, const pip__buffer& indices, const pip__buffer& commands, uint64_t first, uint32_t count) {
    VkCommandBuffer cmd = pip__use_pipeline(VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline, address);
    vkCmdSetCullMode(cmd, VK_CULL_MODE_NONE);
    vkCmdSetFrontFace(cmd, VK_FRONT_FACE_COUNTER_CLOCKWISE);
    uint32_t start = (uint32_t)first;
    vkCmdPushConstants(cmd, pip__vk.layout, VK_SHADER_STAGE_ALL, 8, sizeof start, &start);
    vkCmdBindIndexBuffer(cmd, (VkBuffer)indices.handle, 0, VK_INDEX_TYPE_UINT32);
    vkCmdDrawIndexedIndirect(cmd, (VkBuffer)commands.handle, first * sizeof(pip__draw_command), count, sizeof(pip__draw_command));
}
static void pip__gpu_draw_commands(pip__pipeline pipeline, uint64_t address, const pip__buffer& indices, const pip__buffer& commands, uint64_t first,
                                   const pip__buffer& counts, uint64_t count_offset, uint32_t max_count, pip__faces faces) {
    static_assert(sizeof(pip__draw_command) == sizeof(VkDrawIndexedIndirectCommand));
    if (!max_count) return;
    VkCommandBuffer cmd = pip__use_pipeline(VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline, address);
    vkCmdSetCullMode(cmd, faces == PIP__FACES_BOTH || faces == PIP__FACES_CUTOUT ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT);
    vkCmdSetFrontFace(cmd, faces == PIP__FACES_MIRRORED ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE);
    uint32_t start = (uint32_t)first;
    vkCmdPushConstants(cmd, pip__vk.layout, VK_SHADER_STAGE_ALL, 8, sizeof start, &start);
    vkCmdBindIndexBuffer(cmd, (VkBuffer)indices.handle, 0, VK_INDEX_TYPE_UINT32);
    vkCmdDrawIndexedIndirectCount(cmd, (VkBuffer)commands.handle, first * sizeof(pip__draw_command), (VkBuffer)counts.handle, count_offset,
                                  max_count, sizeof(pip__draw_command));
}
static void pip__gpu_fill(const pip__buffer& b, const void* data, uint32_t bytes) {
    vkCmdUpdateBuffer(pip__frame().cmd, (VkBuffer)b.handle, 0, bytes, data);
}
static void pip__gpu_copy(const pip__buffer& from, const pip__buffer& to, uint64_t bytes) {
    VkBufferCopy copy{ 0, 0, bytes };
    vkCmdCopyBuffer(pip__frame().cmd, (VkBuffer)from.handle, (VkBuffer)to.handle, 1, &copy);
}

static void pip__gpu_capture(uint32_t window, std::vector<uint8_t>* rgb) { pip__vk.captures.push_back({ window, rgb }); }

static void pip__gpu_end_frame() {
    pip__frame_slot& slot = pip__frame();
    std::vector<pip__buffer> captured;
    for (auto& [window, rgb] : pip__vk.captures) {
        pip__surface& s = pip__vk.surfaces[window];
        if (!s.drawn && !s.picture) { pip__gpu_begin_pass(window, PIP__PASS_OVERLAY); pip__gpu_end_pass(); }
        const VkImageLayout now = s.picture ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        const VkPipelineStageFlags2 used = PIP__COLOR_STAGE | (s.picture ? VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT : 0);
        pip__buffer pixels = pip__gpu_create_buffer((uint64_t)s.width * s.height * 4, PIP__CPU_READS);
        const auto COPY = VK_PIPELINE_STAGE_2_COPY_BIT;
        VkImage image = s.images[s.image];
        pip__image_barrier(slot.cmd, image, VK_IMAGE_ASPECT_COLOR_BIT, now, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           used, PIP__COLOR_WRITE, COPY, VK_ACCESS_2_TRANSFER_READ_BIT);
        VkBufferImageCopy copy{ .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { (uint32_t)s.width, (uint32_t)s.height, 1 } };
        vkCmdCopyImageToBuffer(slot.cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, (VkBuffer)pixels.handle, 1, &copy);
        pip__image_barrier(slot.cmd, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, now,
                           COPY, 0, used, s.picture ? VK_ACCESS_2_SHADER_SAMPLED_READ_BIT : PIP__COLOR_WRITE);
        pip__gpu_sync(PIP__USE_COPY, PIP__USE_CPU);
        captured.push_back(pixels);
    }

    std::vector<VkSemaphoreSubmitInfo> waits, signals;
    std::vector<VkSemaphore> presentable;
    std::vector<VkSwapchainKHR> swapchains;
    std::vector<uint32_t> images, ids;
    for (uint32_t id = 0; id < pip__vk.surfaces.size(); id++) {
        pip__surface& s = pip__vk.surfaces[id];
        if (!s.active || s.picture) continue;
        if (!s.drawn) { pip__gpu_begin_pass(id, PIP__PASS_OVERLAY); pip__gpu_end_pass(); }      // leaves it black
        pip__image_barrier(slot.cmd, s.images[s.image], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                           VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, PIP__COLOR_STAGE, PIP__COLOR_WRITE, VK_PIPELINE_STAGE_2_NONE, 0);
        waits.push_back({ .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = s.acquired[pip__gpu_slot()], .stageMask = PIP__COLOR_STAGE });
        signals.push_back({ .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = s.presentable[s.image], .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT });
        presentable.push_back(s.presentable[s.image]);
        swapchains.push_back(s.swapchain);
        images.push_back(s.image);
        ids.push_back(id);
    }
    vkCmdWriteTimestamp2(slot.cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, slot.timestamps, (uint32_t)slot.stages.size() + 1);
    PIP__VK(vkEndCommandBuffer(slot.cmd));
    std::vector<VkCommandBufferSubmitInfo> cmds;
    if (pip__vk.uploads.cmd) {
        PIP__VK(vkEndCommandBuffer(pip__vk.uploads.cmd));
        cmds.push_back({ .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = pip__vk.uploads.cmd });
        slot.when_done.push_back([batch = std::move(pip__vk.uploads)]() mutable { pip__free_uploads(batch); });
        pip__vk.uploads = {};
    }
    cmds.push_back({ .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = slot.cmd });
    VkSubmitInfo2 submit{ .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
                          .waitSemaphoreInfoCount = (uint32_t)waits.size(), .pWaitSemaphoreInfos = waits.data(),
                          .commandBufferInfoCount = (uint32_t)cmds.size(), .pCommandBufferInfos = cmds.data(),
                          .signalSemaphoreInfoCount = (uint32_t)signals.size(), .pSignalSemaphoreInfos = signals.data() };
    PIP__VK(vkQueueSubmit2(pip__vk.queue, 1, &submit, slot.done));
    slot.submitted = true;

    std::vector<VkResult> results(ids.size());
    VkPresentInfoKHR present{ .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
                              .waitSemaphoreCount = (uint32_t)presentable.size(), .pWaitSemaphores = presentable.data(),
                              .swapchainCount = (uint32_t)swapchains.size(), .pSwapchains = swapchains.data(),
                              .pImageIndices = images.data(), .pResults = results.data() };
    VkResult result = vkQueuePresentKHR(pip__vk.queue, &present);
    if (result != VK_ERROR_OUT_OF_DATE_KHR) PIP__VK(result);
    for (size_t i = 0; i < ids.size(); i++)
        if (results[i] == VK_ERROR_OUT_OF_DATE_KHR || results[i] == VK_SUBOPTIMAL_KHR) pip__vk.surfaces[ids[i]].stale = true;

    if (!captured.empty()) PIP__VK(vkQueueWaitIdle(pip__vk.queue));
    for (size_t i = 0; i < captured.size(); i++) {
        const uint8_t* source = (const uint8_t*)captured[i].mapped;
        std::vector<uint8_t>& rgb = *pip__vk.captures[i].second;
        size_t pixels = captured[i].capacity / 4;
        int red = pip__vk.format.format == VK_FORMAT_B8G8R8A8_SRGB ? 2 : 0;
        rgb.resize(pixels * 3);
        for (size_t p = 0; p < pixels; p++) {
            rgb[p * 3 + 0] = source[p * 4 + red];
            rgb[p * 3 + 1] = source[p * 4 + 1];
            rgb[p * 3 + 2] = source[p * 4 + 2 - red];
        }
        pip__gpu_destroy_buffer(captured[i]);
    }
    pip__vk.captures.clear();
    pip__vk.recording = false;
    pip__vk.frame_number++;
}

#endif // PIP_VULKAN_IMPL
