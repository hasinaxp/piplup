#version 460
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
layout(location = 0) out vec3 ray;

void main() {
    // One triangle covering the screen, at depth 0 = infinitely far (reversed depth).
    vec2 ndc = vec2(gl_VertexIndex == 2 ? 3 : -1, gl_VertexIndex == 1 ? 3 : -1);  // counter-clockwise on screen
    ray = scene.ray_forward.xyz + ndc.x * scene.ray_right.xyz - ndc.y * scene.ray_up.xyz;
    gl_Position = vec4(ndc, 0, 1);
}
