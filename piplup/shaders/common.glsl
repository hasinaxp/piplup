// Shared by every shader. The structs mirror pip__gpu_* in the .hpp files: change both together.
// The only descriptor set is the table of all textures: the scene's address arrives as a push constant and the
// scene holds the address of everything else.
#extension GL_EXT_buffer_reference : require

struct Vertex   { float px, py, pz, nx, ny, nz, u, v; };
struct Cluster  { vec4 sphere; vec3 cone_axis; float cone_cutoff; uint first_index, triangle_count, first_joint, joint_count;
                  vec4 lod_sphere, coarser_sphere; float lod_error, coarser_error, pad0, pad1; };
struct Instance { mat4 transform; uint tint_rg, tint_ba, first_bone, flags; uint first_cluster, skin_offset, first_candidate, material; };  // first_bone 0 = none; tint 16 bits each
const uint SEE_THROUGH = 1, BACKS = 2;  // Instance.flags. BACKS: shows only faces seen from behind
struct Particle { vec3 position; float size; vec4 color; float turn; uint texture_id; float additive, lit; };
struct Skin     { uint joints01, joints23, weights01, weights23; };  // 16 bits each
struct Material { vec3 color; float specular; vec3 emissive; float metallic; float roughness; uint texture_id; vec2 uv_scale;
                  uint normal_map; float normal_strength, translucency; uint flags;
                  uint surface_map, emissive_map; float occlusion, alpha_cutoff; float opacity, pad0, pad1, pad2; };
const uint TWO_SIDED = 1, NO_SHADOW = 2, MIRROR = 4, NO_REFLECTION = 8, CUTOUT = 16;  // Material.flags
struct Light    { vec3 position; float radius; vec3 color; float pad; };
struct Command  { uint index_count, instance_count, first_index, vertex_offset, instance; };  // VkDrawIndexedIndirectCommand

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
layout(buffer_reference, std430, buffer_reference_align = 4)  buffer Hidden { uint count; uint v[]; };
layout(buffer_reference, std430, buffer_reference_align = 16) buffer Counts { uint draws[4], triangles, see_through, pad0, pad1; };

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
    uint screen_depth, pad4, pad5, pad6;  // its depth: near_plane / distance
    uint first_command[4];  // the commands are four lists: front faces, both faces, mirrored transform, cutouts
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
};
layout(push_constant) uniform Push { Scene scene; uint first_draw; };

vec3 sky(vec3 dir) {
    vec3 above = mix(scene.sky_horizon.rgb, scene.sky_zenith.rgb, pow(max(dir.y, 0), 0.5));
    return mix(scene.sky_ground.rgb, above, smoothstep(-0.08, 0.02, dir.y));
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
