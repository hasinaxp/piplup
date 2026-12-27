#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#include "common.glsl"
#include "surface.glsl"
#include "probes.glsl"
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 in_normal;
layout(location = 2) flat in uint instance_index;
layout(location = 3) in vec2 uv;
layout(location = 0) out vec4 out_color;

// Which pipeline this is: a pip__look. Solid ones must not contain a discard: it slows down depth testing.
layout(constant_id = 0) const int LOOK = 0;
const int LOOK_CUTOUT = 1, LOOK_SEE_THROUGH = 2;
// Frames without lamps, ambient occlusion and global illumination use pipelines without the code for them: just having it there makes every
// pixel slower.
layout(constant_id = 1) const bool EXTRAS = true;

const float PI = 3.14159265;

#if defined(CUSTOM_SURFACE) || defined(CUSTOM_LIGHTING)
#define PIXEL
// Metres from here to the solid thing behind this pixel. Only known for see-through materials, and not in reflections.
float behind() {
    if (LOOK != LOOK_SEE_THROUGH || scene.in_mirror != 0) return 1e9;
    return max(distance_at(texelFetch(multisampled[nonuniformEXT(scene.screen_depth)], ivec2(gl_FragCoord.xy), 0).r) - distance_at(gl_FragCoord.z), 0);
}
#include "custom.glsl"
#endif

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

// How much of a lamp arrives, 0 to 1. A spotlight has one picture of what it sees, others six, one to each side.
float lamplight(Light l, vec3 to, vec3 n) {
    if (l.shadow == 0) return 1;
    uint index = l.shadow - 1;
    vec3 d = -to, size = abs(d);
    if (l.cone_scale == 0) index += size.x >= size.y && size.x >= size.z ? (d.x > 0 ? 0 : 1) : size.y >= size.z ? (d.y > 0 ? 2 : 3) : (d.z > 0 ? 4 : 5);
    LightShadow s = scene.light_shadows.v[index];
    float texel = max(size.x, max(size.y, size.z)) * l.texel;               // in metres, at this distance
    if (dot(n, to) < 0) n = -n;
    vec4 p = s.place * vec4(position + n * texel * 2 + to * 0.002, 1);      // off the surface, as in sunlight()
    vec3 at = p.xyz / p.w;
    const float SIZE = 4096;
    float turn = 2 * PI * fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))), lit = 0;
    for (int i = 0; i < 8; i++) {
        float a = turn + i * 2.39996323;
        vec2 uv = clamp(at.xy + vec2(cos(a), sin(a)) * sqrt((i + 0.5) / 8) * 1.8 / SIZE, s.area.xy, s.area.zw) * SIZE - 0.5, f = fract(uv);
        vec4 near = step(textureGather(textures[nonuniformEXT(scene.light_shadow_map)], (floor(uv) + 1) / SIZE), vec4(at.z));
        lit += mix(mix(near.w, near.z, f.x), mix(near.x, near.y, f.x), f.y);
    }
    return lit / 8;
}

