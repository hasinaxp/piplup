// piplup - the GPU-driven 3D renderer: cull clusters, draw the survivors, light them.
#ifndef PIP_RENDERER_HPP
#define PIP_RENDERER_HPP
#include "mesh.hpp"
#include "../loader/png_writer.hpp"

struct pip_draw_desc {
    pip_mesh     mesh      = {};
    pip_material material  = {};            // left out = plain white
    mat4         transform = mat4_identity();
    pip_color    tint      = PIP_WHITE;     // multiplies the material's colour; alpha below 255 fades the whole thing out
    vec4         custom    = {};            // for a shader of your own: numbers of this one thing, like how far it has dissolved
};

struct pip_light {
    vec3  position = {};
    float radius   = 10;                    // metres; exactly no light beyond this
    vec3  color    = { 10, 10, 10 };        // linear, intensity included; falls off with distance squared
    vec3  direction = {};                   // left out = shines all round, like a bulb; else a spotlight that points here
    float angle    = 0.8f;                  // of a spotlight, radians from edge to edge, below PI
    float softness = 0.3f;                  // how much of the spot is soft edge: 0 = cut off sharply, 1 = fades from the middle
    // Things block it. There is room for 16 spotlights or 10 bulbs with shadows at once (a bulb looks six ways); when
    // there are more, those nearest to the camera get them. Those that light nothing in view take no room.
    bool  shadows  = false;
};

struct pip_camera {
    vec3  position   = {};
    vec3  direction  = { 0, 0, -1 };
    vec3  up         = { 0, 1, 0 };
    float fovy       = PIP_PI / 3;          // vertical field of view
    float near_plane = 0.05f;               // there is no far plane: nothing distant is cut off
    // Above 0: no perspective, for isometric, strategy and side-on games. This many metres fit in the height of the
    // picture, and fovy is not used. Distance changes no sizes, but only what is within 10 km ahead is drawn.
    float orthographic = 0;
};
static inline pip_camera pip_look_at(vec3 position, vec3 target) {
    return { .position = position, .direction = v3sub(target, position) };
}

// Between the world and the window in use. Pixels are those of the 2D calls and of pip_mouse_position.
struct pip_ray { vec3 origin, direction; };                             // direction has length 1
vec3    pip_world_to_screen(const pip_camera& camera, vec3 point);      // x, y in pixels; z = metres ahead, below 0 = behind the camera
pip_ray pip_screen_to_ray(const pip_camera& camera, vec2 pixel);        // everything under that pixel: for picking with the mouse

// Colour grading: applied to the whole 3D picture, not to what is drawn on top. These defaults change nothing.
struct pip_grade {
    float warmth     = 0;                   // -1 cold and blue ... 1 warm and orange
    float magenta    = 0;                   // -1 green ... 1 magenta
    float contrast   = 1;                   // around middle grey; 1.2 is already strong
    float saturation = 1;                   // 0 = black and white
    // The three wheels of a grading program, per channel: result = (colour * highlights + shadows) ^ (1 / midtones)
    vec3  shadows    = { 0, 0, 0 };         // try 0.02
    vec3  midtones   = { 1, 1, 1 };         // try 1.1
    vec3  highlights = { 1, 1, 1 };         // try 1.1
    pip_texture lut  = {};                  // from pip_load_lut; comes last
};

// To grade in a painting program: take a screenshot, change its colours there until you like them, make the same changes
// to the picture that pip_save_neutral_lut writes, and load that. Only what treats every pixel alike carries over:
// curves, levels, hue; not blur or brushes.
bool        pip_save_neutral_lut(const char* png_path);
pip_texture pip_load_lut(const char* png_path);     // N * N by N pixels; the neutral one has N = 32

// Sun, sky and exposure. Edit in place through pip_env(); applies from the next pip_render.
struct pip_environment {
    vec3  to_sun      = { 0.4f, 0.8f, 0.45f };      // points towards the sun
    vec3  sun_color   = { 3.4f, 3.1f, 2.7f };       // these four are linear light
    vec3  sky_zenith  = { 0.12f, 0.28f, 0.62f };
    vec3  sky_horizon = { 0.60f, 0.72f, 0.85f };
    vec3  sky_ground  = { 0.16f, 0.15f, 0.14f };
    float exposure    = 0.9f;
    pip_grade grade   = {};
    float bloom       = 0;                          // glow around what is very bright: 0.05 is natural, 0.2 strong
    float lod_error   = 1;                          // pixels that simplified meshes may be off by: 0 = full detail, 2 = faster
    // These start switched off.
    // Ambient occlusion: creases and the ground below things get darker, where less of the sky reaches. This is how many
    // metres that reaches; 0.5 to 2 for people and rooms. Seen from the camera only: what is off screen blocks nothing.
    float occlusion_radius = 0;
    // Global illumination: light that bounces off things lights others, and closed rooms are as dark as they should be.
    // Works in a box around the camera, this many metres to each side and half as far up and down; beyond that the sky
    // lights everything. It is found at points distance / 15 apart, so walls much thinner than that may leak a little:
    // 10 to 20 for rooms and streets, more for landscapes. Any .emissive material gives light. Needs a GPU with ray tracing;
    // others ignore it (occlusion_radius works everywhere). Animated models are lit by it but give and block none, what is
    // see-through lets all light by, and shaders of your own count with the plain colours of their material.
    float bounce_distance = 0;
    float shadow_distance = 0;                      // metres from the camera that get sun shadows; shorter = sharper
    float fog_density = 0;                          // per metre at y = 0; clear mountain air is about 0.0001, mist 0.01
    float fog_height  = 400;                        // metres up at which the fog has thinned to about a third
    float clouds      = 0;                          // share of the sky covered, 0 to 1
    // shortcut: one mirror plane per window, since each one draws the scene again; more need a list here
    float mirror_height = 0;                        // the height (y) at which .mirror materials lie
};

enum pip_view {
    PIP_VIEW_SHADED,
    PIP_VIEW_CLUSTERS,      // each cluster in its own colour
    PIP_VIEW_NORMALS,
};

struct pip_stats {
    uint32_t instances;             // the counts and gpu_ms are from two frames ago
    uint32_t clusters;              // before culling, at all levels of detail
    uint32_t clusters_drawn;
    uint32_t triangles_drawn;
    uint32_t shadow_triangles;      // drawn into the shadow maps that frame, on top of triangles_drawn
    uint32_t mirror_triangles;      // drawn into the reflection, likewise
    float    gpu_ms;                // time the GPU spent on a frame
    float    cull_ms, bounce_ms, shadow_ms, mirror_ms, scene_ms;      // where gpu_ms went, for this window
    float    cpu_ms;                // time the last pip_render took on the CPU
};

void pip_draw(const pip_draw_desc& draw);
void pip_draw_many(pip_mesh mesh, pip_material material, const mat4* transforms, uint32_t count);
void pip_add_light(const pip_light& light);
void pip_render(const pip_camera& camera);
pip_environment& pip_env();

// ---- measuring and debugging ----
pip_stats pip_get_stats();
void pip_set_view(pip_view view);
void pip_set_culling(bool enabled);     // on by default; the picture must look the same either way

#endif // PIP_RENDERER_HPP

// ============================================================================
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_RENDERER_IMPL)
#define PIP_RENDERER_IMPL

#define PIP__CASCADES 4
#define PIP__CASCADE_SIZE 2048  // the four share one square map of twice this
enum { PIP__VIEW_CAMERA, PIP__VIEW_CASCADES, PIP__VIEW_MIRROR = PIP__VIEW_CASCADES + PIP__CASCADES,
       PIP__VIEW_AGAIN,         // the camera once more, for what looked hidden at first
       PIP__VIEW_COUNT };
#define PIP__OCCLUSION_CLUSTERS 8192     // with fewer than this, finding the hidden ones costs more than drawing them
#define PIP__MAX_LIGHTS 1024    // each is a bit in every cell of the light grid
#define PIP__LIGHT_CELLS (16 * 9 * 24)
#define PIP__LIGHT_TILES 64     // the shadow map of the lights is cut into 8 x 8 tiles of 512: a bulb takes 6, a spotlight a square of 4

#define PIP__LISTS (PIP__MAX_SHADERS * PIP__FACES_COUNT)     // of commands: for each shader one by pip__faces

