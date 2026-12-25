#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#include "common.glsl"
layout(set = 0, binding = 0) uniform sampler2D textures[];
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 in_normal;
layout(location = 2) flat in uint instance_index;
layout(location = 3) in vec2 uv;
layout(location = 0) out vec4 out_color;

// Which pipeline this is: a pip__look. Solid ones must not contain a discard: it slows down depth testing.
layout(constant_id = 0) const int LOOK = 0;
const int LOOK_CUTOUT = 1, LOOK_SEE_THROUGH = 2;

const float PI = 3.14159265;

// Light reflected to the eye from one direction: GGX specular + Lambert diffuse.
vec3 brdf(vec3 n, vec3 v, vec3 l, vec3 diffuse, vec3 f0, float f90, float alpha) {
    vec3 h = normalize(v + l);
    float nl = max(dot(n, l), 0), nv = max(dot(n, v), 1e-4), nh = max(dot(n, h), 0), vh = max(dot(v, h), 0);
    float a2 = alpha * alpha;
    float d = nh * nh * (a2 - 1) + 1;
    float D = a2 / (PI * d * d);
    float V = 0.5 / max(nl * sqrt(nv * nv * (1 - a2) + a2) + nv * sqrt(nl * nl * (1 - a2) + a2), 1e-5);
    vec3 F = f0 + (f90 - f0) * pow(1 - vh, 5);
    return (diffuse / PI * (1 - F) + D * V * F) * nl;
}

// How much sun arrives, 0 to 1: compares against the shadow map at 10 points on a small disc and averages.
float sunlight(vec3 n) {
    if (scene.shadow_map == 0) return 1;
    for (int c = 0; c < 4; c++) {
        float texel = scene.shadow_texel[c];
        // stepping off the surface along its normal stops it from shadowing itself
        vec3 p = (scene.shadow[c] * vec4(position + n * texel * 1.6, 1)).xyz;
        if (any(greaterThan(abs(p.xy), vec2(0.985)))) continue;
        const float SIZE = 4096;
        vec2 middle = (p.xy * 0.5 + 0.5 + vec2(c & 1, c >> 1)) * 0.5 * SIZE;
        float reach = clamp(0.045 / texel, 1.3, 4.0);
        float turn = 2 * PI * fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
        float lit = 0;
        for (int i = 0; i < 10; i++) {
            float a = turn + i * 2.39996323;
            vec2 at = middle + vec2(cos(a), sin(a)) * sqrt((i + 0.5) / 10) * reach - 0.5;
            vec2 f = fract(at);
            vec4 near = step(textureGather(textures[nonuniformEXT(scene.shadow_map)], (floor(at) + 1) / SIZE), vec4(p.z + texel * 0.0002));
            lit += mix(mix(near.w, near.z, f.x), mix(near.x, near.y, f.x), f.y);
        }
        float edge = c == 3 ? smoothstep(0.85, 0.985, max(abs(p.x), abs(p.y))) : 0;     // fades out, no hard end
        return mix(lit / 10, 1, edge);
    }
    return 1;
}

// Turns the normal by a normal map. The directions of u and v come from how position and uv change across
// the screen, so meshes need no tangents.
vec3 bend_normal(vec3 n, Material material) {
    vec3 dp1 = dFdx(position), dp2 = dFdy(position);
    vec2 d1 = dFdx(uv * material.uv_scale), d2 = dFdy(uv * material.uv_scale);
    vec3 a = cross(dp2, n), b = cross(n, dp1);
    vec3 t = a * d1.x + b * d2.x, bt = a * d1.y + b * d2.y;
    float size = max(dot(t, t), dot(bt, bt));
    if (size == 0) return n;
    vec3 m = texture(textures[nonuniformEXT(material.normal_map)], uv * material.uv_scale).xyz * 2 - 1;
    float s = material.normal_strength * inversesqrt(size) * sign(dot(cross(dp1, dp2), n));
    return normalize(t * m.x * s - bt * m.y * s + n * m.z);
}

// The scene as a level, slightly rough surface shows it. `n` carries the ripples: each of the 8 rays leaves in its
// own direction, and the reflection picture is read where that ray would arrive. On still water that is exact.
vec3 mirrored(vec3 n, vec3 v, float alpha) {
    vec3 from = vec3(position.x, scene.mirror_height, position.z), sum = vec3(0);
    float turn = 2 * PI * fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    for (int i = 0; i < 8; i++) {
        float a = turn + i * 2.39996323;
        vec3 facet = normalize(n + vec3(cos(a), 0, sin(a)) * sqrt((i + 0.5) / 8) * alpha * 1.5);
        vec3 dir = reflect(-v, facet);
        // Never lower than on still water: the faces of waves one can see tilt towards the eye and reflect upwards,
        // and lower down the picture has holes where the shore was cut off at the water line.
        dir = normalize(vec3(dir.x, max(dir.y, v.y), dir.z));
        vec4 p = scene.mirror * vec4(from + dir * 80, 1);           // 80 m: a guess at how far away things are
        vec2 at = p.xy / p.w * 0.5 + 0.5;
        vec2 inside = smoothstep(vec2(0), vec2(0.03), min(at, 1 - at));
        vec3 seen = textureLod(textures[nonuniformEXT(scene.mirror_map)], clamp(at, scene.mirror_part.xy, scene.mirror_part.zw), 0).rgb;
        sum += mix(sky(dir), seen, p.w > 0 ? inside.x * inside.y : 0);
    }
    return sum / 8;
}

