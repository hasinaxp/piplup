#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#include "common.glsl"
layout(set = 0, binding = 0) uniform sampler2D textures[];
layout(set = 0, binding = 0) uniform sampler2DMS multisampled[];    // the same table
layout(location = 0) in vec3 position;
layout(location = 1) in vec2 uv;
layout(location = 2) flat in uint particle;
layout(location = 3) flat in vec3 light;
layout(location = 0) out vec4 out_color;

void main() {
    Particle p = scene.particles.v[particle];
    vec2 d = uv * 2 - 1;
    float dot_shape = max(1 - dot(d, d), 0);
    vec4 texel = p.texture_id != 0 ? texture(textures[nonuniformEXT(p.texture_id)], uv) : vec4(1, 1, 1, dot_shape * dot_shape);
    float alpha = texel.a * p.color.a;

    // Fades out where it runs into something solid or into the camera, instead of being cut off in a line.
    float here = scene.near_plane / gl_FragCoord.z, fade = clamp(here / p.size, 0, 1);
    if (scene.in_mirror == 0) {
        float solid = scene.near_plane / max(texelFetch(multisampled[nonuniformEXT(scene.screen_depth)], ivec2(gl_FragCoord.xy), 0).r, 1e-9);
        fade = min(fade, clamp((solid - here) / (p.size * 0.5), 0, 1));
    }
    alpha *= fade;
    if (alpha <= 0) discard;
    float hides = alpha * (1 - p.additive);
    vec3 way = position - scene.camera.xyz;
    out_color = vec4(max(add_fog_over(texel.rgb * light * alpha, hides, normalize(way), length(way)), 0), hides);
}
