#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#include "common.glsl"
// Turns the finished scene, in linear light, into the picture on screen.
layout(set = 0, binding = 0) uniform sampler2D textures[];
layout(set = 0, binding = 0) uniform sampler2DMS multisampled[];    // the same table
layout(location = 0) out vec4 out_color;

// ACES filmic fit (Narkowicz)
vec3 tonemap(vec3 c) { return clamp(c * (2.51 * c + 0.03) / (c * (2.43 * c + 0.59) + 0.14), 0, 1); }

vec3 to_srgb(vec3 c)   { return mix(c * 12.92, 1.055 * pow(c, vec3(1 / 2.4)) - 0.055, step(0.0031308, c)); }
vec3 from_srgb(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(0.04045, c)); }

void main() {
    // Each sample is tone mapped before averaging: otherwise one very bright sample wins and edges turn jagged.
    vec3 sum = vec3(0), glow = vec3(0);
    float alpha = 0;
    if (scene.bloom > 0) glow = textureLod(textures[nonuniformEXT(scene.bloom_map)], gl_FragCoord.xy / textureSize(multisampled[nonuniformEXT(scene.screen)]), 0).rgb;
    for (int i = 0; i < 4; i++) {
        vec4 texel = texelFetch(multisampled[nonuniformEXT(scene.screen)], ivec2(gl_FragCoord.xy), i);
        vec3 c = texel.rgb;
        alpha += texel.a / 4;
        if (scene.debug_view != 0) { sum += c; continue; }
        c = mix(c, glow, scene.bloom);      // light is spread, not added: the picture gets no brighter
        c *= scene.balance.rgb * scene.exposure;
        if (scene.balance.w != 1) c = pow(c / 0.18, vec3(scene.balance.w)) * 0.18;      // turns around middle grey
        sum += tonemap(c);
    }
    if (scene.transparent == 0) alpha = 1;
    vec3 c = sum / 4 / max(alpha, 1e-4);
    if (scene.debug_view == 0) {
        c = max(mix(vec3(dot(c, vec3(0.2126, 0.7152, 0.0722))), c, scene.shadows.w), 0);
        c = to_srgb(c);         // from here on even steps look even, which is what one grades by
        c = pow(clamp(c * scene.highlights.rgb + scene.shadows.rgb, 0, 1), 1 / scene.midtones.rgb);
        if (scene.lut != 0) {
            // A cube of colours, cut into slices of equal blue that lie side by side.
            float n = scene.lut_size, slice = c.b * (n - 1), left = min(floor(slice), n - 2);
            vec2 at = (c.rg * (n - 1) + 0.5) / vec2(n * n, n);
            c = mix(textureLod(textures[nonuniformEXT(scene.lut)], at + vec2(left / n, 0), 0).rgb,
                    textureLod(textures[nonuniformEXT(scene.lut)], at + vec2((left + 1) / n, 0), 0).rgb, slice - left);
        }
        c = from_srgb(c);       // the window encodes it again
    }
    out_color = vec4(c, 1) * alpha;
}