// mirrors shaders/common.glsl
struct pip__gpu_instance { mat4 transform; uint32_t tint_rg, tint_ba, first_bone, flags; uint32_t first_cluster, skin_offset, first_candidate, material; vec4 custom; };
#define PIP__INSTANCE_LIST_SHIFT 8
#define PIP__INSTANCE_SEE_THROUGH 1u
#define PIP__INSTANCE_BACKS 2u
struct pip__gpu_particle { vec3 position; float size; vec4 color; float turn; uint32_t texture_id; float additive, lit; };
struct pip__gpu_light    { vec3 position; float radius; vec3 color; uint32_t shadow; vec3 direction; float cone_scale; float cone_offset, texel, pad[2]; };
struct pip__gpu_light_shadow { mat4 place; vec4 area; };
struct pip__gpu_counts { uint32_t draws[PIP__LISTS], triangles, see_through, pad[2]; };       // one per PIP__VIEW_
struct pip__gpu_scene {
    mat4 view_proj;
    vec4 planes[5];
    vec4 camera, ray_right, ray_up, ray_forward, to_sun, sun_color, sky_zenith, sky_horizon, sky_ground;
    uint32_t instance_count, candidate_count, light_count, debug_view;
    float exposure; uint32_t culling; float min_radius; uint32_t shadow_map;
    uint64_t vertices, indices, clusters, instances, materials, lights, commands, counts, skins, joints, bones, particles;
    mat4 shadow[PIP__CASCADES];
    float shadow_texel[PIP__CASCADES];      // metres
    float fog_density, fog_height, clouds;
    uint32_t mirror_map;                    // the reflection to read
    mat4 mirror;                            // where in it a point is
    float mirror_height; uint32_t in_mirror;     // in_mirror: this view is the one drawing the reflection
    float near_plane; uint32_t screen, screen_depth;    // textures: the scene's picture and depth
    float ortho_range, time; uint32_t transparent;
    uint32_t first_command[PIP__LISTS];
    vec4 mirror_part;                       // the corners of the part of the reflection that is drawn, 0 to 1
    vec4 balance, shadows, midtones, highlights;    // from pip_grade; balance.w = contrast, shadows.w = saturation
    uint32_t lut, lut_size, bloom_map; float bloom;
    vec4 shadow_hole;                       // for a shadow map: middle and half size of what it leaves out, and 1 / its radius
    mat4 old_view_proj;                     // of the frame the pyramid was made from, until it is made again
    uint64_t pyramid, hidden;               // see shaders/pyramid.comp and cull.comp
    uint32_t width, height, occlusion; float lod_scale;
    uint64_t light_shadows, light_grid;
    uint32_t light_shadow_map, light_words;
    float occlusion_radius, pixels_per_metre;
    uint64_t open_sky;                      // see shaders/occlusion.comp
    uint32_t has_open_sky, has_probes;
    int32_t  probe_start[4];                // global illumination: see shaders/probes.glsl
    float probe_spacing; uint32_t probe_frame, probes_are_new, probe_light;
    uint32_t probe_distance, pad;
    uint64_t ray_world, probes, probe_rays, probe_light_texels, probe_distance_texels, ray_indices;
    uint32_t pad2[2];
};
enum { PIP__OCCLUSION_OFF, PIP__OCCLUSION_FIRST, PIP__OCCLUSION_AGAIN };        // pip__gpu_scene.occlusion
static_assert(sizeof(pip_vertex) == 32 && sizeof(pip__gpu_cluster) == 96 && sizeof(pip__gpu_instance) == 112 &&
              sizeof(pip__gpu_material) == 128 && sizeof(pip__gpu_particle) == 48 && sizeof(pip__gpu_light) == 64 && sizeof(pip__gpu_light_shadow) == 80 && sizeof(pip__gpu_scene) == 1408,
              "layout must match shaders/common.glsl");

// One per window and frame in flight.
struct pip__scene_buffers {
    pip__buffer upload;                     // scene, instances, bones, materials, lights, particles
    pip__buffer commands;                   // a pip__draw_command for every cluster that survived culling
    pip__buffer counts;                     // how many
    pip__buffer light_grid;                 // for the camera, then for the mirror
    pip__buffer hidden;                     // how many clusters looked hidden, then which
    pip__buffer readback;                   // copy of `counts`, for the stats
    pip_stats   stats;
    uint32_t    light_views;                // how many shadow maps of lights are in `counts`, after the PIP__VIEW_ ones
    bool        rendered;
};

// mirrors shaders/probes.glsl and bounce.comp
#define PIP__PROBES_X 32            // and as many in z
#define PIP__PROBES_Y 16
#define PIP__PROBE_COUNT (PIP__PROBES_X * PIP__PROBES_Y * PIP__PROBES_X)
#define PIP__PROBE_RAYS 128
#define PIP__PROBES_ACROSS 256      // in the textures
#define PIP__PROBES_DOWN 64

struct pip__probe_grid {
    pip__buffer state, rays, light_texels, distance_texels;
    uint32_t light, distance;       // the same texels as textures, to be read smoothly
    float spacing;
    int start[3];
    uint32_t frame;
    pip__ray_world worlds[PIP__FRAMES];
    pip__buffer scratch[PIP__FRAMES];
};

// What has been queued for one window this frame.
struct pip__scene {
    std::vector<pip__gpu_instance> instances;
    struct shape { vec3 low, high; float reach; uint32_t clusters, mesh; };
    std::vector<shape> shapes;              // of each solid instance; its mesh may be another by the time it is drawn
    std::vector<pip__gpu_light> lights;
    std::vector<pip_light> lamps;           // the same, as they were given
    std::vector<mat4> bones;                // of every animated instance; number 0 is not used, it means "no bones"
    std::vector<pip__gpu_particle> particles;
    // Drawn after the rest, from far to near: either a mesh or a cloud of particles.
    struct blended { vec3 center; float away; pip__gpu_instance instance; uint32_t clusters, first_particle, particle_count, shader; };
    std::vector<blended> see_through;
    uint64_t candidates;                    // clusters queued, all kinds together
    uint64_t solid;                         // ...without those in see_through
    uint64_t clusters[PIP__LISTS];          // the same, by list
    struct placed { mat4 transform; uint32_t mesh; };
    std::vector<placed> mirrors;            // those with a .mirror material
    bool rendered;
    float cpu_ms;
    struct { pip__buffer buffer; int width, height; mat4 view_proj; bool valid; } pyramid;      // the depth of the frame before
    struct { pip__buffer buffer; int width, height; mat4 view_proj; bool valid; } open_sky;     // the ambient occlusion of the frame before
    pip__probe_grid probes;
    bool probes_filled;                     // the frame before
    pip__scene_buffers frames[PIP__FRAMES];

    pip__scene_buffers& frame() { return frames[pip__gpu_slot()]; }
    void clear() { instances.clear(); shapes.clear(); lights.clear(); lamps.clear(); bones.clear(); particles.clear(); see_through.clear(); candidates = solid = 0; for (auto& c : clusters) c = 0; mirrors.clear(); }
};

// What one shadow map holds, in metres along the sun's right, up and forward directions.
struct pip__cascade { float x, y, z, radius, hole_x, hole_y, hole; };

static struct {
    pip__pipeline cull, pyramid, lights, open_sky, bounce, sky, mirror_sky, particle, mirror_particle, grade, bloom_down, bloom_up;    // those for meshes are in pip__shaders
    float time;
    struct { bool valid; uint32_t window; vec3 sun; pip__cascade cascades[PIP__CASCADES]; } shadows;      // what shadow_map holds
    uint32_t light_shadow_map;              // the same for lights
    uint32_t shadow_map;                    // made when shadows are first used
    std::vector<pip__scene> scenes;         // index = window id
    pip_environment environment;
    pip_view view;
    bool culling = true;
} pip__r3d;

static pip__scene& pip__current_scene() { return pip__r3d.scenes[pip__current]; }

static void pip__create_renderer() {
    pip__r3d.cull = pip__gpu_compute_pipeline(pip__cull_comp, sizeof pip__cull_comp);
    pip__r3d.pyramid = pip__gpu_compute_pipeline(pip__pyramid_comp, sizeof pip__pyramid_comp);
    pip__r3d.lights = pip__gpu_compute_pipeline(pip__lights_comp, sizeof pip__lights_comp);
    pip__r3d.open_sky = pip__gpu_compute_pipeline(pip__occlusion_comp, sizeof pip__occlusion_comp);
    if (pip__gpu_has_rays()) pip__r3d.bounce = pip__gpu_compute_pipeline(pip__bounce_comp, sizeof pip__bounce_comp);
    pip__shaders[0].make();
    pip__r3d.particle = pip__gpu_graphics_pipeline(pip__particle_vert, sizeof pip__particle_vert, pip__particle_frag, sizeof pip__particle_frag, PIP__PASS_SCENE, PIP__LOOK_SEE_THROUGH);
    pip__r3d.bloom_down = pip__gpu_graphics_pipeline(pip__sky_vert, sizeof pip__sky_vert, pip__bloom_down_frag, sizeof pip__bloom_down_frag, PIP__PASS_TEXTURE);
    pip__r3d.bloom_up = pip__gpu_graphics_pipeline(pip__sky_vert, sizeof pip__sky_vert, pip__bloom_up_frag, sizeof pip__bloom_up_frag, PIP__PASS_TEXTURE, PIP__LOOK_SEE_THROUGH);
    pip__r3d.grade = pip__gpu_graphics_pipeline(pip__sky_vert, sizeof pip__sky_vert, pip__grade_frag, sizeof pip__grade_frag, PIP__PASS_OVERLAY);
    pip__r3d.sky  = pip__gpu_graphics_pipeline(pip__sky_vert, sizeof pip__sky_vert, pip__sky_frag, sizeof pip__sky_frag, PIP__PASS_SCENE);
}

static void pip__free_probes(pip__probe_grid& grid);
static void pip__free_scene(pip__scene& scene) {
    for (auto& f : scene.frames)
        for (auto* buffer : { &f.upload, &f.commands, &f.counts, &f.light_grid, &f.hidden, &f.readback }) pip__gpu_destroy_buffer(*buffer);
    pip__gpu_destroy_buffer(scene.pyramid.buffer);
    pip__gpu_destroy_buffer(scene.open_sky.buffer);
    pip__free_probes(scene.probes);
    scene = {};
}

