// piplup - 2D: shapes, images and text over the 3D picture. From pix's batch, redone as one kind
// of quad whose edges the shader computes: everything is smooth, and the whole layer is one draw.
#ifndef PIP_DRAW2D_HPP
#define PIP_DRAW2D_HPP
#include "font.hpp"
#include "texture.hpp"

struct pip_rect { float x, y, w, h; };      // top-left corner and size

struct pip_rect_style {
    float radius    = 0;                    // rounded corners
    float thickness = 0;                    // above 0: only an outline this wide, inside the edge
    float rotation  = 0;                    // radians, clockwise, about the centre
};

struct pip_image_style {
    pip_rect  source   = {};                // part of the texture in pixels; left out = all of it
    pip_color tint     = PIP_WHITE;
    float     radius   = 0;
    float     rotation = 0;
};

// Pixels from the top-left, y down. Later calls cover earlier ones. 2D always lands on top of the
// 3D picture, whether it is queued before or after pip_render.
void pip_draw_rect(pip_rect rect, pip_color color, const pip_rect_style& style = {});
void pip_draw_circle(vec2 center, float radius, pip_color color, float thickness = 0);
void pip_draw_line(vec2 a, vec2 b, float thickness, pip_color color);       // rounded ends
void pip_draw_image(pip_texture texture, pip_rect rect, const pip_image_style& style = {});

// UTF-8, \n starts a new line. x, y is the top-left; size is the height of a line of letters.
void pip_draw_text(const char* text, float x, float y, float size, pip_color color, pip_font font = {});
void pip_draw_textf(float x, float y, float size, pip_color color, const char* format, ...);     // like printf
vec2 pip_measure_text(const char* text, float size, pip_font font = {});

#endif // PIP_DRAW2D_HPP

// ============================================================================
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_DRAW2D_IMPL)
#define PIP_DRAW2D_IMPL

#include "../shaders/shaders.hpp"

// mirrors shaders/draw2d.vert
struct pip__gpu_quad {
    vec2 center, half_size, axis;       // axis = the rotated x direction
    float radius, thickness;            // for a letter, thickness is the width of the distance range in pixels
    vec4 uv;                            // left, top, right, bottom
    uint32_t color, texture, is_letter, pad;    // is_letter 2: the picture of a transparent window
};
static_assert(sizeof(pip__gpu_quad) == 64, "layout must match shaders/draw2d.vert");

struct pip__layer {                     // one window's 2D
    std::vector<pip__gpu_quad> quads;   // queued this frame
    pip__buffer uploads[PIP__FRAMES];
};
static struct {
    pip__pipeline pipeline;
    std::vector<pip__layer> layers;     // index = window id
    uint32_t atlas;                     // texture id, made when the first letter is drawn
} pip__2d;

static void pip__create_2d() {
    pip__2d.pipeline = pip__gpu_graphics_pipeline(pip__draw2d_vert, sizeof pip__draw2d_vert, pip__draw2d_frag, sizeof pip__draw2d_frag, PIP__PASS_OVERLAY);
}

static void pip__free_layer(pip__layer& layer) {
    for (auto& buffer : layer.uploads) pip__gpu_destroy_buffer(buffer);
    layer = {};
}

static void pip__push_quad(vec2 center, vec2 size, float rotation, float radius, float thickness, pip_color c, pip__gpu_quad extra = {}) {
    extra.center = center;
    extra.half_size = { fabsf(size.x) / 2, fabsf(size.y) / 2 };
    extra.axis = { cosf(rotation), sinf(rotation) };
    extra.radius = std::min(radius, std::min(extra.half_size.x, extra.half_size.y));
    extra.thickness = thickness;
    extra.color = c.r | c.g << 8 | c.b << 16 | (uint32_t)c.a << 24;
    pip__2d.layers[pip__current].quads.push_back(extra);
}

void pip_draw_rect(pip_rect r, pip_color color, const pip_rect_style& style) {
    if (!pip__need_frame("pip_draw_rect")) return;
    pip__push_quad({ r.x + r.w / 2, r.y + r.h / 2 }, { r.w, r.h }, style.rotation, style.radius, style.thickness, color);
}

void pip_draw_circle(vec2 center, float radius, pip_color color, float thickness) {
    if (!pip__need_frame("pip_draw_circle")) return;
    pip__push_quad(center, { radius * 2, radius * 2 }, 0, radius, thickness, color);
}

void pip_draw_line(vec2 a, vec2 b, float thickness, pip_color color) {
    if (!pip__need_frame("pip_draw_line")) return;
    float dx = b.x - a.x, dy = b.y - a.y;
    pip__push_quad({ (a.x + b.x) / 2, (a.y + b.y) / 2 }, { sqrtf(dx * dx + dy * dy) + thickness, thickness },
                   atan2f(dy, dx), thickness / 2, 0, color);
}

