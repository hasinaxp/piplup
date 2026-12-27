// piplup - the GPU interface everything above it is written against. No public API.
//
// Deliberately small: buffers are read by address, textures sit in one table indexed by id,
// and every shader gets a single 8-byte address. vulkan.hpp implements it, which covers
// Windows, Linux and Android; only that file may include a graphics API header.
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_BACKEND_IMPL)
#define PIP_BACKEND_IMPL

#define PIP__FRAMES 2               // frames the CPU may record ahead of the GPU
#define PIP__MAX_TEXTURES 4096
#define PIP__BLOOM_LEVELS 7

#include <functional>

struct pip__buffer {
    uint64_t handle, memory;        // the backend's own
    uint64_t address;               // what shaders use
    void*    mapped;                // null for GPU-only buffers
    uint64_t size, capacity;
};
enum pip__memory { PIP__GPU_ONLY, PIP__CPU_WRITES, PIP__CPU_READS };

struct pip__span { uint64_t offset, bytes; };

// One big buffer that holds a kind of data, for example the vertices of all meshes. What is freed leaves a hole for the next that fits.
// shortcut: it never gets smaller, and holes too small for anything stay; pack it between levels if that adds up
struct pip__pool {
    pip__buffer buffer;
    uint64_t end;                           // nothing is used after this
    std::vector<pip__span> holes;           // in order, never touching each other or the end

    uint64_t place(uint64_t bytes) {        // in the smallest hole that is big enough, or at the end
        size_t best = holes.size();
        for (size_t i = 0; i < holes.size(); i++)
            if (holes[i].bytes >= bytes && (best == holes.size() || holes[i].bytes < holes[best].bytes)) best = i;
        if (best == holes.size()) return (end += bytes) - bytes;
        uint64_t offset = holes[best].offset;
        holes[best] = { offset + bytes, holes[best].bytes - bytes };
        if (!holes[best].bytes) holes.erase(holes.begin() + best);
        return offset;
    }
    void free(pip__span span) {
        if (!span.bytes) return;
        size_t at = 0;
        while (at < holes.size() && holes[at].offset < span.offset) at++;
        holes.insert(holes.begin() + at, span);
        if (at + 1 < holes.size() && span.offset + span.bytes == holes[at + 1].offset) { holes[at].bytes += holes[at + 1].bytes; holes.erase(holes.begin() + at + 1); }
        if (at && holes[at - 1].offset + holes[at - 1].bytes == holes[at].offset) { holes[at - 1].bytes += holes[at].bytes; holes.erase(holes.begin() + at); }
        if (holes.back().offset + holes.back().bytes == end) { end = holes.back().offset; holes.pop_back(); }
    }
};

// For rays: the shape of a mesh, a wish to build one, where one stands, and all of those together.
struct pip__ray_shape { uint64_t handle, address, offset, bytes; uint32_t block; };
struct pip__ray_build { uint64_t vertices, indices; uint32_t vertex_bytes, last_vertex, triangles; pip__ray_shape* result; };
struct pip__ray_place { float transform[12]; uint32_t instance : 24, mask : 8, first_triangle : 24, flags : 8; uint64_t shape; };      // as the GPU reads it
struct pip__ray_world { pip__buffer places, structure, scratch; uint64_t handle; };

struct pip__pipeline { uint64_t handle; };
enum pip__pass {
    PIP__PASS_SCENE,                // clears, then draws 3D: multisampled, depth tested, in linear light, into textures
    PIP__PASS_SHADOW,               // depth only, into a texture from pip__gpu_create_depth_texture
    PIP__PASS_REFLECTION,           // like the scene, but half size, in linear light, into a texture
    PIP__PASS_TEXTURE,              // into a texture in linear light, without depth
    PIP__PASS_OVERLAY,              // blends premultiplied colours over what is there
};
enum pip__look {
    PIP__LOOK_SOLID,
    PIP__LOOK_CUTOUT,               // alpha is how much of the pixel is covered
    PIP__LOOK_SEE_THROUGH,          // blends premultiplied colours over what is there, and leaves the depth alone
};
enum pip__use { PIP__USE_COPY = 1, PIP__USE_COMPUTE = 2, PIP__USE_INDIRECT = 4, PIP__USE_VERTEX = 8, PIP__USE_CPU = 16, PIP__USE_FRAGMENT = 32 };

enum pip__stage_id { PIP__STAGE_CULL, PIP__STAGE_BOUNCE, PIP__STAGE_SHADOWS, PIP__STAGE_MIRROR, PIP__STAGE_SCENE };