// Reads back what the GPU counted the last time this frame's buffers were used.
static void pip__start_scene_frame(pip__scene& scene) {
    pip__scene_buffers& f = scene.frame();
    if (f.rendered) {
        auto* draw = (const pip__gpu_counts*)f.readback.mapped;
        f.stats.clusters_drawn = draw->see_through;
        f.stats.triangles_drawn = 0;
        for (int v : { PIP__VIEW_CAMERA, PIP__VIEW_AGAIN }) {
            for (uint32_t draws : draw[v].draws) f.stats.clusters_drawn += draws;
            f.stats.triangles_drawn += draw[v].triangles;
        }
        f.stats.shadow_triangles = 0;
        for (int c = 0; c < PIP__CASCADES; c++) f.stats.shadow_triangles += draw[PIP__VIEW_CASCADES + c].triangles;
        for (uint32_t v = 0; v < f.light_views; v++) f.stats.shadow_triangles += draw[PIP__VIEW_COUNT + v].triangles;
        f.stats.mirror_triangles = draw[PIP__VIEW_MIRROR].triangles;
    } else {
        f.stats = {};
    }
    f.rendered = scene.rendered = false;
}

static pip__faces pip__faces_of(uint32_t material_flags, const mat4& transform) {
    if (material_flags & PIP__CUTOUT) return PIP__FACES_CUTOUT;
    if (material_flags & 1) return PIP__FACES_BOTH;
    const float* m = transform.data;
    bool mirrored = v3dot(v3cross({ m[0], m[1], m[2] }, { m[4], m[5], m[6] }), { m[8], m[9], m[10] }) < 0;
    return mirrored ? PIP__FACES_MIRRORED : PIP__FACES_FRONT;
}
// The list of commands that cull.comp puts it in.
static uint32_t pip__list_of(uint32_t material_flags, const mat4& transform) {
    return (material_flags >> PIP__SHADER_SHIFT) * PIP__FACES_COUNT + pip__faces_of(material_flags, transform);
}

static void pip__queue(const char* function, pip_mesh mesh, pip_material material, const mat4* transforms, uint32_t count, pip_color tint, uint32_t first_bone = 0, vec4 custom = {}) {
    if (!pip__need_frame(function)) return;
    if (!pip__is_mesh(mesh)) { pip__error("%s: invalid mesh: did making it fail, was it freed, or was .mesh left out?", function); return; }
    if (!pip__geo.material_slots.holds(material.id)) { pip__error("%s: that material was freed, or never made", function); return; }
    uint32_t mesh_number = pip__slots::index(mesh.id), material_number = pip__slots::index(material.id);
    pip__scene& scene = pip__current_scene();
    pip__mesh_range range = pip__geo.meshes[mesh_number];
    if (!range.cluster_count) return;       // empty
    uint32_t flags = pip__geo.materials[material_number].flags;
    bool two_sided = flags & 1, see_through = (flags & PIP__SEE_THROUGH) || tint.a < 255;
    // the compute shader runs 128 clusters per group, and 65535 groups are guaranteed
    if (scene.candidates + (uint64_t)range.cluster_count * count * (see_through && two_sided ? 2 : 1) > 65535ull * 128) {
        pip__error("%s: more than 8.3 million clusters queued in one frame, the rest are skipped", function);
        return;
    }
    if (flags & PIP__MIRROR)
        for (uint32_t i = 0; i < count; i++) scene.mirrors.push_back({ transforms[i], mesh_number });
    vec4 linear = pip__linear(tint);
    auto pack = [](float a, float b) { return (uint32_t)(a * 65535 + 0.5f) | (uint32_t)(b * 65535 + 0.5f) << 16; };
    for (uint32_t i = 0; i < count; i++) {
        pip__gpu_instance instance = { transforms[i], pack(linear.x, linear.y), pack(linear.z, linear.w), first_bone, 0, range.first_cluster, range.skin_offset, (uint32_t)scene.solid, material_number, custom };
        if (see_through) {
            vec3 center = mat4_point(transforms[i], v3scale(v3add(range.low, range.high), 0.5f));
            for (uint32_t side : { PIP__INSTANCE_BACKS, 0u }) {     // of a glass one sees the far wall through the near one
                if (side && !two_sided) continue;
                instance.flags = PIP__INSTANCE_SEE_THROUGH | side;
                scene.see_through.push_back({ .center = center, .instance = instance, .clusters = range.cluster_count, .shader = flags >> PIP__SHADER_SHIFT });
                scene.candidates += range.cluster_count;
            }
            continue;
        }
        uint32_t list = pip__list_of(flags, transforms[i]);
        instance.flags = list << PIP__INSTANCE_LIST_SHIFT;
        scene.instances.push_back(instance);
        scene.candidates += range.cluster_count;
        scene.solid += range.cluster_count;
        scene.shapes.push_back({ range.low, range.high, pip__geo.materials[material_number].reach, range.cluster_count, mesh_number });
        scene.clusters[list] += range.cluster_count;
    }
}

// A cloud of particles has one place among all that is see-through; within it, pip_render sorts them.
static void pip__queue_particles(const std::vector<pip__gpu_particle>& particles) {
    if (particles.empty()) return;
    pip__scene& scene = pip__current_scene();
    vec3 sum = {};
    for (auto& p : particles) sum = v3add(sum, p.position);
    scene.see_through.push_back({ .center = v3scale(sum, 1.0f / particles.size()), .first_particle = (uint32_t)scene.particles.size(), .particle_count = (uint32_t)particles.size() });
    scene.particles.insert(scene.particles.end(), particles.begin(), particles.end());
}

void pip_draw(const pip_draw_desc& draw) { pip__queue("pip_draw", draw.mesh, draw.material, &draw.transform, 1, draw.tint, 0, draw.custom); }

void pip_draw_many(pip_mesh mesh, pip_material material, const mat4* transforms, uint32_t count) {
    pip__queue("pip_draw_many", mesh, material, transforms, count, PIP_WHITE);
}

void pip_add_light(const pip_light& light) {
    if (!pip__need_frame("pip_add_light")) return;
    pip__scene& scene = pip__current_scene();
    if (light.radius <= 0) { pip__error("pip_add_light: radius must be above 0"); return; }
    if (scene.lights.size() == PIP__MAX_LIGHTS) { pip__error("more than %d lights in one frame, the rest are skipped", PIP__MAX_LIGHTS); return; }
    pip__gpu_light gpu = { .position = light.position, .radius = light.radius, .color = light.color, .cone_offset = 1 };
    if (v3len(light.direction) > 0) {
        if (light.angle <= 0 || light.angle >= PIP_PI) { pip__error("pip_add_light: the angle of a spotlight must be between 0 and PI radians"); return; }
        float soft = fminf(fmaxf(light.softness, 0.01f), 1), outer = cosf(light.angle / 2), inner = cosf(light.angle / 2 * (1 - soft));
        gpu.direction = v3norm(light.direction);
        gpu.cone_scale = 1 / fmaxf(inner - outer, 1e-4f);
        gpu.cone_offset = -outer * gpu.cone_scale;
    }
    scene.lights.push_back(gpu);
    scene.lamps.push_back(light);
}

bool pip_save_neutral_lut(const char* path) {
    const int n = 32;
    std::vector<uint8_t> rgb;
    for (int g = 0; g < n; g++)
        for (int b = 0; b < n; b++)
            for (int r = 0; r < n; r++) for (int v : { r, g, b }) rgb.push_back((uint8_t)((v * 255 + (n - 1) / 2) / (n - 1)));
    return pip_save_image(path, rgb.data(), n * n, n, 3);
}

pip_texture pip_load_lut(const char* path) {
    pip_texture lut = pip_load_texture(path, { .clamp = true, .linear = true });
    if (!lut.id || (lut.height >= 2 && lut.width == lut.height * lut.height)) return lut;
    pip__error("%s is no colour table: it is %dx%d, and should be N * N wide and N high, like the one from pip_save_neutral_lut", path, lut.width, lut.height);
    return {};
}

static void pip__fill_grade(pip__gpu_scene& scene, const pip_grade& grade) {
    // Plain gains per channel that keep the brightness of grey.
    float warm = fminf(fmaxf(grade.warmth, -1), 1), magenta = fminf(fmaxf(grade.magenta, -1), 1);
    vec3 gain = { powf(1.35f, warm), powf(1.25f, -magenta), powf(1.6f, -warm) };
    gain = v3scale(gain, 1 / v3dot(gain, { 0.2126f, 0.7152f, 0.0722f }));
    scene.balance = { gain.x, gain.y, gain.z, fmaxf(grade.contrast, 0) };
    scene.shadows = { grade.shadows.x, grade.shadows.y, grade.shadows.z, fmaxf(grade.saturation, 0) };
    scene.midtones = { fmaxf(grade.midtones.x, 0.01f), fmaxf(grade.midtones.y, 0.01f), fmaxf(grade.midtones.z, 0.01f), 0 };
    scene.highlights = { grade.highlights.x, grade.highlights.y, grade.highlights.z, 0 };
    scene.lut = pip__texture_index("pip_env().grade.lut", grade.lut);
    scene.lut_size = grade.lut.height;
}