void pip_draw_image(pip_texture texture, pip_rect r, const pip_image_style& style) {
    if (!pip__need_frame("pip_draw_image")) return;
    if (!texture.id || !pip__texture_slots.holds(texture.id)) { pip__error("pip_draw_image: invalid texture: did loading it fail, or was it freed?"); return; }
    uint32_t kind = 0;
    for (const pip__window& w : pip__windows) if (w.picture == pip__slots::index(texture.id) && w.transparent) kind = 2;
    if (pip__windows[pip__current].picture == pip__slots::index(texture.id)) { pip__error("pip_draw_image: a window cannot draw its own picture into itself"); return; }
    pip_rect s = style.source;
    if (!s.w || !s.h) s = { 0, 0, (float)texture.width, (float)texture.height };
    float w = (float)texture.width, h = (float)texture.height;
    pip__push_quad({ r.x + r.w / 2, r.y + r.h / 2 }, { r.w, r.h }, style.rotation, style.radius, 0, style.tint,
                   { .uv = { s.x / w, s.y / h, (s.x + s.w) / w, (s.y + s.h) / h }, .texture = pip__slots::index(texture.id), .is_letter = kind });
}

// Calls each(glyph, pen) for every character; returns the size of the whole text. Atlas pixels.
template <typename Each>
static vec2 pip__layout_text(pip__font_file& font, const char* text, Each each) {
    vec2 pen = { 0, font.ascent }, size = { 0, PIP__GLYPH_SIZE };
    while (*text) {
        uint32_t character = pip__next_character(text);
        if (character == '\n') { pen = { 0, pen.y + font.line_height }; size.y += font.line_height; continue; }
        if (character < 32) continue;
        const pip__glyph& glyph = pip__get_glyph(font, character);
        each(glyph, pen);
        pen.x += glyph.advance;
        size.x = std::max(size.x, pen.x);
    }
    return size;
}

static pip__font_file* pip__find_font(const char* function, pip_font font) {
    pip__start_fonts();
    if (font.id < pip__fonts.files.size()) return &pip__fonts.files[font.id];
    pip__error("%s: that font was never loaded", function);
    return nullptr;
}

void pip_draw_text(const char* text, float x, float y, float size, pip_color color, pip_font font) {
    if (!pip__need_frame("pip_draw_text")) return;
    pip__font_file* file = pip__find_font("pip_draw_text", font);
    if (!file) return;
    float scale = size / PIP__GLYPH_SIZE, texel = 1.0f / PIP__ATLAS_SIZE;
    pip__layout_text(*file, text, [&](const pip__glyph& g, vec2 pen) {
        if (!g.width) return;
        vec2 extent = { g.width * scale, g.height * scale };
        pip__push_quad({ x + (pen.x + g.left) * scale + extent.x / 2, y + (pen.y + g.top) * scale + extent.y / 2 }, extent, 0, 0,
                       2 * PIP__GLYPH_SPREAD * scale, color,
                       { .uv = { g.x * texel, g.y * texel, (g.x + g.width) * texel, (g.y + g.height) * texel }, .is_letter = 1 });
    });
}

void pip_draw_textf(float x, float y, float size, pip_color color, const char* format, ...) {
    char text[2048];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    va_end(args);
    pip_draw_text(text, x, y, size, color);
}

vec2 pip_measure_text(const char* text, float size, pip_font font) {
    pip__font_file* file = pip__find_font("pip_measure_text", font);
    if (!file) return {};
    vec2 extent = pip__layout_text(*file, text, [](const pip__glyph&, vec2) {});
    return { extent.x * size / PIP__GLYPH_SIZE, extent.y * size / PIP__GLYPH_SIZE };
}

// Draws everything queued onto the window's finished picture. Called once, at the end of the frame.
static void pip__flush_2d(uint32_t window) {
    pip__layer& layer = pip__2d.layers[window];
    if (layer.quads.empty()) return;
    if (!pip__gpu_window_active(window)) { layer.quads.clear(); return; }
    auto& fonts = pip__fonts;
    if (fonts.dirty_bottom > fonts.dirty_top) {
        if (!pip__2d.atlas) pip__2d.atlas = pip__gpu_create_texture(fonts.atlas.data(), PIP__ATLAS_SIZE, PIP__ATLAS_SIZE, { .one_channel = true, .clamp = true });
        else pip__gpu_update_texture_rows(pip__2d.atlas, fonts.atlas.data(), PIP__ATLAS_SIZE, fonts.dirty_top, fonts.dirty_bottom - fonts.dirty_top);
        fonts.dirty_top = PIP__ATLAS_SIZE;
        fonts.dirty_bottom = 0;
    }
    for (auto& quad : layer.quads) if (quad.is_letter == 1) quad.texture = pip__2d.atlas;

    int width = 0, height = 0;
    pip__gpu_window_size(window, &width, &height);
    float screen[4] = { (float)width, (float)height };
    size_t bytes = layer.quads.size() * sizeof(pip__gpu_quad);
    pip__buffer& upload = layer.uploads[pip__gpu_slot()];
    pip__gpu_reserve(upload, sizeof screen + bytes, PIP__CPU_WRITES);
    memcpy(upload.mapped, screen, sizeof screen);
    memcpy((char*)upload.mapped + sizeof screen, layer.quads.data(), bytes);

    pip__gpu_begin_pass(window, PIP__PASS_OVERLAY);
    pip__gpu_draw(pip__2d.pipeline, upload.address, 6, (uint32_t)layer.quads.size());
    pip__gpu_end_pass();
    layer.quads.clear();
}

#endif // PIP_DRAW2D_IMPL
