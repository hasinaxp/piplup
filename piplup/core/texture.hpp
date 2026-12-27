// piplup - textures. All of them live in one table the shaders index by id, so drawing with
// a different texture costs nothing.
#ifndef PIP_TEXTURE_HPP
#define PIP_TEXTURE_HPP
#include "../loader/png_loader.hpp"

struct pip_texture { uint32_t id; int width, height; };     // id 0 = none, draws as plain white

struct pip_texture_options {
    bool pixelated = false;     // hard-edged pixels (pixel art) instead of smooth
    bool clamp     = false;     // stretch the border outward instead of repeating
    bool linear    = false;     // the values are data (normals, roughness), not sRGB colours
    bool compress  = false;     // a quarter of the memory, and faster to draw, but a little less exact (BC7). For photos and
                                // painted surfaces of 512 pixels and up; not for pixel art. Slow the first time, then cached
};

pip_texture pip_load_texture(const char* png_path, const pip_texture_options& options = {});   // {} on failure
pip_texture pip_make_texture(const void* rgba, int width, int height, const pip_texture_options& options = {});
void        pip_free_texture(pip_texture texture);      // materials that use it go on without it

#endif // PIP_TEXTURE_HPP

// ============================================================================
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_TEXTURE_IMPL)
#define PIP_TEXTURE_IMPL

static pip__slots pip__texture_slots;       // the numbers come from the backend

// What shaders know a texture by. 0, plain white, for none and for one that is gone.
static uint32_t pip__texture_index(const char* function, pip_texture texture) {
    if (pip__texture_slots.holds(texture.id)) return pip__slots::index(texture.id);
    if (texture.id) pip__error("%s: that texture was freed, or never made", function);
    return 0;
}

// A texture as far as it can be worked out without the GPU.
struct pip__baked_texture {
    std::vector<uint8_t> bytes;             // empty = there is none
    int width = 0, height = 0, levels = 0;  // levels 0 = plain pixels
    pip_texture_options options;
};

// Fills in the rest of `out` from the cache.
static bool pip__find_compressed(uint64_t key, pip__baked_texture& out) {
    pip__blob blob;
    std::vector<int> size;
    if (!pip__load_cached(key, blob) || !blob.get(size) || size.size() != 3 || !blob.get(out.bytes)) return false;
    out.width = size[0]; out.height = size[1]; out.levels = size[2];
    return true;
}
static uint64_t pip__compressed_key(const void* data, size_t bytes, const pip_texture_options& options) { return pip__hash(data, bytes, options.linear ? 71 : 70); }
static void pip__compress(const void* rgba, uint64_t key, pip__baked_texture& out) {
    out.bytes = pip__bc7_levels((const uint8_t*)rgba, out.width, out.height, !out.options.linear, out.levels);
    pip__blob blob;
    blob.put(std::vector<int>{ out.width, out.height, out.levels });
    blob.put(out.bytes);
    pip__save_cached(key, blob);
}

// From a PNG in memory. Runs on any thread. An unreadable one is reported and gives no bytes.
static pip__baked_texture pip__bake_texture(const std::vector<uint8_t>& png, const pip_texture_options& options) {
    pip__baked_texture out;
    out.options = options;
    const bool compress = options.compress && pip__gpu_can_compress();
    uint64_t key = compress ? pip__compressed_key(png.data(), png.size(), options) : 0;
    if (compress && pip__find_compressed(key, out)) return out;
    pip_image image = pip_load_image_memory(png.data(), png.size());
    if (!image.pixels) return out;
    out.width = image.width;
    out.height = image.height;
    if (compress) pip__compress(image.pixels, key, out);
    else out.bytes.assign(image.pixels, image.pixels + (size_t)image.width * image.height * 4);
    pip_free_image(image);
    return out;
}

static pip_texture pip__upload_texture(const void* bytes, int width, int height, int levels, const pip_texture_options& options) {
    pip__texture_format format = { .srgb = !options.linear, .mipmaps = true, .pixelated = options.pixelated, .clamp = options.clamp };
    uint32_t id = levels ? pip__gpu_create_bc7_texture(bytes, width, height, levels, format) : pip__gpu_create_texture(bytes, width, height, format);
    return id ? pip_texture{ pip__texture_slots.handle(id), width, height } : pip_texture{};
}

pip_texture pip_make_texture(const void* rgba, int width, int height, const pip_texture_options& options) {
    if (!pip__need_init("pip_make_texture")) return {};
    if (!rgba || width <= 0 || height <= 0 || width > 16384 || height > 16384) {
        pip__error("pip_make_texture needs pixels and a size from 1 to 16384 (got %dx%d)", width, height);
        return {};
    }
    if (!options.compress || !pip__gpu_can_compress()) return pip__upload_texture(rgba, width, height, 0, options);
    pip__baked_texture baked = { .width = width, .height = height, .options = options };
    size_t bytes = (size_t)width * height * 4;
    uint64_t key = pip__hash(&width, sizeof width, pip__compressed_key(rgba, bytes, options));
    if (!pip__find_compressed(key, baked)) pip__compress(rgba, key, baked);
    return pip__upload_texture(baked.bytes.data(), width, height, baked.levels, options);
}

pip_texture pip_load_texture(const char* path, const pip_texture_options& options) {
    if (!pip__need_init("pip_load_texture")) return {};
    pip_image image = pip_load_image(path);
    if (!image.pixels) return {};
    pip_texture texture = pip_make_texture(image.pixels, image.width, image.height, options);
    pip_free_image(image);
    return texture;
}

#endif // PIP_TEXTURE_IMPL