// Sorts what is see-through from far to near and gives each mesh its place after the solid ones. Returns what to draw in
// order; neighbouring meshes become one draw.
struct pip__blend_run { bool particles; uint32_t first, count, shader; };       // clusters after the solid ones, or particles
static std::vector<pip__blend_run> pip__sort_see_through(pip__scene& queued, vec3 eye) {
    for (auto& b : queued.see_through) b.away = v3len(v3sub(b.center, eye));
    // stable: the back of a glass stays before its front
    std::stable_sort(queued.see_through.begin(), queued.see_through.end(), [](auto& a, auto& b) { return a.away > b.away; });
    uint32_t next = 0;
    std::vector<pip__blend_run> runs;
    for (auto& b : queued.see_through) {
        if (b.particle_count) {
            auto first = queued.particles.begin() + b.first_particle;
            auto away = [&](const pip__gpu_particle& p) { vec3 d = v3sub(p.position, eye); return v3dot(d, d); };
            // light only adds up, in any order
            if (first->additive < 1) std::sort(first, first + b.particle_count, [&](auto& p, auto& q) { return away(p) > away(q); });
            runs.push_back({ true, b.first_particle, b.particle_count });
            continue;
        }
        b.instance.first_candidate = (uint32_t)queued.solid + next;
        queued.instances.push_back(b.instance);
        if (runs.empty() || runs.back().particles || runs.back().shader != b.shader) runs.push_back({ false, next, 0, b.shader });
        runs.back().count += b.clusters;
        next += b.clusters;
    }
    return runs;
}

pip_environment& pip_env() { return pip__r3d.environment; }
void pip_set_view(pip_view view) { pip__r3d.view = view; }
void pip_set_culling(bool enabled) { pip__r3d.culling = enabled; }

pip_stats pip_get_stats() {
    if (!pip__need_init("pip_get_stats")) return {};
    pip__scene& scene = pip__current_scene();
    pip_stats stats = scene.frame().stats;
    stats.gpu_ms = pip__gpu_milliseconds();
    stats.cull_ms = pip__gpu_stage_milliseconds(pip__current, PIP__STAGE_CULL);
    stats.bounce_ms = pip__gpu_stage_milliseconds(pip__current, PIP__STAGE_BOUNCE);
    stats.shadow_ms = pip__gpu_stage_milliseconds(pip__current, PIP__STAGE_SHADOWS);
    stats.mirror_ms = pip__gpu_stage_milliseconds(pip__current, PIP__STAGE_MIRROR);
    stats.scene_ms = pip__gpu_stage_milliseconds(pip__current, PIP__STAGE_SCENE);
    stats.cpu_ms = scene.cpu_ms;
    return stats;
}

// A point is inside when left * w <= x <= right * w, the same for y, and z <= w: each is a plane, read off the matrix rows.
struct pip__part { float left = -1, top = -1, right = 1, bottom = 1; };     // of a view; y down
static void pip__fill_planes(pip__gpu_scene& scene, const pip__part& part = {}) {
    const float edges[] = { part.left, part.right, part.top, part.bottom, 1 };
    const float* m = scene.view_proj.data;
    for (int i = 0; i < 5; i++) {
        int row = i / 2;
        float sign = i % 2 || i == 4 ? -1.0f : 1.0f, plane[4];
        for (int c = 0; c < 4; c++) plane[c] = sign * (m[c * 4 + row] - edges[i] * m[c * 4 + 3]);
        float length = v3len({ plane[0], plane[1], plane[2] });
        scene.planes[i] = { plane[0] / length, plane[1] / length, plane[2] / length, plane[3] / length };
    }
}

#define PIP__ORTHO_RANGE 10000.0f       // metres; depth is then good to a millimetre

static void pip__fill_camera(pip__gpu_scene& scene, const pip_camera& camera, float aspect) {
    vec3 forward = v3norm(camera.direction);
    vec3 right = v3cross(forward, camera.up);
    // looking straight along `up`: any other reference will do
    if (v3len(right) < 1e-4f) right = v3cross(forward, fabsf(forward.y) > 0.9f ? v3(0, 0, -1) : v3(0, 1, 0));
    right = v3norm(right);
    vec3 up = v3cross(right, forward);
    float tangent = tanf(camera.fovy / 2);

    mat4 view = { { right.x, up.x, -forward.x, 0,  right.y, up.y, -forward.y, 0,  right.z, up.z, -forward.z, 0,
                    -v3dot(right, camera.position), -v3dot(up, camera.position), v3dot(forward, camera.position), 1 } };
    // y is negated because Vulkan's clip space points down; depth is near / distance
    mat4 projection = { { 1 / (tangent * aspect), 0, 0, 0,  0, -1 / tangent, 0, 0,  0, 0, 0, -1,  0, 0, camera.near_plane, 0 } };
    if (camera.orthographic > 0) {      // depth is 1 at the near plane and falls evenly to 0
        float half = camera.orthographic / 2;
        projection = { { 1 / (half * aspect), 0, 0, 0,  0, -1 / half, 0, 0,  0, 0, 1 / PIP__ORTHO_RANGE, 0,
                         0, 0, 1 + camera.near_plane / PIP__ORTHO_RANGE, 1 } };
        tangent = 1e-4f;                // the sky: every ray goes straight ahead
        scene.ortho_range = PIP__ORTHO_RANGE;
    }
    scene.view_proj = mat4_mul(projection, view);
    pip__fill_planes(scene);
    auto pack = [](vec3 v, float s) { return v4(v.x * s, v.y * s, v.z * s, 0); };
    scene.camera = pack(camera.position, 1);
    scene.ray_right = pack(right, tangent * aspect);
    scene.ray_up = pack(up, tangent);
    scene.ray_forward = pack(forward, 1);
}

static bool pip__good_camera(const char* function, const pip_camera& c) {
    bool good = v3len(c.direction) > 0 && c.near_plane > 0 && c.orthographic >= 0 && (c.orthographic > 0 || (c.fovy > 0 && c.fovy < PIP_PI));
    if (!good) pip__error("%s: the camera needs a non-zero direction, near_plane above 0, and fovy between 0 and PI radians or orthographic above 0", function);
    return good;
}

// The camera of the window in use, as pip_render would see through it.
static bool pip__look_through(const char* function, const pip_camera& camera, pip__gpu_scene& lens, vec2& size) {
    if (!pip__need_init(function) || !pip__good_camera(function, camera)) return false;
    int width = 0, height = 0;
    pip__gpu_window_size(pip__current, &width, &height);
    if (width <= 0 || height <= 0) return false;            // minimised
    size = { (float)width, (float)height };
    pip__fill_camera(lens, camera, size.x / size.y);
    return true;
}

vec3 pip_world_to_screen(const pip_camera& camera, vec3 p) {
    pip__gpu_scene lens{};
    vec2 size;
    if (!pip__look_through("pip_world_to_screen", camera, lens, size)) return { 0, 0, -1 };
    float ahead = v3dot(v3sub(p, camera.position), v3norm(camera.direction));
    float w = camera.orthographic > 0 ? 1 : fabsf(ahead) > 1e-6f ? ahead : 1e-6f;
    vec3 clip = mat4_point(lens.view_proj, p);
    return { (clip.x / w * 0.5f + 0.5f) * size.x, (clip.y / w * 0.5f + 0.5f) * size.y, ahead };
}

pip_ray pip_screen_to_ray(const pip_camera& camera, vec2 pixel) {
    pip__gpu_scene lens{};
    vec2 size;
    if (!pip__look_through("pip_screen_to_ray", camera, lens, size)) return { camera.position, { 0, 0, -1 } };
    float x = pixel.x / size.x * 2 - 1, y = 1 - pixel.y / size.y * 2;
    auto xyz = [](vec4 v) { return vec3{ v.x, v.y, v.z }; };
    vec3 forward = xyz(lens.ray_forward), right = xyz(lens.ray_right), up = xyz(lens.ray_up);
    if (camera.orthographic > 0) {
        float half = camera.orthographic / 2;
        return { v3add(camera.position, v3add(v3scale(v3norm(right), x * half * size.x / size.y), v3scale(v3norm(up), y * half))), forward };
    }
    return { camera.position, v3norm(v3add(forward, v3add(v3scale(right, x), v3scale(up, y)))) };
}