void main() {
    vec3 n = normalize(in_normal);
    if (scene.debug_view == 1) {  // clusters
        uint h = instance_index * 2654435761u;  // here the vertex shader sends the cluster
        out_color = vec4(vec3(h >> 24, h >> 16 & 255u, h >> 8 & 255u) / 255 * (0.4 + 0.6 * abs(n.y)), 1);
        return;
    }
    Instance instance = scene.instances.v[instance_index];
    Material material = scene.materials.v[instance.material];
    vec4 texel = texture(textures[nonuniformEXT(material.texture_id)], uv * material.uv_scale);
    float coverage = 1;
    if (LOOK == LOOK_SEE_THROUGH) {
        // The backs and the fronts of a two-sided thing come as two instances, the backs first.
        bool behind = gl_FrontFacing == (determinant(mat3(instance.transform)) < 0);
        if (behind != ((instance.flags & BACKS) != 0)) discard;
    }
    if (LOOK == LOOK_CUTOUT) {
        // The edge is one pixel wide at any distance, and the 4 samples of each pixel make it smooth (alpha to coverage).
        coverage = clamp((texel.a - material.alpha_cutoff) / max(fwidth(texel.a), 1e-4) + 0.5, 0, 1);
        if (coverage == 0) discard;
    }
    if (material.normal_map != 0) n = bend_normal(n, material);
    vec3 v = normalize(scene.camera.xyz - position);
    if ((material.flags & TWO_SIDED) != 0 && dot(n, v) < 0) n = -n;
    if (scene.debug_view == 2) { out_color = vec4(n * 0.5 + 0.5, coverage); return; }  // normals
    if (material.surface_map != 0) {
        vec3 surface = texture(textures[nonuniformEXT(material.surface_map)], uv * material.uv_scale).rgb;
        material.roughness *= surface.g;
        material.metallic *= surface.b;
        material.occlusion *= 1 - surface.r;
    } else material.occlusion = 0;
    if (material.emissive_map != 0) material.emissive *= texture(textures[nonuniformEXT(material.emissive_map)], uv * material.uv_scale).rgb;
    vec4 tint = vec4(unpackUnorm2x16(instance.tint_rg), unpackUnorm2x16(instance.tint_ba));
    vec3 albedo = texel.rgb * material.color * tint.rgb;
    float roughness = clamp(material.roughness, 0.045, 1);
    float alpha = roughness * roughness;
    vec3 f0 = mix(vec3(0.04 * material.specular), albedo, material.metallic);
    float f90 = mix(material.specular, 1, material.metallic);  // reflection at grazing angles
    // Glass lets light through but shines like anything else, so its opacity only dims the diffuse part.
    float opacity = LOOK == LOOK_SEE_THROUGH ? material.opacity : 1;
    vec3 diffuse = albedo * (1 - material.metallic) * opacity;

    float to_sun = dot(n, scene.to_sun.xyz);
    float sun = to_sun > 0 || material.translucency > 0 ? sunlight(n) : 0;
    vec3 light = material.emissive + brdf(n, v, scene.to_sun.xyz, diffuse, f0, f90, alpha) * scene.sun_color.rgb * sun;
    light += diffuse / PI * material.translucency * max(-to_sun, 0) * scene.sun_color.rgb * sun;    // through the leaf

    for (uint i = 0; i < scene.light_count; i++) {
        Light l = scene.lights.v[i];
        vec3 to = l.position - position;
        float d2 = dot(to, to), x = d2 / (l.radius * l.radius);
        if (x >= 1) continue;
        float window = (1 - x * x) * (1 - x * x);  // reaches exactly zero at the radius
        light += brdf(n, v, to / sqrt(max(d2, 1e-8)), diffuse, f0, f90, alpha) * l.color * window / max(d2, 0.01);
    }

    // Ambient from the analytic sky. Environment BRDF fit: Karis, "PBR on Mobile".
    vec3 ambient = mix(scene.sky_ground.rgb, mix(scene.sky_horizon.rgb, scene.sky_zenith.rgb, 0.5), n.y * 0.5 + 0.5);
    vec4 r = roughness * vec4(-1, -0.0275, -0.572, 0.022) + vec4(1, 0.0425, 1.04, -0.04);
    float nv = max(dot(n, v), 0);
    float a004 = min(r.x * r.x, exp2(-9.28 * nv)) * r.x + r.y;
    vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
    vec3 around = (material.flags & MIRROR) != 0 && scene.mirror_map != 0 ? mirrored(n, v, alpha)
                                                                         : mix(sky(reflect(-v, n)), ambient, roughness);
    vec3 shine = f0 * ab.x + f90 * ab.y;
    light += (diffuse * ambient + around * shine) * (1 - material.occlusion);

    float away = distance(scene.camera.xyz, position);
    if (LOOK == LOOK_SEE_THROUGH) {
        float there = texel.a * tint.a;             // where the texture has nothing, or while fading out, not even a shine
        float alpha = (1 - (1 - opacity) * (1 - dot(shine, vec3(1.0 / 3)))) * there;    // what is reflected does not come through
        out_color = vec4(max(add_fog_over(min(light, 60000) * there, alpha, -v, away), 0), alpha);
    } else {
        out_color = vec4(keep_light(add_fog(light, -v, away)), coverage);
    }
}
