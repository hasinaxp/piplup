// Shared by every shader. The structs mirror pip__gpu_* in the .hpp files: change both together.
// The only descriptor set is the table of all textures: the scene's address arrives as a push constant and the
// scene holds the address of everything else.
#extension GL_EXT_buffer_reference : require

struct Vertex   { float px, py, pz, nx, ny, nz, u, v; };
struct Cluster  { vec4 sphere; vec3 cone_axis; float cone_cutoff; uint first_index, triangle_count, first_joint, joint_count;
                  vec4 lod_sphere, coarser_sphere; float lod_error, coarser_error, pad0, pad1; };
struct Instance { mat4 transform; uint tint_rg, tint_ba, first_bone, flags; uint first_cluster, skin_offset, first_candidate, material; vec4 custom; };  // first_bone 0 = none; tint 16 bits each
const uint SEE_THROUGH = 1, BACKS = 2, LIST_SHIFT = 8;  // Instance.flags. BACKS: shows only faces seen from behind. From LIST_SHIFT on: which list of commands
struct Particle { vec3 position; float size; vec4 color; float turn; uint texture_id; float additive, lit; };
struct Skin     { uint joints01, joints23, weights01, weights23; };  // 16 bits each
struct Material { vec3 color; float specular; vec3 emissive; float metallic; float roughness; uint texture_id; vec2 uv_scale;
                  uint normal_map; float normal_strength, translucency; uint flags;
                  uint surface_map, emissive_map; float occlusion, alpha_cutoff; float opacity, reach; uint extra_map, pad0; vec4 params[2]; };  // reach: how far its shader moves vertices
const uint TWO_SIDED = 1, NO_SHADOW = 2, MIRROR = 4, NO_REFLECTION = 8, CUTOUT = 16;  // Material.flags
struct Light    { vec3 position; float radius; vec3 color; uint shadow; vec3 direction; float cone_scale; float cone_offset, texel, pad0, pad1; };
struct LightShadow { mat4 place; vec4 area; };   // where in the shadow picture a point is; the part of it that is ours, 0 to 1
struct Command  { uint index_count, instance_count, first_index, vertex_offset, instance; };  // VkDrawIndexedIndirectCommand

const uint LISTS = 64;  // of commands: for each of 16 shaders front faces, both faces, mirrored transform, cutouts

layout(buffer_reference, std430, buffer_reference_align = 4)  readonly buffer Vertices  { Vertex   v[]; };
layout(buffer_reference, std430, buffer_reference_align = 4)  readonly buffer Indices   { uint     v[]; };
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer Clusters  { Cluster  v[]; };
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer Instances { Instance v[]; };
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer Materials { Material v[]; };
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer Lights    { Light    v[]; };
layout(buffer_reference, std430, buffer_reference_align = 4)  readonly buffer Skins     { Skin     v[]; };
layout(buffer_reference, std430, buffer_reference_align = 4)  readonly buffer Joints    { uint     v[]; };
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer Bones     { mat4     v[]; };
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer Particles { Particle v[]; };
layout(buffer_reference, std430, buffer_reference_align = 4)  buffer Commands { Command v[]; };
layout(buffer_reference, std430, buffer_reference_align = 4)  buffer Pyramid { float v[]; };
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer LightShadows { LightShadow v[]; };
layout(buffer_reference, std430, buffer_reference_align = 4)  buffer LightGrid { uint v[]; };
layout(buffer_reference, std430, buffer_reference_align = 4)  buffer OpenSky { uint v[]; };
struct Probe { ivec3 cell; int updates; };      // updates below 0: it is inside something
layout(buffer_reference, std430, buffer_reference_align = 16) buffer Probes { Probe v[]; };
layout(buffer_reference, std430, buffer_reference_align = 16) buffer ProbeRays { vec4 v[]; };       // light, distance
layout(buffer_reference, std430, buffer_reference_align = 8)  buffer ProbeLight { uvec2 v[]; };     // as in the texture: half floats
layout(buffer_reference, std430, buffer_reference_align = 4)  buffer ProbeDistance { uint v[]; };
layout(buffer_reference, std430, buffer_reference_align = 4)  buffer Hidden { uint count; uint v[]; };
layout(buffer_reference, std430, buffer_reference_align = 16) buffer Counts { uint draws[LISTS], triangles, see_through, pad0, pad1; };

layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer Scene {
    mat4 view_proj;
    vec4 planes[5];                      // left right bottom top near; the far plane is at infinity
    vec4 camera;                         // xyz position
    vec4 ray_right, ray_up, ray_forward; // view ray = forward + ndc.x * right - ndc.y * up
    vec4 to_sun, sun_color;
    vec4 sky_zenith, sky_horizon, sky_ground;
    uint instance_count, candidate_count, light_count, debug_view;
    float exposure; uint culling; float min_radius;  // above 0 only when drawing a shadow map
    uint shadow_map;  // 0 = no shadows
    Vertices vertices;   Indices indices;
    Clusters clusters;   Instances instances;
    Materials materials; Lights lights;
    Commands commands; Counts counts;
    Skins skins; Joints joints;
    Bones bones; Particles particles;
    mat4 shadow[4]; vec4 shadow_texel;
    float fog_density, fog_height, clouds;
    uint mirror_map;     // the reflection to read, 0 = none
    mat4 mirror;         // where in it a point is
    float mirror_height; uint in_mirror;  // in_mirror: this view is drawing the reflection
    float near_plane; uint screen;        // screen: the scene's picture, 4 samples a pixel
    uint screen_depth;   // its depth: see distance_at
    float ortho_range;   // above 0: a camera without perspective, that sees this many metres deep
    float time;          // seconds
    uint transparent;    // no sky; the picture gets an alpha, and colours multiplied by it
    uint first_command[LISTS];
    vec4 mirror_part;    // the corners of the part of the reflection that is drawn, 0 to 1
    vec4 balance;        // colour grading: see pip_grade. w = contrast
    vec4 shadows;        // w = saturation
    vec4 midtones, highlights;
    uint lut, lut_size, bloom_map; float bloom;
    vec4 shadow_hole;    // for a shadow map: middle and half size of what it leaves out, and 1 / its radius
    mat4 old_view_proj;  // of the frame the pyramid was made from, until it is made again
    Pyramid pyramid;     // see pyramid.comp
    Hidden hidden;       // candidates that looked hidden in the frame before
    uint width, height;  // of the screen
    uint occlusion;      // see cull.comp
    float lod_scale;     // times metres of error, over the distance: above 1 is too much
    LightShadows light_shadows;  // Light.shadow - 1 is the first of a light
    LightGrid light_grid;        // see lights.comp
    uint light_shadow_map, light_words;     // light_words: how many times 32 lights
    float occlusion_radius, pixels_per_metre;    // the second at 1 m distance
    OpenSky open_sky;    // see occlusion.comp; first the unfinished ones
    uint has_open_sky;   // that of the frame before is there, seen by old_view_proj
    uint has_probes;     // global illumination: see probes.glsl and bounce.comp
    ivec4 probe_start;   // the lowest cell
    float probe_spacing; uint probe_frame, probes_are_new, probe_light;
    uint probe_distance, pad7;
    uvec2 ray_world;     // address of what rays can hit
    Probes probes; ProbeRays probe_rays;
    ProbeLight probe_light_texels; ProbeDistance probe_distance_texels;
    Indices ray_indices; uint pad8, pad9;
};
layout(push_constant) uniform Push { Scene scene; uint first_draw; };

// How far ahead of the camera something with this depth is. All depths are 1 at the near plane and 0 far away.
float distance_at(float depth) {
    return scene.ortho_range > 0 ? scene.near_plane + (1 - depth) * scene.ortho_range : scene.near_plane / max(depth, 1e-9);
}
// The cells of the light grid get deeper with distance, from 0.5 m to 500 m; the last one goes on for ever.
const uvec3 LIGHT_CELLS = uvec3(16, 9, 24);
float light_cell_start(uint z) { return 0.5 * pow(1000, float(z - 1) / (LIGHT_CELLS.z - 2)); }
uint light_cell(vec3 point) {
    vec4 p = scene.view_proj * vec4(point, 1);
    uvec2 at = uvec2(clamp((p.xy / p.w * 0.5 + 0.5) * LIGHT_CELLS.xy, vec2(0), vec2(LIGHT_CELLS.xy - 1)));
    float ahead = dot(point - scene.camera.xyz, normalize(scene.ray_forward.xyz));
    uint z = ahead < 0.5 ? 0 : min(uint(log(ahead * 2) / log(1000) * (LIGHT_CELLS.z - 2)) + 1, LIGHT_CELLS.z - 1);
    return ((z * LIGHT_CELLS.y + at.y) * LIGHT_CELLS.x + at.x) * scene.light_words;
}

// From the camera to a point: the direction, and in w the distance. Without perspective all directions are the same.
vec4 look_at(vec3 point) {
    vec3 way = point - scene.camera.xyz;
    if (scene.ortho_range > 0) return vec4(scene.ray_forward.xyz, max(dot(way, scene.ray_forward.xyz), 0));
    return vec4(normalize(way), length(way));
}

vec3 sky(vec3 dir) {
    vec3 above = mix(scene.sky_horizon.rgb, scene.sky_zenith.rgb, pow(max(dir.y, 0), 0.5));
    return mix(scene.sky_ground.rgb, above, smoothstep(-0.08, 0.02, dir.y));
}

// The ambient light from the open sky on a surface that faces n.
vec3 outdoors(vec3 n) {
    return mix(scene.sky_ground.rgb, mix(scene.sky_horizon.rgb, scene.sky_zenith.rgb, 0.5), n.y * 0.5 + 0.5);
}

// The air between the camera and a point `distance` along `dir`: thins out with height, scatters blue most, and
// glows around the sun. Without it far things look like models standing close by.
vec3 add_fog(vec3 color, vec3 dir, float distance) {
    if (scene.fog_density == 0) return color;
    float climb = dir.y * distance / scene.fog_height;
    float thinning = abs(climb) < 1e-3 ? 1 : (1 - exp(-min(climb, 60))) / climb;
    float amount = scene.fog_density * exp(-scene.camera.y / scene.fog_height) * distance * thinning;
    vec3 through = exp(-min(amount, 60) * vec3(0.75, 1.0, 1.35));
    float facing_sun = max(dot(dir, scene.to_sun.xyz), 0);
    vec3 air = mix(scene.sky_horizon.rgb, scene.sky_zenith.rgb, 0.18) * 0.92 + scene.sun_color.rgb * (0.10 * pow(facing_sun, 6));
    return color * through + air * (1 - through);
}

// The same for something see-through: `color` is what it adds to the picture, `alpha` how much it hides.
vec3 add_fog_over(vec3 color, float alpha, vec3 dir, float distance) {
    return add_fog(color, dir, distance) - (1 - alpha) * add_fog(vec3(0), dir, distance);
}

// Pictures are kept in linear light until grade.frag. Reflections are blurred by a few rays, so there no pixel may outshine all others.
vec3 keep_light(vec3 c) { return clamp(c, 0, scene.in_mirror != 0 ? 60 : 60000); }