// Cascaded shadow maps: the view is cut into four depth ranges, and each gets its own map of the scene from
// the sun, so what is close gets small shadow pixels. The shader reads the first map that covers a point.
//
// All but the nearest change little from frame to frame, so they take turns: a map is redrawn when its turn comes,
// or at once when the camera has moved too far for the old one. Moving things in the distance have shadows up to
// 3 frames late. Fills scene.shadow, sets up a view for each map to redraw, and adds those to `redraw`.
static void pip__fill_cascades(pip__gpu_scene& scene, pip__gpu_scene* views, const pip_camera& camera, float aspect, float distance, std::vector<int>& redraw) {
    static const uint32_t EVERY[] = { 1, 2, 4, 4 }, TURN[] = { 0, 0, 1, 3 };        // the last three never share a frame
    static const float SPARE[] = { 1.02f, 1.08f, 1.08f, 1.08f };    // how much bigger than needed: room for the camera to move
    auto& shadows = pip__r3d.shadows;
    vec3 sun = { scene.to_sun.x, scene.to_sun.y, scene.to_sun.z };
    vec3 right = v3norm(v3cross(fabsf(sun.y) < 0.99f ? v3(0, 1, 0) : v3(1, 0, 0), sun)), up = v3cross(sun, right);
    vec3 eye = { scene.camera.x, scene.camera.y, scene.camera.z }, forward = { scene.ray_forward.x, scene.ray_forward.y, scene.ray_forward.z };
    float near_plane = camera.near_plane, ortho = camera.orthographic / 2;
    float w = v3len({ scene.ray_right.x, scene.ray_right.y, scene.ray_right.z }), h = v3len({ scene.ray_up.x, scene.ray_up.y, scene.ray_up.z });
    float corner2 = w * w + h * h;          // squared distance from the axis to a corner of the view, one metre ahead
    float from = near_plane, first = fmaxf(near_plane, distance * 0.01f);
    // shortcut: all windows share one map, so with several 3D windows nothing is kept; give each its own if that gets slow
    bool usable = shadows.valid && shadows.window == pip__current && v3len(v3sub(shadows.sun, sun)) == 0;

    for (int c = 0; c < PIP__CASCADES; c++) {
        float t = (c + 1.0f) / PIP__CASCADES;
        float to = 0.8f * first * powf(distance / first, t) + 0.2f * (first + (distance - first) * t);
        // The smallest sphere around this slice. A sphere keeps its size when the camera turns, and the centre
        // moves in whole shadow pixels, so the edges of shadows do not crawl.
        float middle = fminf((from + to) * 0.5f * (1 + corner2), to);
        float needed = sqrtf((to - middle) * (to - middle) + to * to * corner2);
        needed = fmaxf(needed, sqrtf((middle - from) * (middle - from) + from * from * corner2));
        if (ortho > 0) {                    // a slice is a box, as wide at the back as in front
            middle = (from + to) / 2;
            needed = sqrtf(ortho * ortho * (1 + aspect * aspect) + (to - middle) * (to - middle));
        }
        float radius = needed * SPARE[c], texel = 2 * radius / PIP__CASCADE_SIZE;
        vec3 center = v3add(eye, v3scale(forward, middle));
        float x = floorf(v3dot(center, right) / texel) * texel, y = floorf(v3dot(center, up) / texel) * texel, z = v3dot(center, sun);
        from = to;

        // What lies inside this square is always read from the sharper map before, so this one can leave it out.
        // A bit smaller than that map, so that it can move before this one has to follow.
        pip__cascade* sharper = c ? &shadows.cascades[c - 1] : nullptr;
        auto covered = [&](float spare) { return sharper->radius * (0.985f - spare) - 8 * texel; };

        pip__cascade& old = shadows.cascades[c];
        bool keep = usable && pip__gpu_frame_number() % EVERY[c] != TURN[c] % EVERY[c] && old.radius == radius &&
                    fmaxf(fabsf(old.x - x), fabsf(old.y - y)) + needed < radius * 0.985f && fabsf(old.z - z) < 200;
        if (keep && old.hole > 0) keep = fmaxf(fabsf(old.hole_x - sharper->x), fabsf(old.hole_y - sharper->y)) + old.hole <= covered(0);
        if (!keep) {
            old = { .x = x, .y = y, .z = z, .radius = radius };
            if (c) { old.hole_x = sharper->x; old.hole_y = sharper->y; old.hole = covered(0.08f); }
            redraw.push_back(c);
        }

        float s = 1 / radius, d = 0.5f / (radius + 1500);   // things up to 1.5 km towards the sun still cast
        scene.shadow[c] = { { right.x * s, -up.x * s, sun.x * d, 0,  right.y * s, -up.y * s, sun.y * d, 0,
                              right.z * s, -up.z * s, sun.z * d, 0,  -old.x * s, old.y * s, 0.5f - old.z * d, 1 } };
        scene.shadow_texel[c] = texel;
        if (keep) continue;
        views[c] = scene;
        views[c].view_proj = scene.shadow[c];
        views[c].lod_scale = 1 / (texel * fmaxf(pip__r3d.environment.lod_error, 1e-20f));
        views[c].ortho_range = PIP__ORTHO_RANGE;
        views[c].min_radius = 2 * texel;    // clusters smaller than this would only add noise
        views[c].shadow_hole = { (old.hole_x - x) * s, (y - old.hole_y) * s, old.hole * s, s };
        vec3 far_away = v3add(center, v3scale(sun, 1e5f));
        views[c].camera = v4(far_away.x, far_away.y, far_away.z, 0);
        pip__fill_planes(views[c]);
    }
    shadows.valid = true;
    shadows.window = pip__current;
    shadows.sun = sun;
}

// The shadow map of one lamp, or of one side of it.
struct pip__light_view { pip__gpu_scene scene; int x, y, size; uint32_t clusters[PIP__LISTS], candidates; };
struct pip__light_shadows {
    std::vector<pip__light_view> views;
    std::vector<pip__gpu_light_shadow> places;
    std::vector<pip__gpu_instance> instances;       // of each lamp, those within its reach
};

// The ball around each solid instance, in the world.
static std::vector<vec4> pip__find_balls(const pip__scene& queued) {
    std::vector<vec4> balls(queued.shapes.size());
    for (size_t i = 0; i < balls.size(); i++) {
        const pip__gpu_instance& instance = queued.instances[i];
        const auto& mesh = queued.shapes[i];
        const float* m = instance.transform.data;
        float grow = 0;
        for (int c = 0; c < 3; c++) grow = fmaxf(grow, v3len({ m[c * 4], m[c * 4 + 1], m[c * 4 + 2] }));
        mat4 place = instance.first_bone ? mat4_mul(instance.transform, queued.bones[instance.first_bone]) : instance.transform;
        vec3 at = mat4_point(place, v3scale(v3add(mesh.low, mesh.high), 0.5f));
        if (instance.first_bone) for (int c = 0; c < 3; c++) grow = fmaxf(grow, v3len({ place.data[c * 4], place.data[c * 4 + 1], place.data[c * 4 + 2] }));
        balls[i] = { at.x, at.y, at.z, v3len(v3sub(mesh.high, mesh.low)) * 0.5f * grow * (instance.first_bone ? 1.5f : 1) + mesh.reach };    // bones reach out
    }
    return balls;
}

// Finds room for the shadows of the lamps that matter, nearest first, and says what each has to draw.
static pip__light_shadows pip__fill_light_shadows(pip__scene& queued, const pip__gpu_scene& scene, const pip_camera& camera) {
    pip__light_shadows result;
    std::vector<std::pair<float, uint32_t>> order;
    for (uint32_t i = 0; i < queued.lamps.size(); i++) {
        const pip_light& lamp = queued.lamps[i];
        if (!lamp.shadows) continue;
        bool seen = true;
        for (const vec4& p : scene.planes) seen = seen && p.x * lamp.position.x + p.y * lamp.position.y + p.z * lamp.position.z + p.w > -lamp.radius;
        if (seen) order.push_back({ v3len(v3sub(lamp.position, camera.position)) - lamp.radius, i });
    }
    if (order.empty()) return result;
    std::sort(order.begin(), order.end());

    std::vector<vec4> balls = pip__find_balls(queued);

    // Spotlights take squares of four tiles from the start, bulbs single ones from the end.
    int squares = 0, tiles = 0;
    for (auto [away, number] : order) {
        const pip_light& lamp = queued.lamps[number];
        pip__gpu_light& gpu = queued.lights[number];
        bool spot = v3len(lamp.direction) > 0;
        if (squares * 4 + tiles + (spot ? 4 : 6) > PIP__LIGHT_TILES) continue;

        uint32_t first_instance = (uint32_t)result.instances.size(), clusters[PIP__LISTS] = {}, candidates = 0;
        for (size_t i = 0; i < balls.size(); i++) {
            if (v3len(v3sub({ balls[i].x, balls[i].y, balls[i].z }, lamp.position)) > lamp.radius + balls[i].w) continue;
            pip__gpu_instance instance = queued.instances[i];
            uint32_t flags = pip__geo.materials[instance.material].flags, count = queued.shapes[i].clusters;
            if (flags & 2) continue;        // casts no shadow
            instance.first_candidate = candidates;
            candidates += count;
            clusters[instance.flags >> PIP__INSTANCE_LIST_SHIFT] += count;
            result.instances.push_back(instance);
        }

        static const vec3 SIDES[] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };    // as in mesh.frag
        gpu.shadow = (uint32_t)result.places.size() + 1;
        for (int side = 0; side < (spot ? 1 : 6); side++) {
            pip__light_view view = { .scene = scene, .size = spot ? 1024 : 512, .candidates = candidates };
            int tile = spot ? squares++ * 4 : PIP__LIGHT_TILES - 1 - tiles++, square = tile / 4;
            view.x = square % 4 * 1024 + tile % 2 * 512;
            view.y = square / 4 * 1024 + tile % 4 / 2 * 512;
            memcpy(view.clusters, clusters, sizeof clusters);
            // a bit wider than needed, so that the blur at the edges finds something
            float wide = (spot ? tanf(fminf(lamp.angle, 2.8f) / 2) : 1.0f) * view.size / (view.size - 10);
            pip__gpu_scene& s = view.scene;
            s.ortho_range = 0;
            s.near_plane = fminf(0.05f, lamp.radius * 0.01f);
            pip__fill_camera(s, { .position = lamp.position, .direction = spot ? lamp.direction : SIDES[side], .fovy = 2 * atanf(wide), .near_plane = s.near_plane }, 1);
            s.lod_scale = view.size * 0.5f / wide / fmaxf(pip__r3d.environment.lod_error, 1e-20f);
            s.min_radius = 1e-6f;           // marks it as a shadow map
            s.occlusion = PIP__OCCLUSION_OFF;
            s.instances = first_instance * sizeof(pip__gpu_instance);       // pip_render adds where they are
            s.instance_count = (uint32_t)result.instances.size() - first_instance;
            s.candidate_count = candidates;
            const float MAP = 4096;
            float scale = view.size * 0.5f / MAP, x = view.x / MAP + scale, y = view.y / MAP + scale;
            result.places.push_back({ mat4_mul({ { scale, 0, 0, 0,  0, scale, 0, 0,  0, 0, 1, 0,  x, y, 0, 1 } }, s.view_proj),
                                      { (view.x + 1.0f) / MAP, (view.y + 1.0f) / MAP, (view.x + view.size - 1.0f) / MAP, (view.y + view.size - 1.0f) / MAP } });
            gpu.texel = 2 * wide / view.size;
            result.views.push_back(view);
        }
    }
    return result;
}

