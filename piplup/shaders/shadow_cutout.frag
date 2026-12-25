#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#include "common.glsl"
// Makes the holes of cutout materials in shadow maps. Everything solid is drawn there without a fragment shader.
layout(set = 0, binding = 0) uniform sampler2D textures[];
layout(location = 2) flat in uint instance_index;
layout(location = 3) in vec2 uv;

void main() {
    if (scene.debug_view == 1) return;  // here the vertex shader sends the cluster
    Material material = scene.materials.v[scene.instances.v[instance_index].material];
    if (texture(textures[nonuniformEXT(material.texture_id)], uv * material.uv_scale).a < material.alpha_cutoff) discard;
}
