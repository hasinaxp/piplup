#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#include "common.glsl"
// Makes the holes of cutout materials in shadow maps. Everything solid is drawn there without a fragment shader.
#include "surface.glsl"
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 in_normal;
layout(location = 2) flat in uint instance_index;
layout(location = 3) in vec2 uv;
#ifdef CUSTOM_SURFACE
#define PIXEL
float behind() { return 1e9; }
#include "custom.glsl"
#endif

void main() {
    if (scene.debug_view == 1) return;  // here the vertex shader sends the cluster
    Instance instance = scene.instances.v[instance_index];
    Material material = scene.materials.v[instance.material];
    vec4 texel = picture(material.texture_id, uv * material.uv_scale);
#ifdef CUSTOM_SURFACE
    vec4 look = look_at(position);
    Surface s = Surface(position, -look.xyz, look.w, uv, material.params, instance.custom, material.extra_map, texel.rgb * material.color, normalize(in_normal),
                        texel.a, 1, material.metallic, material.roughness, material.specular, material.occlusion, material.translucency, material.emissive);
    surface(s);
    texel.a = s.alpha;
#endif
    if (texel.a < material.alpha_cutoff) discard;
}