// The part of the screen that the boxes around all mirrors cover. False when none is in view.
static bool pip__find_mirrors(const pip__scene& queued, const mat4& view_proj, float near_plane, pip__part& part) {
    part = { 1, 1, -1, -1 };
    for (auto& mirror : queued.mirrors) {
        const pip__mesh_range& mesh = pip__geo.meshes[mirror.mesh];
        mat4 m = mat4_mul(view_proj, mirror.transform);
        vec4 corners[8];
        for (int i = 0; i < 8; i++) {
            float p[3] = { i & 1 ? mesh.high.x : mesh.low.x, i & 2 ? mesh.high.y : mesh.low.y, i & 4 ? mesh.high.z : mesh.low.z }, out[4];
            for (int row = 0; row < 4; row++) out[row] = m.data[row] * p[0] + m.data[4 + row] * p[1] + m.data[8 + row] * p[2] + m.data[12 + row];
            corners[i] = { out[0], out[1], out[2], out[3] };
        }
        pip__part box = { 1e9f, 1e9f, -1e9f, -1e9f };
        auto add = [&](float x, float y, float w) {
            box = { fminf(box.left, x / w), fminf(box.top, y / w), fmaxf(box.right, x / w), fmaxf(box.bottom, y / w) };
        };
        for (int i = 0; i < 8; i++)
            for (int bit = 1; bit < 8; bit *= 2) {      // every edge, cut off where it goes behind the camera
                if (i & bit) continue;
                vec4 a = corners[i], b = corners[i | bit];
                if (a.w >= near_plane) add(a.x, a.y, a.w);
                if (b.w >= near_plane) add(b.x, b.y, b.w);
                if ((a.w < near_plane) != (b.w < near_plane)) {
                    float t = (near_plane - a.w) / (b.w - a.w);
                    add(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, near_plane);
                }
            }
        if (box.left >= 1 || box.right <= -1 || box.top >= 1 || box.bottom <= -1) continue;    // nothing, or off screen
        part = { fminf(part.left, box.left), fminf(part.top, box.top), fmaxf(part.right, box.right), fmaxf(part.bottom, box.bottom) };
    }
    part = { fmaxf(part.left, -1), fmaxf(part.top, -1), fminf(part.right, 1), fminf(part.bottom, 1) };
    return part.left < part.right && part.top < part.bottom;
}

// The reflection in a flat surface is the scene seen from the camera's mirror image below it. Mirroring turns
// triangles inside out, and drawing the picture upside down turns them back.
static void pip__fill_mirror(pip__gpu_scene& scene, pip__gpu_scene& view, const pip__part& water) {
    const float WIDER = 1.12f;              // ripples also look a little past the edges of the screen
    // Only the part that the water on screen can show is drawn. Ripples mostly look higher up, which is down here.
    pip__part part = { fmaxf(water.left / WIDER - 0.12f, -1), fmaxf(-water.bottom / WIDER - 0.08f, -1),
                       fminf(water.right / WIDER + 0.12f, 1), fminf(-water.top / WIDER + 0.45f, 1) };
    scene.mirror_part = { part.left * 0.5f + 0.5f, part.top * 0.5f + 0.5f, part.right * 0.5f + 0.5f, part.bottom * 0.5f + 0.5f };
    float height = scene.mirror_height;
    mat4 flip = { { 1,0,0,0, 0,-1,0,0, 0,0,1,0, 0,2 * height,0,1 } };
    scene.mirror = mat4_mul(mat4_mul(mat4_scale(1 / WIDER, -1 / WIDER, 1), scene.view_proj), flip);
    view = scene;
    view.view_proj = scene.mirror;
    pip__fill_planes(view, part);
    view.planes[4] = { 0, 1, 0, -height };  // what is under water is not reflected; this replaces the near plane
    auto below = [](vec4 v, float s) { return v4(v.x * s, -v.y * s, v.z * s, 0); };
    view.camera = v4(scene.camera.x, 2 * height - scene.camera.y, scene.camera.z, 0);
    view.ray_right = below(scene.ray_right, WIDER);
    view.ray_up = below(scene.ray_up, -WIDER);
    view.ray_forward = below(scene.ray_forward, 1);
    view.lod_scale *= 0.5f;                 // the picture is half size
    view.mirror_map = 0;
    view.has_open_sky = 0;
    view.in_mirror = 1;
}

// Room for the depth pyramid of a window, and how many levels it has.
static int pip__reserve_pyramid(pip__scene& scene, int width, int height) {
    int levels = 0;
    uint64_t values = 0;
    for (int w = width, h = height; levels == 0 || w > 1 || h > 1; levels++) {
        w = (w + 1) / 2; h = (h + 1) / 2;
        values += (uint64_t)w * h;
    }
    auto& pyramid = scene.pyramid;
    if (pyramid.width == width && pyramid.height == height) return levels;
    if (pyramid.buffer.handle) pip__gpu_when_done([old = pyramid.buffer]() mutable { pip__gpu_destroy_buffer(old); });
    pyramid = { .buffer = pip__gpu_create_buffer(values * sizeof(float), PIP__GPU_ONLY), .width = width, .height = height };
    return levels;
}

#include "bounce.hpp"

// Room for the ambient occlusion of a window: at half size, twice.
static void pip__reserve_open_sky(pip__scene& scene, int width, int height) {
    auto& sky = scene.open_sky;
    if (sky.buffer.handle && sky.width == width && sky.height == height) return;
    if (sky.buffer.handle) pip__gpu_when_done([old = sky.buffer]() mutable { pip__gpu_destroy_buffer(old); });
    sky = { .buffer = pip__gpu_create_buffer((uint64_t)((width + 1) / 2) * ((height + 1) / 2) * 2 * sizeof(uint32_t), PIP__GPU_ONLY), .width = width, .height = height };
}

