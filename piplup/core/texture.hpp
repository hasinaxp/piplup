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

pip_texture pip_make_texture(const void* rgba, int width, int height, const pip_texture_options& options) {
    if (!pip__need_init("pip_make_texture")) return {};
    if (!rgba || width <= 0 || height <= 0 || width > 16384 || height > 16384) {
        pip__error("pip_make_texture needs pixels and a size from 1 to 16384 (got %dx%d)", width, height);
        return {};
    }
    uint32_t id = pip__gpu_create_texture(rgba, width, height, { .srgb = !options.linear, .mipmaps = true,
                                                                 .pixelated = options.pixelated, .clamp = options.clamp });
    return id ? pip_texture{ pip__texture_slots.handle(id), width, height } : pip_texture{};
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
