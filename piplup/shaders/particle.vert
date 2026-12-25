#version 460
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
// Two triangles per particle, turned towards the camera. first_draw is the first particle.
layout(location = 0) out vec3 out_position;
layout(location = 1) out vec2 out_uv;
layout(location = 2) flat out uint out_particle;
layout(location = 3) flat out vec3 out_light;

void main() {
    out_particle = first_draw + gl_VertexIndex / 6;
    Particle p = scene.particles.v[out_particle];
    vec2 corner = vec2[](vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, -1), vec2(1, 1), vec2(-1, 1))[gl_VertexIndex % 6];
    float c = cos(p.turn), s = sin(p.turn);
    vec2 at = vec2(corner.x * c - corner.y * s, corner.x * s + corner.y * c) * p.size * 0.5;
    out_position = p.position + normalize(scene.ray_right.xyz) * at.x + normalize(scene.ray_up.xyz) * at.y;
    out_uv = vec2(corner.x, -corner.y) * 0.5 + 0.5;
    // A puff of smoke has no one side: half the sun, and the sky from all around.
    // shortcut: smoke in the shade is as bright as in the sun; read the shadow map here if that shows
    vec3 around = mix(scene.sky_ground.rgb, mix(scene.sky_horizon.rgb, scene.sky_zenith.rgb, 0.5), 0.5) + scene.sun_color.rgb * 0.5 / 3.14159265;
    out_light = p.color.rgb * mix(vec3(1), around, p.lit);
    gl_Position = scene.view_proj * vec4(out_position, 1);
    gl_ClipDistance[0] = scene.in_mirror != 0 ? out_position.y - scene.mirror_height : 1;
}