void pip_render(const pip_camera& camera) {
    if (!pip__need_frame("pip_render")) return;
    pip__scene& queued = pip__current_scene();
    if (!pip__gpu_window_active(pip__current)) { queued.clear(); return; }     // minimised or closed
    if (queued.rendered) { pip__error("pip_render was called twice in one frame: queue everything first, then render once"); return; }
    if (!pip__good_camera("pip_render", camera)) return;
    auto start = std::chrono::steady_clock::now();
    pip__scene_buffers& frame = queued.frame();
    uint32_t candidates = (uint32_t)queued.candidates;
    std::vector<pip__blend_run> see_through = pip__sort_see_through(queued, camera.orthographic > 0 ? v3sub(camera.position, v3scale(v3norm(camera.direction), 1e4f)) : camera.position);

    // One upload buffer for everything the CPU sends this frame: the scene as seen by each view, then each array.
    const pip_environment& env = pip__r3d.environment;
    if (env.shadow_distance > 0 && !pip__r3d.shadow_map) pip__r3d.shadow_map = pip__gpu_create_depth_texture(PIP__CASCADE_SIZE * 2);
    bool shadows = env.shadow_distance > camera.near_plane && pip__r3d.shadow_map && candidates && env.to_sun.y > 0;
    int width = 1, height = 1;
    pip__gpu_window_size(pip__current, &width, &height);
    pip__gpu_scene lens{};                          // only the camera, to find what it sees
    pip__part water;
    pip__fill_camera(lens, camera, (float)width / height);
    uint32_t mirror_map = pip__find_mirrors(queued, lens.view_proj, camera.orthographic > 0 ? 0.5f : camera.near_plane, water) && camera.position.y > env.mirror_height ? pip__gpu_reflection_texture(pip__current) : 0;
    if (mirror_map && !pip__r3d.mirror_sky.handle) {
        pip__r3d.mirror_particle = pip__gpu_graphics_pipeline(pip__particle_vert, sizeof pip__particle_vert, pip__particle_frag, sizeof pip__particle_frag, PIP__PASS_REFLECTION, PIP__LOOK_SEE_THROUGH);
        pip__r3d.mirror_sky = pip__gpu_graphics_pipeline(pip__sky_vert, sizeof pip__sky_vert, pip__sky_frag, sizeof pip__sky_frag, PIP__PASS_REFLECTION);
    }
    if (mirror_map) for (pip__shader& shader : pip__shaders) shader.make_mirrored();
    std::vector<int> views = { PIP__VIEW_CAMERA };
    pip__light_shadows lamps = pip__fill_light_shadows(queued, lens, camera);
    if (!lamps.views.empty() && !pip__r3d.light_shadow_map) pip__r3d.light_shadow_map = pip__gpu_create_depth_texture(4096);
    if (!pip__r3d.light_shadow_map) { lamps = {}; for (auto& light : queued.lights) light.shadow = 0; }
    const uint32_t all_views = PIP__VIEW_COUNT + (uint32_t)lamps.views.size(), light_words = ((uint32_t)queued.lights.size() + 31) / 32;
    uint64_t lamp_commands = 0;
    for (auto& view : lamps.views) lamp_commands += view.candidates;
    uint64_t instances = all_views * sizeof(pip__gpu_scene);
    uint64_t bones = instances + queued.instances.size() * sizeof(pip__gpu_instance);
    uint64_t materials = bones + queued.bones.size() * sizeof(mat4);
    uint64_t lights = materials + pip__geo.materials.size() * sizeof(pip__gpu_material);
    uint64_t particles = lights + queued.lights.size() * sizeof(pip__gpu_light);
    uint64_t lamp_instances = particles + queued.particles.size() * sizeof(pip__gpu_particle);
    uint64_t lamp_places = lamp_instances + lamps.instances.size() * sizeof(pip__gpu_instance);
    pip__gpu_reserve(frame.upload, lamp_places + lamps.places.size() * sizeof(pip__gpu_light_shadow), PIP__CPU_WRITES);
    if (light_words) pip__gpu_reserve(frame.light_grid, 2 * PIP__LIGHT_CELLS * light_words * sizeof(uint32_t), PIP__GPU_ONLY);
    bool occlusion = pip__r3d.culling && queued.solid >= PIP__OCCLUSION_CLUSTERS;
    int pyramid_levels = occlusion ? pip__reserve_pyramid(queued, width, height) : 0;
    if (occlusion) pip__gpu_reserve(frame.hidden, (queued.solid + 1) * sizeof(uint32_t), PIP__GPU_ONLY);
    int most_views = 1 + (shadows ? PIP__CASCADES : 0) + (mirror_map ? 1 : 0) + (occlusion ? 1 : 0);
    pip__gpu_reserve(frame.commands, (std::max(candidates, 1u) * (uint64_t)most_views + lamp_commands) * sizeof(pip__draw_command), PIP__GPU_ONLY);
    pip__gpu_reserve(frame.counts, all_views * sizeof(pip__gpu_counts), PIP__GPU_ONLY);
    pip__gpu_reserve(frame.readback, all_views * sizeof(pip__gpu_counts), PIP__CPU_READS);

    auto pack = [](vec3 v) { return v4(v.x, v.y, v.z, 0); };
    std::vector<pip__gpu_scene> scenes(all_views);
    pip__gpu_scene& scene = scenes[0];
    scene = pip__gpu_scene{ .to_sun = pack(v3norm(env.to_sun)), .sun_color = pack(env.sun_color), .sky_zenith = pack(env.sky_zenith),
                          .sky_horizon = pack(env.sky_horizon), .sky_ground = pack(env.sky_ground),
                          .instance_count = (uint32_t)queued.instances.size(), .candidate_count = candidates,
                          .light_count = (uint32_t)queued.lights.size(), .debug_view = (uint32_t)pip__r3d.view,
                          .exposure = env.exposure, .culling = pip__r3d.culling,
                          .shadow_map = shadows ? pip__r3d.shadow_map : 0,
                          .vertices = pip__geo.vertices.buffer.address, .indices = pip__geo.indices.buffer.address, .clusters = pip__geo.clusters.buffer.address,
                          .instances = frame.upload.address + instances, .materials = frame.upload.address + materials,
                          .lights = frame.upload.address + lights, .commands = frame.commands.address, .counts = frame.counts.address,
                          .skins = pip__geo.skins.buffer.address, .joints = pip__geo.joints.buffer.address, .bones = frame.upload.address + bones, .particles = frame.upload.address + particles,
                          .fog_density = fmaxf(env.fog_density, 0), .fog_height = fmaxf(env.fog_height, 1), .clouds = env.clouds,
                          .mirror_map = mirror_map, .mirror_height = env.mirror_height, .near_plane = camera.near_plane, .time = pip__r3d.time, .transparent = pip__windows[pip__current].transparent,
                          .light_shadows = frame.upload.address + lamp_places, .light_grid = frame.light_grid.address,
                          .light_shadow_map = pip__r3d.light_shadow_map, .light_words = light_words };
    pip__gpu_scene_textures(pip__current, &scene.screen, &scene.screen_depth);
    pip__fill_grade(scene, env.grade);
    uint32_t bloom[PIP__BLOOM_LEVELS];
    int bloom_levels = env.bloom > 0 && !scene.debug_view ? pip__gpu_bloom_textures(pip__current, bloom) : 0;
    if (bloom_levels) { scene.bloom_map = bloom[0]; scene.bloom = fminf(env.bloom, 1); }
    for (int f = 1; f < PIP__LISTS; f++) scene.first_command[f] = scene.first_command[f - 1] + (uint32_t)queued.clusters[f - 1];
    pip__fill_camera(scene, camera, (float)width / height);
    scene.lod_scale = (camera.orthographic > 0 ? height / camera.orthographic : height * 0.5f / tanf(camera.fovy / 2)) / fmaxf(env.lod_error, 1e-20f);
    pip__bounce bounce = pip__place_probes(queued, scene, camera.position, env.bounce_distance);
    scene.has_probes = queued.probes_filled = bounce.on;
    std::vector<int> redraw;                        // which cascades
    bool keep = pip__r3d.shadows.valid;
    if (shadows) pip__fill_cascades(scene, &scenes[PIP__VIEW_CASCADES], camera, (float)width / height, env.shadow_distance, redraw);
    else pip__r3d.shadows.valid = false;
    for (int c : redraw) views.push_back(PIP__VIEW_CASCADES + c);
    if (mirror_map) {
        pip__fill_mirror(scene, scenes[PIP__VIEW_MIRROR], water);
        scenes[PIP__VIEW_MIRROR].light_grid += PIP__LIGHT_CELLS * light_words * sizeof(uint32_t);
        views.push_back(PIP__VIEW_MIRROR);
    }
    scene.width = width;
    scene.height = height;
    const bool open_sky = env.occlusion_radius > 0 && !scene.debug_view;
    if (open_sky) {
        pip__reserve_open_sky(queued, width, height);
        scene.open_sky = queued.open_sky.buffer.address;
        scene.has_open_sky = queued.open_sky.valid;
        scene.occlusion_radius = env.occlusion_radius;
        scene.pixels_per_metre = camera.orthographic > 0 ? height / camera.orthographic : height * 0.5f / tanf(camera.fovy / 2);
        scene.old_view_proj = queued.open_sky.view_proj;        // the same as that of the pyramid
        queued.open_sky.view_proj = scene.view_proj;
    }
    queued.open_sky.valid = open_sky;
    if (occlusion) {
        scene.pyramid = queued.pyramid.buffer.address;
        scene.hidden = frame.hidden.address;
        if (queued.pyramid.valid) scene.old_view_proj = queued.pyramid.view_proj;
        scenes[PIP__VIEW_AGAIN] = scene;
        scenes[PIP__VIEW_AGAIN].occlusion = PIP__OCCLUSION_AGAIN;
        if (queued.pyramid.valid) scene.occlusion = PIP__OCCLUSION_FIRST;       // else all is drawn at once
        views.push_back(PIP__VIEW_AGAIN);
        queued.pyramid.view_proj = scene.view_proj;
    }
    queued.pyramid.valid = occlusion;
    bool again = scene.occlusion == PIP__OCCLUSION_FIRST;
    for (size_t i = 1; i < views.size(); i++) {     // each view has its own commands
        int v = views[i];
        for (uint32_t& first : scenes[v].first_command) first += (uint32_t)i * candidates;
        scenes[v].counts += v * sizeof(pip__gpu_counts);
    }
    uint32_t next_command = (uint32_t)views.size() * candidates;
    for (uint32_t i = 0; i < lamps.views.size(); i++) {     // these know their camera, but not yet where things are
        pip__light_view& view = lamps.views[i];
        pip__gpu_scene& s = scenes[PIP__VIEW_COUNT + i];
        s = view.scene;
        s.instances += frame.upload.address + lamp_instances;
        s.vertices = scene.vertices; s.indices = scene.indices; s.clusters = scene.clusters; s.materials = scene.materials;
        s.commands = scene.commands; s.skins = scene.skins; s.joints = scene.joints; s.bones = scene.bones;
        s.counts = frame.counts.address + (PIP__VIEW_COUNT + i) * sizeof(pip__gpu_counts);
        s.culling = scene.culling;
        for (int f = 0; f < PIP__LISTS; f++) { s.first_command[f] = next_command; next_command += view.clusters[f]; }
    }
    auto view_address = [&](int v) { return frame.upload.address + v * sizeof(pip__gpu_scene); };
    if (bounce.on) scenes[PIP__VIEW_CAMERA].ray_world = pip__build_ray_world(queued, queued.probes, camera.position, env.bounce_distance);
    char* upload = (char*)frame.upload.mapped;
    memcpy(upload, scenes.data(), scenes.size() * sizeof(pip__gpu_scene));
    memcpy(upload + lamp_instances, lamps.instances.data(), lamps.instances.size() * sizeof(pip__gpu_instance));
    memcpy(upload + lamp_places, lamps.places.data(), lamps.places.size() * sizeof(pip__gpu_light_shadow));
    memcpy(upload + instances, queued.instances.data(), queued.instances.size() * sizeof(pip__gpu_instance));
    memcpy(upload + bones, queued.bones.data(), queued.bones.size() * sizeof(mat4));
    memcpy(upload + materials, pip__geo.materials.data(), pip__geo.materials.size() * sizeof(pip__gpu_material));
    memcpy(upload + lights, queued.lights.data(), queued.lights.size() * sizeof(pip__gpu_light));

    memcpy(upload + particles, queued.particles.data(), queued.particles.size() * sizeof(pip__gpu_particle));

    // cull, then draw what survived
    std::vector<pip__gpu_counts> empty(all_views);
    const uint32_t counts_bytes = all_views * sizeof(pip__gpu_counts);
    pip__gpu_fill(frame.counts, empty.data(), counts_bytes);
    uint32_t none = 0;
    if (occlusion) pip__gpu_fill(frame.hidden, &none, sizeof none);
    pip__gpu_sync(PIP__USE_COPY | PIP__USE_COMPUTE, PIP__USE_COMPUTE | PIP__USE_INDIRECT | PIP__USE_COPY);      // compute: the pyramid of the frame before
    if (candidates) {
        for (int v : views) if (v != PIP__VIEW_AGAIN) pip__gpu_dispatch(pip__r3d.cull, view_address(v), (candidates + 127) / 128);
        for (uint32_t i = 0; i < lamps.views.size(); i++)
            if (lamps.views[i].candidates) pip__gpu_dispatch(pip__r3d.cull, view_address(PIP__VIEW_COUNT + i), (lamps.views[i].candidates + 127) / 128);
        if (light_words) for (int v : { PIP__VIEW_CAMERA, PIP__VIEW_MIRROR })
            if (v == PIP__VIEW_CAMERA || mirror_map) pip__gpu_dispatch(pip__r3d.lights, view_address(v), (PIP__LIGHT_CELLS + 63) / 64);
        pip__gpu_sync(PIP__USE_COMPUTE, PIP__USE_INDIRECT | PIP__USE_VERTEX | PIP__USE_COPY | PIP__USE_FRAGMENT);
    }
    pip__gpu_end_stage(pip__current, PIP__STAGE_CULL);

    if (bounce.on) {
        pip__fill_probes(queued.probes, bounce, frame.upload.address);
        pip__gpu_end_stage(pip__current, PIP__STAGE_BOUNCE);
    }

    const bool extras = !queued.lights.empty() || open_sky || bounce.on;
    using set = pip__shader::set;
    // `solid` and `cutout` are pipelines of a pip__shader; `clusters`: how many each list can have
    auto draw_view = [&](int v, pip__pipeline set::*solid, pip__pipeline set::*cutout, const auto& clusters) {
        for (int list = 0; list < PIP__LISTS; list++) {
            if (!clusters[list]) continue;
            const set& shader = pip__shaders[list / PIP__FACES_COUNT].sets[extras];
            pip__faces faces = (pip__faces)(list % PIP__FACES_COUNT);
            pip__gpu_draw_commands(faces == PIP__FACES_CUTOUT ? shader.*cutout : shader.*solid, view_address(v), pip__geo.indices.buffer, frame.commands, scenes[v].first_command[list], frame.counts,
                                   v * sizeof(pip__gpu_counts) + list * sizeof(uint32_t), (uint32_t)clusters[list], faces);
        }
    };
    auto draw_see_through = [&](int v, pip__pipeline set::*mesh, pip__pipeline particle) {
        for (auto& run : see_through)
            if (run.particles) pip__gpu_draw(particle, view_address(v), run.count * 6, 1, run.first);
            else pip__gpu_draw_in_order(pip__shaders[run.shader].sets[extras].*mesh, view_address(v), pip__geo.indices.buffer, frame.commands, scenes[v].first_command[0] + queued.solid + run.first, run.count);
    };
    if (shadows) {
        pip__gpu_begin_shadow_pass(pip__r3d.shadow_map, PIP__CASCADE_SIZE * 2, keep);
        for (int c : redraw) {
            int x = c % 2 * PIP__CASCADE_SIZE, y = c / 2 * PIP__CASCADE_SIZE;
            pip__gpu_viewport(x, y, PIP__CASCADE_SIZE, PIP__CASCADE_SIZE);
            if (keep) pip__gpu_clear_depth(x, y, PIP__CASCADE_SIZE, PIP__CASCADE_SIZE);
            draw_view(PIP__VIEW_CASCADES + c, &set::shadow, &set::shadow_cutout, queued.clusters);
        }
        pip__gpu_end_shadow_pass(pip__r3d.shadow_map);
    }
    if (!lamps.views.empty()) {
        pip__gpu_begin_shadow_pass(pip__r3d.light_shadow_map, 4096, false);
        for (uint32_t i = 0; i < lamps.views.size(); i++) {
            const pip__light_view& view = lamps.views[i];
            pip__gpu_viewport(view.x, view.y, view.size, view.size);
            draw_view(PIP__VIEW_COUNT + i, &set::shadow, &set::shadow_cutout, view.clusters);
        }
        pip__gpu_end_shadow_pass(pip__r3d.light_shadow_map);
    }
    if (shadows || !lamps.views.empty()) pip__gpu_end_stage(pip__current, PIP__STAGE_SHADOWS);

    if (mirror_map) {
        pip__gpu_begin_reflection_pass(pip__current);
        float w = (float)std::max(width / 2, 1), h = (float)std::max(height / 2, 1);    // the size of the reflection picture
        int x = (int)(scene.mirror_part.x * w), y = (int)(scene.mirror_part.y * h);
        pip__gpu_scissor(x, y, (int)ceilf(scene.mirror_part.z * w) - x, (int)ceilf(scene.mirror_part.w * h) - y);
        draw_view(PIP__VIEW_MIRROR, &set::mirror, &set::mirror_cutout, queued.clusters);
        pip__gpu_draw(pip__r3d.mirror_sky, view_address(PIP__VIEW_MIRROR), 3);
        draw_see_through(PIP__VIEW_MIRROR, &set::mirror_see_through, pip__r3d.mirror_particle);
        pip__gpu_end_reflection_pass(pip__current);
        pip__gpu_end_stage(pip__current, PIP__STAGE_MIRROR);
    }

    pip__gpu_begin_pass(pip__current, PIP__PASS_SCENE);
    draw_view(PIP__VIEW_CAMERA, &set::solid, &set::cutout, queued.clusters);
    if (occlusion) {
        pip__gpu_pause_scene_pass(pip__current);
        for (int level = 0, w = width, h = height; level < pyramid_levels; level++) {
            w = (w + 1) / 2; h = (h + 1) / 2;
            pip__gpu_sync(PIP__USE_COMPUTE, PIP__USE_COMPUTE);
            pip__gpu_dispatch(pip__r3d.pyramid, frame.upload.address, (w * h + 127) / 128, level);
        }
        if (again) {
            pip__gpu_sync(PIP__USE_COMPUTE, PIP__USE_COMPUTE);
            pip__gpu_dispatch(pip__r3d.cull, view_address(PIP__VIEW_AGAIN), ((uint32_t)queued.solid + 127) / 128);
            pip__gpu_sync(PIP__USE_COMPUTE, PIP__USE_INDIRECT | PIP__USE_VERTEX);
        }
        pip__gpu_resume_scene_pass(pip__current);
        if (again) draw_view(PIP__VIEW_AGAIN, &set::solid, &set::cutout, queued.clusters);
    }
    if (!scene.transparent) pip__gpu_draw(pip__r3d.sky, frame.upload.address, 3);
    if (!see_through.empty()) {
        pip__gpu_go_see_through(pip__current);
        draw_see_through(PIP__VIEW_CAMERA, &set::see_through, pip__r3d.particle);
    }
    pip__gpu_end_scene_pass(pip__current);
    if (open_sky) {
        pip__gpu_read_scene_depth(pip__current, !see_through.empty());
        const uint32_t groups = (uint32_t)((width + 1) / 2 * ((height + 1) / 2) + 63) / 64;
        for (uint32_t pass : { 0, 1 }) {
            pip__gpu_sync(PIP__USE_COMPUTE | PIP__USE_FRAGMENT, PIP__USE_COMPUTE);
            pip__gpu_dispatch(pip__r3d.open_sky, frame.upload.address, groups, pass);
        }
        pip__gpu_sync(PIP__USE_COMPUTE, PIP__USE_FRAGMENT);
    }
    pip__gpu_sync(PIP__USE_COMPUTE, PIP__USE_COPY);
    pip__gpu_copy(frame.counts, frame.readback, counts_bytes);
    pip__gpu_sync(PIP__USE_COPY, PIP__USE_CPU);
    // Halve the picture again and again, then add the small ones back up into the larger: wide, smooth, and cheap.
    // The last argument is the texture to read; 0 = the scene.
    for (int i = 0; i < bloom_levels; i++) {
        pip__gpu_begin_texture_pass(bloom[i], false);
        pip__gpu_draw(pip__r3d.bloom_down, frame.upload.address, 3, 1, i ? bloom[i - 1] : 0);
        pip__gpu_end_texture_pass(bloom[i]);
    }
    for (int i = bloom_levels - 2; i >= 0; i--) {
        pip__gpu_begin_texture_pass(bloom[i], true);
        pip__gpu_draw(pip__r3d.bloom_up, frame.upload.address, 3, 1, bloom[i + 1]);
        pip__gpu_end_texture_pass(bloom[i]);
    }
    pip__gpu_begin_pass(pip__current, PIP__PASS_OVERLAY);
    pip__gpu_draw(pip__r3d.grade, frame.upload.address, 3);
    pip__gpu_end_pass();
    pip__gpu_end_stage(pip__current, PIP__STAGE_SCENE);

    frame.light_views = (uint32_t)lamps.views.size();
    frame.stats.instances = scene.instance_count;
    frame.stats.clusters = candidates;
    queued.clear();
    queued.rendered = frame.rendered = true;
    queued.cpu_ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
}

#endif // PIP_RENDERER_IMPL