// How much of the sky above this point is not blocked by things close by. Found from the depth of the frame before, so look
// for where the point was then. What was hidden then takes over from its neighbours.
float open_sky() {
    if (!EXTRAS || scene.has_open_sky == 0) return 1;
    vec4 p = scene.old_view_proj * vec4(position, 1);
    float ahead = scene.ortho_range > 0 ? distance_at(p.z) : p.w;
    ivec2 size = (ivec2(scene.width, scene.height) + 1) / 2;
    if (ahead <= 0) return 1;
    vec2 at = (p.xy / p.w * 0.5 + 0.5) * vec2(scene.width, scene.height) / 2 - 0.25, f = fract(at);     // each was found at the first of 2x2 pixels
    if (any(lessThan(at, vec2(-1))) || any(greaterThan(at, vec2(size)))) return 1;
    float sum = 0, weights = 0;
    for (int i = 0; i < 4; i++) {
        ivec2 o = ivec2(i & 1, i >> 1), c = clamp(ivec2(floor(at)) + o, ivec2(0), size - 1);
        vec2 there = unpackHalf2x16(scene.open_sky.v[size.x * size.y + c.y * size.x + c.x]);
        vec2 w = mix(1 - f, f, vec2(o));
        float weight = (w.x * w.y + 0.01) * max(1 - abs(there.y - ahead) / (ahead * 0.05), 1e-4);
        sum += there.x * weight;
        weights += weight;
    }
    return sum / weights;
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
#ifndef CUSTOM_SURFACE
    if (LOOK == LOOK_CUTOUT) {
        // The edge is one pixel wide at any distance, and the 4 samples of each pixel make it smooth (alpha to coverage).
        coverage = clamp((texel.a - material.alpha_cutoff) / max(fwidth(texel.a), 1e-4) + 0.5, 0, 1);
        if (coverage == 0) discard;
    }
#endif
    if (material.normal_map != 0) n = bend_normal(n, material);
    vec4 look = look_at(position);
    vec3 v = -look.xyz;
    if ((material.flags & TWO_SIDED) != 0 && dot(n, v) < 0) n = -n;
    if (scene.debug_view == 2) { out_color = vec4(n * 0.5 + 0.5, coverage); return; }  // normals
    if (material.surface_map != 0) {
        vec3 map = texture(textures[nonuniformEXT(material.surface_map)], uv * material.uv_scale).rgb;
        material.roughness *= map.g;
        material.metallic *= map.b;
        material.occlusion *= 1 - map.r;
    } else material.occlusion = 0;
    if (material.emissive_map != 0) material.emissive *= texture(textures[nonuniformEXT(material.emissive_map)], uv * material.uv_scale).rgb;
    vec4 tint = vec4(unpackUnorm2x16(instance.tint_rg), unpackUnorm2x16(instance.tint_ba));
    vec3 albedo = texel.rgb * material.color * tint.rgb;
#if defined(CUSTOM_SURFACE) || defined(CUSTOM_LIGHTING)
    Surface s = Surface(position, v, look.w, uv, material.params, instance.custom, material.extra_map, albedo, n, texel.a, material.opacity,
                        material.metallic, material.roughness, material.specular, material.occlusion, material.translucency, material.emissive);
#endif
#ifdef CUSTOM_SURFACE
    surface(s);
    albedo = s.color; n = s.normal; texel.a = s.alpha; material.opacity = s.opacity;
    material.metallic = s.metallic; material.roughness = s.roughness; material.specular = s.specular;
    material.occlusion = s.occlusion; material.translucency = s.translucency; material.emissive = s.emissive;
    if (LOOK == LOOK_CUTOUT) {
        coverage = clamp((texel.a - material.alpha_cutoff) / max(fwidth(texel.a), 1e-4) + 0.5, 0, 1);
        if (coverage == 0) discard;
    }
#endif
    float roughness = clamp(material.roughness, 0.045, 1);
    float alpha = roughness * roughness;
    vec3 f0 = mix(vec3(0.04 * material.specular), albedo, material.metallic);
    float f90 = mix(material.specular, 1, material.metallic);  // reflection at grazing angles
    // Glass lets light through but shines like anything else, so its opacity only dims the diffuse part.
    float opacity = LOOK == LOOK_SEE_THROUGH ? material.opacity : 1;
    vec3 diffuse = albedo * (1 - material.metallic) * opacity;

    float to_sun = dot(n, scene.to_sun.xyz);
#ifdef CUSTOM_LIGHTING
    vec3 light = material.emissive + lighting(s, scene.to_sun.xyz, scene.sun_color.rgb * sunlight(n)) * opacity;
#else
    float sun = to_sun > 0 || material.translucency > 0 ? sunlight(n) : 0;
    vec3 light = material.emissive + brdf(n, v, scene.to_sun.xyz, diffuse, f0, f90, alpha) * scene.sun_color.rgb * sun;
    light += diffuse / PI * material.translucency * max(-to_sun, 0) * scene.sun_color.rgb * sun;    // through the leaf
#endif

    if (EXTRAS && scene.light_words > 0) {
    uint cell = light_cell(position);
    for (uint word = 0; word < scene.light_words; word++)
    for (uint bits = scene.light_grid.v[cell + word]; bits != 0; bits &= bits - 1) {
        Light l = scene.lights.v[word * 32 + findLSB(bits)];
        vec3 to = l.position - position;
        float d2 = dot(to, to), x = d2 / (l.radius * l.radius);
        if (x >= 1) continue;
        float window = (1 - x * x) * (1 - x * x);  // reaches exactly zero at the radius
        vec3 dir = to / sqrt(max(d2, 1e-8));
        float cone = clamp(l.cone_scale * -dot(dir, l.direction) + l.cone_offset, 0, 1);    // 1 when it shines all round
        window *= cone * cone;
        if (window <= 0) continue;
#ifdef CUSTOM_LIGHTING
        light += lighting(s, dir, l.color * window * lamplight(l, to, n) / max(d2, 0.01)) * opacity;
#else
        float facing = dot(n, dir);
        if (facing <= 0 && material.translucency <= 0) continue;
        window *= lamplight(l, to, n);
        vec3 arrives = l.color * window / max(d2, 0.01);
        light += brdf(n, v, dir, diffuse, f0, f90, alpha) * arrives;
        light += diffuse / PI * material.translucency * max(-facing, 0) * arrives;          // through the leaf
#endif
    }
    }

    // Ambient from the analytic sky. Environment BRDF fit: Karis, "PBR on Mobile".
    vec3 ambient = outdoors(n), mirror_way = reflect(-v, n), sharp = sky(mirror_way), blurred = ambient;
    if (EXTRAS && scene.has_probes != 0) {
        vec3 found;
        vec4 found_there;
        float known = probe_light(position, n, v, mirror_way, found, found_there);
        // The probes are too blurry for sharp reflections, but they know how much of the sky is in that direction.
        sharp = mix(sharp, mix(found_there.rgb, sharp, found_there.a), known);
        ambient = mix(ambient, found, known);
        blurred = mix(blurred, found_there.rgb, known);
    }
    vec4 r = roughness * vec4(-1, -0.0275, -0.572, 0.022) + vec4(1, 0.0425, 1.04, -0.04);
    float nv = max(dot(n, v), 0);
    float a004 = min(r.x * r.x, exp2(-9.28 * nv)) * r.x + r.y;
    vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
    vec3 around = (material.flags & MIRROR) != 0 && scene.mirror_map != 0 ? mirrored(n, v, alpha)
                                                                         : mix(sharp, blurred, roughness);
    vec3 shine = f0 * ab.x + f90 * ab.y;
    float open = open_sky();
    vec3 open_diffuse = vec3(1);
    float open_shine = 1;
    if (open < 1) {
        // Light that bounces about in a crease comes out again, the more the brighter the surface: Jimenez et al.
        vec3 a = 2.0404 * albedo - 0.3324, b = -4.7951 * albedo + 0.6417, c = 2.7552 * albedo + 0.6903;
        open_diffuse = max(vec3(open), ((open * a + b) * open + c) * open);
        open_shine = clamp(pow(nv + open, exp2(-16 * roughness - 1)) - 1 + open, 0, 1);         // Lagarde, "Moving Frostbite to PBR"
    }
    light += (diffuse * ambient * open_diffuse + around * shine * open_shine) * (1 - material.occlusion);

    float away = look.w;
    if (LOOK == LOOK_SEE_THROUGH) {
        float there = texel.a * tint.a;             // where the texture has nothing, or while fading out, not even a shine
        float alpha = (1 - (1 - opacity) * (1 - dot(shine, vec3(1.0 / 3)))) * there;    // what is reflected does not come through
        out_color = vec4(max(add_fog_over(min(light, 60000) * there, alpha, -v, away), 0), alpha);
    } else {
        out_color = vec4(keep_light(add_fog(light, -v, away)), coverage);
    }
}