// Written by the culling shader, read by the GPU itself. `instance` arrives in the vertex shader as gl_InstanceIndex.
struct pip__draw_command { uint32_t index_count, instance_count, first_index, vertex_offset, instance; };
enum pip__faces { PIP__FACES_FRONT, PIP__FACES_BOTH, PIP__FACES_MIRRORED, PIP__FACES_CUTOUT, PIP__FACES_COUNT };
// MIRRORED: the transform turned them inside out. CUTOUT: both faces, with holes, by a pipeline of its own

struct pip__texture_format { bool one_channel, srgb, mipmaps, pixelated, clamp; };

// ---- start-up and windows ----
static void     pip__gpu_start(bool validate, bool vsync);                  // opens the GPU for window 0
static bool     pip__gpu_ready();
static void     pip__gpu_add_window(uint32_t id, bool vsync);
static uint32_t pip__gpu_add_offscreen(uint32_t id, int width, int height); // a window that is only a texture: which one; 0 = failed
static void     pip__gpu_finish_offscreen(uint32_t id);                     // from here on shaders can read it; drawing more is still possible
static void     pip__gpu_remove_window(uint32_t id);                        // between frames only
static void     pip__gpu_window_size(uint32_t id, int* width, int* height); // of the picture being drawn
static void     pip__gpu_wait_idle();

// ---- a frame ----
static bool     pip__gpu_begin_frame();             // false when every window is minimised
static void     pip__gpu_end_frame();
static bool     pip__gpu_recording();               // between the two
static bool     pip__gpu_window_active(uint32_t id);// is it part of this frame
static uint32_t pip__gpu_slot();                    // 0..PIP__FRAMES-1; its buffers are free to reuse
static uint64_t pip__gpu_frame_number();
static float    pip__gpu_milliseconds();            // GPU time of the last frame that used this slot
// Everything recorded since the last call counts as `stage` of this window; read back like the above.
static void     pip__gpu_end_stage(uint32_t window, pip__stage_id stage);
static float    pip__gpu_stage_milliseconds(uint32_t window, pip__stage_id stage);
// Copies the finished picture; `rgb` is filled, at the window's size, when pip__gpu_end_frame returns.
static void     pip__gpu_capture(uint32_t window, std::vector<uint8_t>* rgb);

// ---- resources ----
static pip__buffer pip__gpu_create_buffer(uint64_t capacity, pip__memory memory);
static void     pip__gpu_destroy_buffer(pip__buffer& b);                                   // the GPU must be done with it
static void     pip__gpu_reserve(pip__buffer& b, uint64_t capacity, pip__memory memory);    // loses the contents; slot buffers only
static void     pip__gpu_write(pip__buffer& b, uint64_t offset, const void* data, uint64_t bytes);     // GPU-only; grows as needed, up to twice the size
// Runs `task` once the GPU has finished every frame begun so far: the moment to free what they may be using.
static void     pip__gpu_when_done(std::function<void()> task);
static uint32_t pip__gpu_create_texture(const void* pixels, int width, int height, pip__texture_format format);     // 0 = failed
static bool     pip__gpu_can_compress();
static uint32_t pip__gpu_create_bc7_texture(const void* blocks, int width, int height, int levels, pip__texture_format format);    // from pip__bc7_levels; 0 = failed
static void     pip__gpu_update_texture_rows(uint32_t id, const void* pixels, int width, int top, int rows);        // one channel
static uint32_t pip__gpu_create_depth_texture(int size);                                    // square; 0 = failed
static uint32_t pip__gpu_create_light_texture(int width, int height, int channels);          // half floats, 2 or 4, filled by pip__gpu_copy_to_texture; 0 = failed
static uint32_t pip__gpu_reflection_texture(uint32_t window);                               // made on first use, follows the window size
static void     pip__gpu_scene_textures(uint32_t window, uint32_t* color, uint32_t* depth);  // what PIP__PASS_SCENE draws into, 4 samples each
static void     pip__gpu_free_texture(uint32_t id);                                         // when the GPU is done with it
static int      pip__gpu_bloom_textures(uint32_t window, uint32_t ids[PIP__BLOOM_LEVELS]);  // each half the size of the one before; how many
static pip__pipeline pip__gpu_compute_pipeline(const uint32_t* spirv, size_t bytes);
static pip__pipeline pip__gpu_graphics_pipeline(const uint32_t* vertex, size_t vertex_bytes, const uint32_t* fragment, size_t fragment_bytes, pip__pass pass,
                                              pip__look look = PIP__LOOK_SOLID, bool extras = false);    // these two are also constants 0 and 1 of the fragment shader, which may be null in PIP__PASS_SHADOW

