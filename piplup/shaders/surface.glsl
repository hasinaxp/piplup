// What a shader of your own can see and change: see core/shader.hpp for how to use one. The names here are all there is
// to know, next to those in common.glsl: scene.time, scene.to_sun, sky(direction)...
layout(set = 0, binding = 0) uniform sampler2D textures[];
layout(set = 0, binding = 0) uniform sampler2DMS multisampled[];    // the same table

struct Surface {
    // given; changing these does nothing
    vec3 position;          // in the world, metres
    vec3 view;              // from here to the camera, length 1
    float distance;         // to the camera
    vec2 uv;                // as in the mesh, without uv_scale
    vec4 params[2];         // from pip_material_desc
    vec4 custom;            // from pip_draw_desc
    uint extra_map;         // likewise from the material: read it with picture(s.extra_map, uv)
    // as the material and its textures say; change what you like
    vec3 color;             // linear
    vec3 normal;            // length 1
    float alpha;            // with alpha_cutoff: a hole where it is lower. When see-through: 0 = nothing there
    float opacity;          // only when see-through: how much of what is behind is hidden; shine stays
    float metallic, roughness, specular;
    float occlusion;        // 0 to 1: how much light from all around is kept off
    float translucency;
    vec3 emissive;
};

// What void vertex(inout Point p) can move. pip_material_desc.reach must say how far it goes at most.
struct Point {
    vec3 position, normal;  // in the world; the normal has any length
    vec2 uv;
    vec4 params[2], custom;
};

vec4 picture(uint map, vec2 uv) { return texture(textures[nonuniformEXT(map)], uv); }
