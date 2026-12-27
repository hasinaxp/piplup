// Global illumination: a grid of probes around the camera, each of which knows how much light arrives there from every
// direction, and how far it is to the nearest things. DDGI, from Majercik et al., "Dynamic Diffuse Global Illumination with
// Ray-Traced Irradiance Fields" (2019). bounce.comp fills them; this reads them. Needs `textures`.
// Probes stay where they are in the world: the grid moves by whole cells, and a probe that falls off one side is used
// again at the other. So the number of a probe is the last bits of its cell, and it notes the cell it was last filled for.
const ivec3 PROBES = ivec3(32, 16, 32);
const ivec2 PROBES_ACROSS = ivec2(256, 64);         // in the two textures: each probe is a square of texels there,
const int LIGHT_SIDE = 8, DISTANCE_SIDE = 16;       // this wide, with an edge of 1 that repeats what lies across: so they can be read smoothly

int probe_number(ivec3 cell) {
    cell &= PROBES - 1;
    return (cell.y * PROBES.z + cell.z) * PROBES.x + cell.x;
}

// A direction as a point on a square from -1 to 1, and back.
vec2 fold(vec3 d) {
    d /= abs(d.x) + abs(d.y) + abs(d.z);
    return d.y >= 0 ? d.xz : (1 - abs(d.zx)) * vec2(d.x >= 0 ? 1 : -1, d.z >= 0 ? 1 : -1);
}
vec3 unfold(vec2 p) {
    vec3 d = vec3(p.x, 1 - abs(p.x) - abs(p.y), p.y);
    if (d.y < 0) d.xz = (1 - abs(d.zx)) * vec2(d.x >= 0 ? 1 : -1, d.z >= 0 ? 1 : -1);
    return normalize(d);
}
vec2 probe_uv(int number, vec3 dir, int side) {
    vec2 corner = vec2(number % PROBES_ACROSS.x, number / PROBES_ACROSS.x) * side + 1;
    return (corner + (fold(dir) * 0.5 + 0.5) * (side - 2)) / (PROBES_ACROSS * side);
}

// The light that reaches a surface at p with normal n, as the ambient light that would do the same; seen from v. Also that
// of the direction `other`, with in w how much of what is there is open sky. The result says how much to believe it: 0 outside the grid, or where all probes are in walls.
float probe_light(vec3 p, vec3 n, vec3 v, vec3 other, out vec3 light, out vec4 other_light) {
    float spacing = scene.probe_spacing;
    light = vec3(0); other_light = vec4(0);
    vec3 from_start = p / spacing - vec3(scene.probe_start.xyz), to_edge = min(from_start, vec3(PROBES - 1) - from_start);
    float inside = clamp(min(to_edge.x, min(to_edge.y, to_edge.z)) / 2, 0, 1);          // fades out over two cells
    if (inside <= 0) return 0;
    vec3 biased = p + (n * 0.2 + v * 0.8) * spacing * 0.22;         // off the surface, or it would shade itself
    vec3 at = biased / spacing, f = fract(at);
    ivec3 low = ivec3(floor(at));
    float weights = 0;
    for (int i = 0; i < 8; i++) {
        ivec3 o = ivec3(i & 1, i >> 1 & 1, i >> 2), cell = low + o;
        int number = probe_number(cell);
        Probe probe = scene.probes.v[number];
        if (probe.cell != cell || probe.updates <= 0) continue;     // not filled yet, or inside a wall
        vec3 place = vec3(cell) * spacing, to_probe = normalize(place - p), from_probe = biased - place;
        float away = length(from_probe), facing = (dot(to_probe, n) + 1) * 0.5;
        float weight = facing * facing + 0.2;
        // How likely it is that nothing stands between, from the average distance and how much it varies (Chebyshev).
        vec2 seen = textureLod(textures[nonuniformEXT(scene.probe_distance)], probe_uv(number, from_probe / max(away, 1e-6), DISTANCE_SIDE), 0).rg;
        if (away > seen.x) {
            float spread = abs(seen.x * seen.x - seen.y), chance = spread / (spread + (away - seen.x) * (away - seen.x));
            weight *= max(chance * chance * chance, 0.05);
        }
        if (weight < 0.2) weight *= weight * weight / (0.2 * 0.2);      // what leaks a little must not show in the dark
        vec3 share = mix(1 - f, f, vec3(o));
        weight *= share.x * share.y * share.z + 0.001;
        // Kept as light ^ 1/5, which the eye finds even; mixed as light ^ 1/2.
        light += pow(textureLod(textures[nonuniformEXT(scene.probe_light)], probe_uv(number, n, LIGHT_SIDE), 0).rgb, vec3(2.5)) * weight;
        vec4 there = textureLod(textures[nonuniformEXT(scene.probe_light)], probe_uv(number, other, LIGHT_SIDE), 0);
        other_light += vec4(pow(there.rgb, vec3(2.5)), there.a) * weight;
        weights += weight;
    }
    if (weights < 1e-6) return 0;
    light /= weights; other_light /= weights;
    light *= light; other_light.rgb *= other_light.rgb;
    return inside;
}