static void     pip__gpu_destroy_pipeline(pip__pipeline& pipeline);                         // the GPU must be done with it

// ---- commands, recorded into the current frame ----
static void pip__gpu_fill(const pip__buffer& b, const void* data, uint32_t bytes);     // small: 64 KB at most
static void pip__gpu_copy(const pip__buffer& from, const pip__buffer& to, uint64_t bytes);
static void pip__gpu_copy_to_texture(const pip__buffer& from, uint32_t texture, uint32_t texel_bytes, uint32_t top, uint32_t rows);      // the buffer holds the whole picture
// Rays: only when pip__gpu_has_rays. Shapes are kept until freed; a world is built again each frame, one per slot.
static bool     pip__gpu_has_rays();
static void     pip__gpu_build_ray_shapes(std::vector<pip__ray_build>& builds, pip__buffer& scratch);      // scratch: of this slot
static void     pip__gpu_free_ray_shape(const pip__ray_shape& shape);                  // the GPU must be done with it; an empty one is ignored
static uint64_t pip__gpu_build_ray_world(pip__ray_world& world, const std::vector<pip__ray_place>& places);       // the address for shaders
static void     pip__gpu_free_ray_world(pip__ray_world& world);                        // the GPU must be done with it
static void pip__gpu_sync(uint32_t written_by, uint32_t used_by);                      // pip__use flags
static void pip__gpu_dispatch(pip__pipeline pipeline, uint64_t address, uint32_t groups, uint32_t first = 0);      // `first` is for the shader
static void pip__gpu_begin_pass(uint32_t window, pip__pass pass);
static void pip__gpu_pause_scene_pass(uint32_t window);                                // compute shaders can read its depth until
static void pip__gpu_resume_scene_pass(uint32_t window);                               // ...it goes on where it was
static void pip__gpu_go_see_through(uint32_t window);                                  // inside PIP__PASS_SCENE: from here on shaders can read its depth, and nothing may write it
static void pip__gpu_read_scene_depth(uint32_t window, bool was_see_through);          // after pip__gpu_end_scene_pass: compute shaders can read the depth
static void pip__gpu_end_scene_pass(uint32_t window);                                  // from here on shaders can read its colour
static void pip__gpu_begin_texture_pass(uint32_t texture, bool keep);                  // keep: draw over what it holds
static void pip__gpu_end_texture_pass(uint32_t texture);
static void pip__gpu_begin_shadow_pass(uint32_t depth_texture, int size, bool keep);   // keep: start from what it holds, else clear it
static void pip__gpu_clear_depth(int x, int y, int width, int height);                 // part of the target, inside a pass
static void pip__gpu_end_shadow_pass(uint32_t depth_texture);                          // from here on shaders can read it
static void pip__gpu_begin_reflection_pass(uint32_t window);                           // after pip__gpu_reflection_texture
static void pip__gpu_end_reflection_pass(uint32_t window);
static void pip__gpu_viewport(int x, int y, int width, int height);                    // a pass starts with all of its target
static void pip__gpu_scissor(int x, int y, int width, int height);                     // nothing outside is touched; pip__gpu_viewport resets it
static void pip__gpu_draw(pip__pipeline pipeline, uint64_t address, uint32_t vertices, uint32_t instances = 1, uint32_t first = 0);      // both faces; `first` is for the shader
// Runs up to `max_count` pip__draw_commands starting at commands[first]; how many is a uint32_t in `counts`.
static void pip__gpu_draw_commands(pip__pipeline pipeline, uint64_t address, const pip__buffer& indices, const pip__buffer& commands, uint64_t first,
                                   const pip__buffer& counts, uint64_t count_offset, uint32_t max_count, pip__faces faces);
// The same for a fixed number of them, and in order: for things that are see-through.
static void pip__gpu_draw_in_order(pip__pipeline pipeline, uint64_t address, const pip__buffer& indices, const pip__buffer& commands, uint64_t first, uint32_t count);
static void pip__gpu_end_pass();

// ---- shared by the modules above ----
static bool pip__need_init(const char* function) {
    if (!pip__gpu_ready()) pip__error("%s was called before pip_init", function);
    return pip__gpu_ready();
}
static bool pip__need_frame(const char* function) {
    if (!pip__gpu_recording()) pip__error("%s was called outside the loop: call it after pip_frame() returned true", function);
    return pip__gpu_recording();
}

#endif // PIP_BACKEND_IMPL
