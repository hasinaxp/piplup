#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#include "common.glsl"
// Halves a picture for the bloom (Jimenez, "Next Generation Post Processing in Call of Duty"). first_draw is the
// texture to read; 0 = the scene.
layout(set = 0, binding = 0) uniform sampler2D textures[];
layout(set = 0, binding = 0) uniform sampler2DMS multisampled[];    // the same table
layout(location = 0) out vec4 out_color;

void main() {
    if (first_draw == 0) {
        // Very bright samples count for less. Otherwise a single glittering pixel makes the whole glow flicker as it moves.
        ivec2 last = textureSize(multisampled[nonuniformEXT(scene.screen)]) - 1, from = ivec2(gl_FragCoord.xy) * 2;
        vec4 sum = vec4(0);
        for (int i = 0; i < 16; i++) {
            vec3 c = texelFetch(multisampled[nonuniformEXT(scene.screen)], min(from + ivec2(i & 1, i >> 1 & 1), last), i >> 2).rgb;
            if (any(isnan(c))) continue;    // one of these would spread over the screen
            sum += vec4(c, 1) / (1 + dot(c, vec3(0.2126, 0.7152, 0.0722)) * scene.exposure * 0.1);
        }
        out_color = vec4(sum.rgb / max(sum.a, 1e-9), 1);
        return;
    }
    // 13 places between pixels: the middle four count half, the four squares around it share the rest.
    vec2 texel = 1.0 / textureSize(textures[nonuniformEXT(first_draw)], 0), at = gl_FragCoord.xy * 2 * texel;
    vec3 sum = vec3(0);
    for (int y = -2; y <= 2; y++)
        for (int x = -2; x <= 2; x++) {
            if (((x + y) & 1) != 0) continue;
            float weight = abs(x) == 1 ? 0.125 : x == 0 && y == 0 ? 0.125 : x == 0 || y == 0 ? 0.0625 : 0.03125;
            sum += textureLod(textures[nonuniformEXT(first_draw)], at + vec2(x, y) * texel, 0).rgb * weight;
        }
    out_color = vec4(sum, 1);
}
