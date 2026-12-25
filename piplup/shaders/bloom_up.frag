#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#include "common.glsl"
// Blurs a smaller picture (first_draw) and blends it over the next larger one.
layout(set = 0, binding = 0) uniform sampler2D textures[];
layout(location = 0) out vec4 out_color;

const float WIDE = 0.65;    // how much of each step comes from the smaller picture: more = the glow reaches further

void main() {
    vec2 texel = 1.0 / textureSize(textures[nonuniformEXT(first_draw)], 0), at = gl_FragCoord.xy * 0.5 * texel;
    vec3 sum = vec3(0);
    for (int y = -1; y <= 1; y++)
        for (int x = -1; x <= 1; x++)
            sum += textureLod(textures[nonuniformEXT(first_draw)], at + vec2(x, y) * texel, 0).rgb * ((2 - abs(x)) * (2 - abs(y)) / 16.0);
    out_color = vec4(sum * WIDE, WIDE);
}
