// A mountain valley with a lake, a forest, a meadow in the wind and animals. All but the animals is generated here, and it
// uses only the public API, so whatever looks wrong or runs slowly is something piplup lacks.
//   nature [view 1-6] [notext]        run it from the folder that holds examples\, for the animals
// WASD + Q/E fly, right-drag looks, Shift is faster, 1-6 = views, C = cluster colours, H hides the text. Esc quits.
// Lines marked WORKAROUND do by hand what the engine should do.
#define PIP_IMPLEMENTATION
#include "../piplup/piplup.h"
#include <execution>
#include <numeric>

// ---------------------------------------------------------------- noise

static uint32_t hash(int x, int y) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
    h = (h ^ h >> 13) * 1274126177u;
    return h ^ h >> 16;
}
struct rng {
    uint32_t state;
    float next() { state = state * 1664525u + 1013904223u; return (state >> 8) / 16777216.0f; }
    float in(float low, float high) { return low + (high - low) * next(); }
};
static float mix(float a, float b, float t) { return a + (b - a) * t; }
static vec3  mix(vec3 a, vec3 b, float t) { return v3add(v3scale(a, 1 - t), v3scale(b, t)); }
static float saturate(float x) { return fminf(fmaxf(x, 0), 1); }
static float ramp(float from, float to, float x) { x = saturate((x - from) / (to - from)); return x * x * (3 - 2 * x); }

// gradient noise, about -0.7 to 0.7
static float noise(float x, float y) {
    int ix = (int)floorf(x), iy = (int)floorf(y);
    float fx = x - ix, fy = y - iy;
    static const std::vector<vec2> directions = [] {
        std::vector<vec2> d(1024);
        for (int i = 0; i < 1024; i++) d[i] = { cosf(i * 2 * PIP_PI / 1024), sinf(i * 2 * PIP_PI / 1024) };
        return d;
    }();
    auto corner = [&](int cx, int cy) {
        vec2 d = directions[hash(ix + cx, iy + cy) & 1023];
        return d.x * (fx - cx) + d.y * (fy - cy);
    };
    float u = fx * fx * fx * (fx * (fx * 6 - 15) + 10), v = fy * fy * fy * (fy * (fy * 6 - 15) + 10);
    return mix(mix(corner(0, 0), corner(1, 0), u), mix(corner(0, 1), corner(1, 1), u), v);
}
static float fbm(float x, float y, int octaves) {
    float sum = 0, size = 1;
    for (int i = 0; i < octaves; i++, size *= 0.5f) {
        sum += noise(x, y) * size;
        float turned = x * 1.6f - y * 1.2f;     // turning each octave hides the grid
        y = x * 1.2f + y * 1.6f; x = turned;
    }
    return sum;
}
// for surfaces that face every way: no direction gets smeared
static float noise(vec3 p) { return (noise(p.x, p.y + 19) + noise(p.y + 37, p.z) + noise(p.z, p.x + 53)) * 0.6f; }
static float fbm(vec3 p, int octaves) {
    float sum = 0, size = 1;
    for (int i = 0; i < octaves; i++, size *= 0.5f, p = v3scale(p, 2.03f)) sum += noise(p) * size;
    return sum;
}
static float ridges(float x, float y, int octaves) {
    float sum = 0, size = 0.5f, weight = 1;
    for (int i = 0; i < octaves; i++, size *= 0.5f) {
        float ridge = 1 - fabsf(noise(x, y)) * 1.7f;
        ridge *= ridge * weight;
        weight = saturate(ridge * 1.6f);        // detail gathers on the ridges, valleys stay smooth
        sum += ridge * size;
        float turned = x * 1.6f - y * 1.2f;
        y = x * 1.2f + y * 1.6f; x = turned;
    }
    return sum;
}

// ---------------------------------------------------------------- the land

static const vec3 TO_SUN = v3norm(v3(-0.70f, 0.50f, -0.42f));

static float height(float x, float z) {
    float r = sqrtf(x * x + z * z);
    float lx = x / 125, lz = (z + 75) / 80;                             // the lake: a warped ellipse
    float lake = sqrtf(lx * lx + lz * lz) + fbm(x * 0.012f + 7, z * 0.012f, 3) * 0.45f;
    float land = 2.2f + fbm(x * 0.011f, z * 0.011f + 3, 5) * 7 + ramp(1.2f, 3.5f, lake) * 16;
    float h = mix(-7, land, ramp(0.72f, 1.35f, lake));
    float rise = ramp(230, 1500, r);
    if (rise > 0) h += rise * (ridges(x * 0.0011f + 1.7f, z * 0.0011f + 0.4f, 8) * 720 + fbm(x * 0.0009f, z * 0.0009f, 2) * 160 + fbm(x * 0.012f, z * 0.012f, 4) * 26);
    return h;
}
static vec3 land_normal(float x, float z, float e) {
    return v3norm(v3(height(x - e, z) - height(x + e, z), 2 * e, height(x, z - e) - height(x, z + e)));
}

// The terrain grid is fine around the meadow and coarse at the peaks: s from -1 to 1 becomes metres.
static float spread(float s) { return 320 * s + 3400 * s * s * s * s * s; }

static pip_color to_color(vec3 linear) {
    auto channel = [](float v) { return (uint8_t)(powf(saturate(v), 1 / 2.2f) * 255 + 0.5f); };
    return { channel(linear.x), channel(linear.y), channel(linear.z), 255 };
}

// Height with the small stuff the mesh is too coarse for; the normal map is made from this.
static float fine_height(float x, float z) {
    float r = sqrtf(x * x + z * z), rise = ramp(260, 900, r);
    float h = height(x, z);
    if (rise > 0) h += rise * (ridges(x * 0.011f, z * 0.011f + 5, 4) * 16 + fabsf(noise(x * 0.06f, z * 0.06f)) * 5);
    return h + fbm(x * 0.9f, z * 0.9f, 3) * 0.05f * (1 - rise);
}

// n is the detailed normal
static vec3 ground_color(float x, float z, float h, vec3 n) {
    float r = sqrtf(x * x + z * z);
    float patches = fbm(x * 0.05f, z * 0.05f, 4), fine = fbm(x * 1.3f, z * 1.3f, 3);
    vec3 meadow = mix(v3(0.038f, 0.060f, 0.015f), v3(0.072f, 0.086f, 0.025f), saturate(patches + 0.5f));
    vec3 forest = v3(0.016f, 0.026f, 0.012f), sand = v3(0.17f, 0.145f, 0.11f);
    float layers = noise(h * 0.045f + fbm(x * 0.006f, z * 0.006f, 2) * 3, 3.7f) + noise(h * 0.17f, x * 0.004f) * 0.5f;
    vec3 rock = mix(v3(0.050f, 0.050f, 0.054f), v3(0.155f, 0.145f, 0.135f), saturate(0.45f + layers * 0.5f + fbm(x * 0.03f, z * 0.03f, 4) * 0.6f));
    vec3 c = mix(meadow, forest, ramp(200, 340, r));
    c = mix(c, rock, ramp(0.80f, 0.70f, n.y + patches * 0.10f));
    c = mix(c, rock, ramp(230, 330, h + patches * 140));
    c = mix(c, v3(0.74f, 0.78f, 0.84f), ramp(200, 290, h + patches * 160) * ramp(0.50f, 0.58f, n.y + fine * 0.05f + (h - 400) * 0.0003f));
    c = mix(sand, c, ramp(0.35f, 1.0f, h + patches * 0.5f));
    if (h < 0.15f) c = v3scale(c, mix(0.35f, 1, ramp(-0.5f, 0.15f, h)));    // wet
    return v3scale(c, 1 + fine * 0.6f * (1 - ramp(200, 700, r)));
}

template <typename F> static void parallel_rows(int count, F&& row) {
    std::vector<int> rows(count);
    std::iota(rows.begin(), rows.end(), 0);
    std::for_each(std::execution::par, rows.begin(), rows.end(), row);
}

static pip_mesh make_land() {
    const int n = 800;
    std::vector<pip_vertex> vertices((size_t)(n + 1) * (n + 1));
    parallel_rows(n + 1, [&](int j) {
        for (int i = 0; i <= n; i++) {
            float s = 2.0f * i / n - 1, t = 2.0f * j / n - 1, x = spread(s), z = spread(t);
            float cell = fmaxf(spread(s + 1.0f / n) - x, spread(t + 1.0f / n) - z);
            vertices[(size_t)j * (n + 1) + i] = { { x, height(x, z), z }, land_normal(x, z, cell), { s * 0.5f + 0.5f, t * 0.5f + 0.5f } };
        }
    });
    std::vector<uint32_t> indices;
    for (int j = 0; j < n; j++)
        for (int i = 0; i < n; i++) {
            uint32_t a = j * (n + 1) + i, b = a + n + 1;
            for (uint32_t k : { a, b, a + 1, a + 1, b, b + 1 }) indices.push_back(k);
        }
    return pip_make_mesh({ vertices.data(), (uint32_t)vertices.size(), indices.data(), (uint32_t)indices.size() });
}
static pip_material make_land_material() {
    const int n = 4096;
    std::vector<float> heights((size_t)n * n);
    std::vector<pip_color> colors((size_t)n * n), normals((size_t)n * n);
    auto at = [](int i) { return spread(2 * (i + 0.5f) / n - 1); };
    parallel_rows(n, [&](int j) { for (int i = 0; i < n; i++) heights[(size_t)j * n + i] = fine_height(at(i), at(j)); });
    parallel_rows(n, [&](int j) {
        for (int i = 0; i < n; i++) {
            float x = at(i), z = at(j);
            auto h = [&](int a, int b) { return heights[(size_t)std::clamp(b, 0, n - 1) * n + std::clamp(a, 0, n - 1)]; };
            auto normal = [&](int e) {
                return v3norm(v3((h(i - e, j) - h(i + e, j)) / (at(i + e) - at(i - e)), 1, (h(i, j - e) - h(i, j + e)) / (at(j + e) - at(j - e))));
            };
            vec3 fine = normal(1), mesh = normal(5);        // 5 texels = one triangle: what the mesh already shows
            vec3 t = v3norm(v3sub(v3(1, 0, 0), v3scale(mesh, mesh.x))), b = v3cross(mesh, t);
            colors[(size_t)j * n + i] = to_color(ground_color(x, z, h(i, j), fine));
            auto pack = [](float v) { return (int)(v * 127.5f + 128); };
            normals[(size_t)j * n + i] = pip_rgba(pack(v3dot(fine, t)), pack(v3dot(fine, b)), pack(v3dot(fine, mesh)));
        }
    });
    return pip_make_material({ .roughness = 0.95f, .specular = 0.4f, .texture = pip_make_texture(colors.data(), n, n, { .clamp = true }),
                               .normal_map = pip_make_texture(normals.data(), n, n, { .clamp = true, .linear = true }) });
}

// ---------------------------------------------------------------- plants and rocks

struct shape {
    std::vector<pip_vertex> vertices;
    std::vector<uint32_t> indices;

    uint32_t vertex(vec3 p, vec3 n, vec2 uv) { vertices.push_back({ p, n, uv }); return (uint32_t)vertices.size() - 1; }
    void triangle(uint32_t a, uint32_t b, uint32_t c) { for (uint32_t i : { a, b, c }) indices.push_back(i); }
    pip_mesh make() const { return pip_make_mesh({ vertices.data(), (uint32_t)vertices.size(), indices.data(), (uint32_t)indices.size() }); }
};

// The only per-vertex colour there is: uvs pointing into a small texture. u picks between two hues, v runs dark to light.
static pip_texture make_gradient(vec3 dark_a, vec3 light_a, vec3 dark_b, vec3 light_b) {
    const int n = 64;
    std::vector<pip_color> pixels(n * n);
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            float u = (float)x / (n - 1), v = (float)y / (n - 1);
            pixels[y * n + x] = to_color(mix(mix(dark_a, light_a, v), mix(dark_b, light_b, v), u));
        }
    return pip_make_texture(pixels.data(), n, n, { .clamp = true });
}

static vec3 sideways(vec3 d) { return v3norm(v3cross(d, fabsf(d.y) < 0.9f ? v3(0, 1, 0) : v3(1, 0, 0))); }

// A bent, tapering branch. Returns the points along it.
static std::vector<vec3> grow(shape& bark, rng& r, vec3 p, vec3 dir, float length, float radius, float tip, int sides, int steps, float bend, float up) {
    std::vector<vec3> path;
    vec3 side = sideways(dir);
    float v = 0;
    for (int i = 0; i <= steps; i++) {
        float t = (float)i / steps, thick = mix(radius, tip, t);
        side = v3norm(v3sub(side, v3scale(dir, v3dot(side, dir))));
        vec3 other = v3cross(dir, side);
        for (int k = 0; k <= sides; k++) {
            float a = 2 * PIP_PI * k / sides;
            vec3 n = v3add(v3scale(side, cosf(a)), v3scale(other, sinf(a)));
            bark.vertex(v3add(p, v3scale(n, thick)), n, { (float)k / sides * fmaxf(1, roundf(radius * 8)), v });
        }
        if (i) {
            uint32_t b = (uint32_t)bark.vertices.size() - (sides + 1), a = b - (sides + 1);
            for (int k = 0; k < sides; k++) { bark.triangle(a + k, a + k + 1, b + k); bark.triangle(a + k + 1, b + k + 1, b + k); }
        }
        path.push_back(p);
        dir = v3norm(v3add(dir, v3(r.in(-bend, bend), r.in(-bend, bend) + up, r.in(-bend, bend))));
        p = v3add(p, v3scale(dir, length / steps));
        v += length / steps * 0.7f;
    }
    return path;
}

// WORKAROUND: no automatic LOD, so every tree is made at several levels of detail and picked by distance.
// Far levels keep fewer leaves and make those bigger, so the crown stays as dense.
static const int LEVELS = 3;
struct tree { pip_mesh bark[LEVELS], leaves[LEVELS]; };

static void make_broadleaf(tree& out_tree, uint32_t seed, int level) {
    const int one_in = level == 0 ? 1 : level == 1 ? 6 : 40;
    rng r{ seed };
    shape bark, leaves, unseen;
    std::vector<vec3> twigs;
    auto fork = [&](auto& self, vec3 p, vec3 dir, float length, float radius, int depth) -> void {
        static const int children[] = { 8, 5, 5 };
        std::vector<vec3> path = grow(depth > 3 - level ? unseen : bark, r, p, dir, length, radius, radius * (depth ? 0.3f : 0.45f), level ? 5 - level : depth == 0 ? 14 : depth == 1 ? 8 : 4,
                                      depth == 0 ? 8 : 4, depth ? 0.16f : 0.07f, depth ? 0.05f : 0);
        if (depth == 3) { twigs.insert(twigs.end(), path.begin() + 1, path.end()); return; }
        vec3 side = sideways(dir), other = v3cross(dir, side);
        float turn = r.in(0, 6.28f);
        for (int i = 0; i < children[depth]; i++) {
            float t = mix(depth ? 0.3f : 0.38f, 1, (i + 0.5f) / children[depth]);
            turn += 2.4f + r.in(-0.4f, 0.4f);       // the golden angle, so branches do not line up
            float open = r.in(0.6f, 1.0f) * (depth ? 1.0f : mix(1.25f, 0.5f, t));
            vec3 out = v3add(v3scale(side, cosf(turn)), v3scale(other, sinf(turn)));
            self(self, path[(size_t)(t * (path.size() - 1))], v3norm(v3add(v3scale(dir, cosf(open)), v3scale(out, sinf(open)))),
                 length * r.in(0.5f, 0.68f), radius * 0.45f, depth + 1);
        }
    };
    fork(fork, v3(0, -0.3f, 0), v3norm(v3(r.in(-0.08f, 0.08f), 1, r.in(-0.08f, 0.08f))), r.in(6.4f, 8.2f), 0.26f, 0);

    vec3 low = twigs[0], high = low;
    for (vec3 p : twigs) {
        low  = { fminf(low.x, p.x),  fminf(low.y, p.y),  fminf(low.z, p.z) };
        high = { fmaxf(high.x, p.x), fmaxf(high.y, p.y), fmaxf(high.z, p.z) };
    }
    vec3 middle = v3scale(v3add(low, high), 0.5f), half = v3scale(v3sub(high, low), 0.5f);
    int count = 0;
    for (vec3 twig : twigs)
        for (int i = 0; i < 45; i++) {
            vec3 p = v3add(twig, v3(r.in(-0.38f, 0.38f), r.in(-0.30f, 0.30f), r.in(-0.38f, 0.38f)));
            vec3 d = v3norm(v3(r.in(-1, 1), r.in(-0.9f, 0.4f), r.in(-1, 1))), w = v3norm(v3cross(d, v3(r.in(-1, 1), r.in(-1, 1), r.in(-1, 1))));
            vec3 q = v3sub(p, middle), out = v3(q.x / half.x, q.y / half.y, q.z / half.z);
            // Lit as part of the crown, not as a loose card; the inside and underside are darker.
            vec3 face = v3cross(w, d);
            if (v3dot(face, out) < 0) face = v3scale(face, -1);
            vec3 n = v3norm(v3add(v3add(v3norm(out), v3scale(face, 0.9f)), v3(0, 0.25f, 0)));
            float open = saturate(v3len(out) * 0.6f + 0.25f + out.y * 0.15f), size = r.in(0.050f, 0.078f) * sqrtf((float)one_in), hue = r.in(0.02f, 0.98f);
            if (count++ % one_in) continue;
            uint32_t a = leaves.vertex(p, n, { hue, open * 0.85f }), b = leaves.vertex(v3add(v3add(p, v3scale(d, size)), v3scale(w, size * 0.45f)), n, { hue, open });
            uint32_t c = leaves.vertex(v3add(p, v3scale(d, size * 2.1f)), n, { hue, open }), e = leaves.vertex(v3sub(v3add(p, v3scale(d, size)), v3scale(w, size * 0.45f)), n, { hue, open });
            leaves.triangle(a, b, c);
            leaves.triangle(a, c, e);
        }
    out_tree.bark[level] = bark.make();
    out_tree.leaves[level] = leaves.make();
}

// Level 3 is only for the slopes far away: one flat piece per branch.
static shape make_pine(uint32_t seed, int level, shape& bark) {
    rng r{ seed };
    shape needles;
    const int whorls = level == 3 ? 20 : 46, arms = level == 3 ? 7 : 8;
    const float step = level == 0 ? 0.085f : level == 1 ? 0.26f : 0.55f;
    float tall = r.in(13, 17);
    std::vector<vec3> trunk = grow(bark, r, v3(0, -0.3f, 0), v3(0, 1, 0), tall, 0.2f, 0.012f, level ? 5 : 10, 16, 0.014f, 0.02f);
    for (int w = 0; w < whorls; w++) {
        float t = mix(0.07f, 0.99f, (w + r.in(-0.3f, 0.3f)) / (whorls - 1)), at = saturate(t) * (trunk.size() - 1.001f);
        vec3 from = mix(trunk[(size_t)at], trunk[(size_t)at + 1], at - floorf(at));
        float reach = 2.9f * powf(saturate(1 - t), 0.75f) * ramp(-0.10f, 0.22f, t) + 0.15f, turn = r.in(0, 6.28f);
        for (int k = 0; k < arms; k++) {
            float a = turn + 2 * PIP_PI * (k + r.in(-0.4f, 0.4f)) / arms, length = reach * r.in(0.5f, 1.2f);
            float drop = mix(0.55f, -0.7f, t) + r.in(-0.14f, 0.14f), bent = r.in(0.10f, 0.28f);
            vec3 out = v3(cosf(a), 0, sinf(a)), side = v3(-sinf(a), 0, cosf(a));
            auto spray = [&](vec3 p, vec3 d, float size, float wide, float f) {
                vec3 across = v3scale(v3norm(v3cross(d, v3(r.in(-0.6f, 0.6f), 1, r.in(-0.6f, 0.6f)))), size * wide);
                vec3 n = v3norm(v3(out.x * 0.7f + d.x * 0.4f + r.in(-0.3f, 0.3f), 0.7f, out.z * 0.7f + d.z * 0.4f + r.in(-0.3f, 0.3f)));
                float light = saturate(0.25f + f * 0.7f + r.in(-0.1f, 0.1f)), hue = r.in(0.02f, 0.98f);
                vec3 mid = v3add(p, v3scale(d, size * 0.4f));
                uint32_t a0 = needles.vertex(v3sub(mid, across), n, { hue, light * 0.7f }), a1 = needles.vertex(v3add(mid, across), n, { hue, light * 0.7f });
                uint32_t a2 = needles.vertex(v3add(p, v3scale(d, size)), n, { hue, light }), a3 = needles.vertex(p, n, { hue, light * 0.5f });
                needles.triangle(a0, a1, a2);
                needles.triangle(a0, a3, a1);
            };
            if (level == 3) { spray(from, v3norm(v3(out.x, -drop + bent * 0.5f, out.z)), length * 1.15f, 0.30f, 0.6f); continue; }
            for (float d = step * r.next(); d < length; d += step) {
                float f = d / length;
                vec3 p = v3add(from, v3add(v3scale(out, d), v3(0, -drop * d + bent * d * f, 0)));
                float size = mix(0.42f, 0.20f, f) * fminf(1, 0.4f + reach * 0.4f) * (level == 0 ? 1 : level == 1 ? 1.35f : 2.0f);
                float wide = level == 0 ? 0.085f : level == 1 ? 0.17f : 0.30f;
                for (int q = level == 2 ? 0 : -1; q <= (level == 2 ? 0 : 1); q++)
                    spray(p, v3norm(v3add(v3add(v3scale(out, q ? 0.8f : 1), v3scale(side, q * r.in(0.6f, 1.1f))), v3(0, r.in(-0.55f, 0.1f), 0))), size, wide, f);
            }
        }
    }
    return needles;
}

// One square metre of grass. Normals point mostly up, so it is lit like the ground it grows from.
static pip_mesh make_grass(uint32_t seed, int blades, int steps, float width, float cell) {
    rng r{ seed };
    shape s;
    for (int i = 0; i < blades; i++) {
        vec3 root = v3(r.in(-0.6f, 0.6f) * cell, -0.03f, r.in(-0.6f, 0.6f) * cell);
        float a = r.in(0, 6.28f), tall = r.in(0.14f, 0.50f) * r.in(0.6f, 1), lean = r.in(0.1f, 0.95f) * tall, facing = a + r.in(0.9f, 2.2f);
        vec3 out = v3(cosf(a), 0, sinf(a)), wide = v3scale(v3(cosf(facing), 0, sinf(facing)), width * r.in(0.7f, 1.3f) / 2);
        vec3 n = v3norm(v3(out.x * 0.2f, 1, out.z * 0.2f));
        float hue = r.in(0.02f, 0.98f);
        uint32_t left = 0, right = 0;
        for (int k = 0; k < steps; k++) {
            float t = (float)k / steps;
            vec3 p = v3add(root, v3add(v3scale(out, lean * t * t), v3(0, tall * t, 0)));
            uint32_t l = s.vertex(v3sub(p, v3scale(wide, 1 - t * 0.5f)), n, { hue, t }), q = s.vertex(v3add(p, v3scale(wide, 1 - t * 0.5f)), n, { hue, t });
            if (k) { s.triangle(left, right, q); s.triangle(left, q, l); }
            left = l; right = q;
        }
        s.triangle(left, right, s.vertex(v3add(root, v3add(v3scale(out, lean), v3(0, tall, 0))), n, { hue, 0.98f }));
    }
    return s.make();
}

// Uvs pick one of three flat colours: stem, petal, heart.
static pip_mesh make_flowers(uint32_t seed, int count, int petals, float size) {
    rng r{ seed };
    shape s;
    for (int i = 0; i < count; i++) {
        vec3 root = v3(r.in(-0.6f, 0.6f), -0.03f, r.in(-0.6f, 0.6f)), top = v3add(root, v3(r.in(-0.08f, 0.08f), r.in(0.30f, 0.52f), r.in(-0.08f, 0.08f)));
        vec3 up = v3norm(v3(r.in(-0.5f, 0.5f), 1, r.in(-0.5f, 0.5f))), side = sideways(up), other = v3cross(up, side), w = v3(0.004f, 0, 0.003f);
        const vec2 stem = { 0.17f, 0.5f }, petal = { 0.5f, 0.5f }, heart = { 0.83f, 0.5f };
        uint32_t a = s.vertex(v3sub(root, w), up, stem), b = s.vertex(v3add(root, w), up, stem), c = s.vertex(v3add(top, w), up, stem), d = s.vertex(v3sub(top, w), up, stem);
        s.triangle(a, b, c); s.triangle(a, c, d);
        float big = size * r.in(0.75f, 1.2f);
        auto around = [&](float angle, float radius, float lift) {
            return v3add(top, v3add(v3scale(up, lift), v3add(v3scale(side, cosf(angle) * radius), v3scale(other, sinf(angle) * radius))));
        };
        for (int k = 0; k < petals; k++) {
            float m = 2 * PIP_PI * k / petals, half = PIP_PI / petals * 0.92f;
            uint32_t p0 = s.vertex(top, up, petal), p1 = s.vertex(around(m - half, big * 0.72f, big * 0.12f), up, petal);
            uint32_t p2 = s.vertex(around(m, big, big * 0.22f), up, petal), p3 = s.vertex(around(m + half, big * 0.72f, big * 0.12f), up, petal);
            s.triangle(p0, p1, p2); s.triangle(p0, p2, p3);
            uint32_t h0 = s.vertex(v3add(top, v3scale(up, big * 0.16f)), up, heart);
            s.triangle(h0, s.vertex(around(m - half, big * 0.26f, big * 0.10f), up, heart), s.vertex(around(m + half, big * 0.26f, big * 0.10f), up, heart));
        }
    }
    return s.make();
}
static pip_material flower_material(pip_color petal, pip_color heart) {
    pip_color pixels[3] = { pip_rgba(62, 84, 40), petal, heart };
    return pip_make_material({ .roughness = 0.9f, .specular = 0.1f, .texture = pip_make_texture(pixels, 3, 1, { .pixelated = true, .clamp = true }), .translucency = 0.6f, .two_sided = true });
}

static pip_mesh make_rock(uint32_t seed) {
    const int rings = 64, segments = 96;
    float o = (float)(seed % 100) * 3.1f;
    auto surface = [&](float down, float around) {
        vec3 n = { sinf(down) * cosf(around), cosf(down), -sinf(down) * sinf(around) };
        vec3 q = v3add(n, v3(o, o, o));
        return v3scale(n, 1 + noise(v3scale(q, 1.1f)) * 0.6f + fabsf(noise(v3scale(q, 2.3f))) * 0.35f + fbm(v3scale(q, 5), 3) * 0.06f);
    };
    shape s;
    for (int j = 0; j <= rings; j++)
        for (int i = 0; i <= segments; i++) {
            const float e = 0.02f;
            float down = PIP_PI * j / rings, around = 2 * PIP_PI * i / segments, inside = fminf(fmaxf(down, 0.03f), PIP_PI - 0.03f);
            vec3 n = v3norm(v3cross(v3sub(surface(inside + e, around), surface(inside - e, around)), v3sub(surface(inside, around + e), surface(inside, around - e))));
            vec3 p = surface(down, around);
            s.vertex(p, n, { saturate(ramp(0.55f, 0.9f, n.y + noise(v3scale(p, 3)) * 0.5f)) * 0.96f + 0.02f, saturate(0.45f + fbm(v3scale(p, 3.5f), 3) * 0.7f) * 0.96f + 0.02f });
        }
    for (int j = 0; j < rings; j++)
        for (int i = 0; i < segments; i++) {
            uint32_t a = j * (segments + 1) + i, b = a + segments + 1;
            s.triangle(a, b, a + 1); s.triangle(a + 1, b, b + 1);
        }
    return s.make();
}

// Waves that repeat every tile, so tiles join up and the whole sheet can slide.
static const float WATER_TILE = 48;
struct wave { float kx, kz, phase, size; };
static std::vector<wave> make_waves(uint32_t seed, int count, float first, float step, float steepness) {
    std::vector<wave> waves;
    rng r{ seed };
    for (int i = 0; i < count; i++) {
        float turns = first + i * step, a = r.in(-1.1f, 1.1f), kx = roundf(cosf(a) * turns), kz = roundf(sinf(a) * turns), per_metre = 2 * PIP_PI / WATER_TILE;
        waves.push_back({ kx * per_metre, kz * per_metre, r.in(0, 6.28f), steepness / (turns * per_metre) });
    }
    return waves;
}
static vec3 wave_normal(const std::vector<wave>& waves, float x, float z, float* h) {
    float dx = 0, dz = 0;
    for (const wave& w : waves) {
        float a = w.kx * x + w.kz * z + w.phase;
        *h += sinf(a) * w.size; dx += cosf(a) * w.size * w.kx; dz += cosf(a) * w.size * w.kz;
    }
    return v3norm(v3(-dx, 1, -dz));
}
static pip_mesh make_water() {
    std::vector<wave> waves = make_waves(1, 10, 4, 2.3f, 0.010f);
    const int n = 96;
    shape s;
    for (int j = 0; j <= n; j++)
        for (int i = 0; i <= n; i++) {
            float x = WATER_TILE * i / n, z = WATER_TILE * j / n, h = 0;
            vec3 normal = wave_normal(waves, x, z, &h);
            s.vertex(v3(x, h, z), normal, { x / WATER_TILE, z / WATER_TILE });
        }
    for (int j = 0; j < n; j++)
        for (int i = 0; i < n; i++) {
            uint32_t a = j * (n + 1) + i, b = a + n + 1;
            s.triangle(a, b, a + 1); s.triangle(a + 1, b, b + 1);
        }
    return s.make();
}
static pip_texture make_ripples() {
    std::vector<wave> waves = make_waves(5, 48, 24, 3.7f, 0.011f);
    const int n = 1024;
    std::vector<pip_color> pixels((size_t)n * n);
    parallel_rows(n, [&](int j) {
        for (int i = 0; i < n; i++) {
            float h = 0;
            vec3 m = wave_normal(waves, WATER_TILE * i / n, WATER_TILE * j / n, &h);
            pixels[(size_t)j * n + i] = pip_rgba((int)(m.x * 127.5f + 128), (int)(-m.z * 127.5f + 128), (int)(m.y * 127.5f + 128));
        }
    });
    return pip_make_texture(pixels.data(), n, n, { .linear = true });
}

// ---------------------------------------------------------------- placing and moving things

// Turned, scaled, following the slope of the ground, and pushed over by the wind: more the higher up.
static mat4 plant(vec3 p, float turn, float wide, float tall, vec2 slope, vec2 wind) {
    float c = cosf(turn) * wide, s = sinf(turn) * wide, wx = wind.x * tall, wz = wind.y * tall;
    return { { c, c * slope.x - s * slope.y, -s, 0,   wx, tall + wx * slope.x + wz * slope.y, wz, 0,
               s, s * slope.x + c * slope.y, c, 0,    p.x, p.y, p.z, 1 } };
}
static vec2 wind_at(float x, float z, float time) {
    float gust = 0.55f + 0.45f * sinf(time * 0.7f - x * 0.045f + z * 0.02f);
    float sway = 0.16f + 0.13f * sinf(time * 2.3f - x * 0.35f - z * 0.21f) + 0.05f * sinf(time * 5.1f + x * 1.7f + z * 1.3f);
    return { gust * sway, gust * sway * 0.35f };
}

struct placed_tree { vec3 position; float turn, size, phase; int kind; bool golden; pip_color tint; };
struct placed_grass { vec3 position; vec2 slope; float turn, size; pip_color tint; int flower; };    // size 0 = nothing grows

// ---------------------------------------------------------------- animals

struct species { pip_model model; float size; int walk, rest[2]; float speed;      // metres per second at which the feet of `walk` do not slide
                 std::vector<pip_limb> feet; };

// Rests for a while, then walks to another spot near its home.
struct animal {
    int kind;
    float size;
    vec3 home, position, target;
    float heading;              // 0 looks along +z
    rng r;
    bool walking = false;
    float wait = 0;             // seconds of rest left
    pip_moment now, before;
    float fade = 1;
    std::vector<pip_limb> feet;

    void play(int clip) { before = now; now = { clip, 0 }; fade = 0; }
    void rest(const species& s) { walking = false; wait = r.in(5, 16); play(s.rest[r.next() < 0.7f ? 0 : 1]); }
};

// `clear(a, to)`: can animal `a` walk there in a straight line?
template <typename F> static void update(animal& a, const species& s, float dt, F&& clear) {
    a.now.time += dt; a.before.time += dt;
    a.fade = fminf(a.fade + dt / 0.6f, 1);
    if (a.walking) {
        vec3 to = v3sub(a.target, a.position);
        float turn = remainderf(atan2f(to.x, to.z) - a.heading, 2 * PIP_PI);
        a.heading += std::clamp(turn, -1.1f * dt, 1.1f * dt);
        if (hypotf(to.x, to.z) < 1.5f) a.rest(s);
    } else if ((a.wait -= dt) <= 0) {
        float angle = a.r.in(0, 6.28f), far_off = a.r.in(3, 13);
        a.target = v3add(a.home, v3(cosf(angle) * far_off, 0, sinf(angle) * far_off));
        if (hypotf(a.target.x - a.position.x, a.target.z - a.position.z) > 5 && clear(a, a.target)) { a.walking = true; a.play(s.walk); }
        else a.wait = 0.5f;
    }
    // as fast as the walk shows, also while it fades in or out
    float step = (a.now.clip == s.walk ? a.fade : a.before.clip == s.walk ? 1 - a.fade : 0) * s.speed * a.size * dt;
    a.position.x += sinf(a.heading) * step;
    a.position.z += cosf(a.heading) * step;
    a.position.y = height(a.position.x, a.position.z);
}
// Stands on the slope.
static mat4 stand(const animal& a, float size) {
    vec3 up = land_normal(a.position.x, a.position.z, 0.6f), right = v3norm(v3cross(up, v3(sinf(a.heading), 0, cosf(a.heading)))), ahead = v3cross(right, up);
    return { { right.x * size, right.y * size, right.z * size, 0,  up.x * size, up.y * size, up.z * size, 0,
               ahead.x * size, ahead.y * size, ahead.z * size, 0,  a.position.x, a.position.y, a.position.z, 1 } };
}

static const int MEADOW = 440;       // metres and cells
static const vec3 VIEWS[][2] = {      // from, towards; y is metres above the ground
    { { 14, 1.7f, 52 },    { -6, 0, -60 } },
    { { 13, 0.42f, 48.5f }, { -6, 4, -60 } },
    { { 95, 26, 60 },      { -30, 0, -70 } },
    { { 62, 1.8f, 70 },    { 90, 5, 40 } },
    { { -62, 1.7f, 78 },   { -30, 3, 20 } },
    { { 13, 1.6f, 42 },    { 4, 1.2f, 31 } },
};

int main(int argc, char** argv) {
    pip_init({ .title = "piplup - nature", .width = 1600, .height = 900 });
    auto load_start = std::chrono::steady_clock::now();
    auto& env = pip_env();
    env.to_sun = TO_SUN;
    env.sun_color   = { 6.6f, 5.7f, 4.5f };
    env.sky_zenith  = { 0.12f, 0.25f, 0.55f };
    env.sky_horizon = { 0.52f, 0.66f, 0.84f };
    env.sky_ground  = { 0.085f, 0.095f, 0.060f };
    env.exposure = 1.05f;
    env.shadow_distance = 260;
    env.fog_density = 0.00016f;
    env.fog_height = 700;
    env.clouds = 0.5f;

    // ---- kinds ----
    enum { ASH, BEECH, OAK, SPRUCE, FIR, KINDS };
    tree kinds[KINDS];
    for (int level = 0; level < LEVELS; level++) {
        make_broadleaf(kinds[ASH], 11, level); make_broadleaf(kinds[BEECH], 23, level); make_broadleaf(kinds[OAK], 37, level);
        for (int k : { SPRUCE, FIR }) {
            shape trunk;
            kinds[k].leaves[level] = make_pine(k == SPRUCE ? 5 : 9, level, trunk).make();
            kinds[k].bark[level] = trunk.make();
        }
    }
    shape unseen;
    pip_mesh distant_pine = make_pine(5, 3, unseen).make();
    pip_texture green  = make_gradient({ 0.010f, 0.020f, 0.006f }, { 0.045f, 0.090f, 0.020f }, { 0.014f, 0.024f, 0.006f }, { 0.085f, 0.120f, 0.026f });
    pip_texture gold   = make_gradient({ 0.040f, 0.022f, 0.006f }, { 0.260f, 0.135f, 0.018f }, { 0.035f, 0.024f, 0.006f }, { 0.170f, 0.130f, 0.024f });
    pip_texture needle = make_gradient({ 0.005f, 0.010f, 0.006f }, { 0.022f, 0.045f, 0.022f }, { 0.007f, 0.012f, 0.006f }, { 0.040f, 0.062f, 0.026f });
    pip_texture blade  = make_gradient({ 0.020f, 0.034f, 0.009f }, { 0.072f, 0.128f, 0.022f }, { 0.026f, 0.034f, 0.010f }, { 0.140f, 0.150f, 0.042f });
    pip_texture stone  = make_gradient({ 0.045f, 0.043f, 0.042f }, { 0.18f, 0.17f, 0.158f }, { 0.018f, 0.026f, 0.010f }, { 0.060f, 0.075f, 0.024f });
    std::vector<pip_color> streaks(128 * 128);
    for (int y = 0; y < 128; y++)
        for (int x = 0; x < 128; x++) {
            float crack = saturate(fabsf(noise(x * 0.125f, y * 0.03125f)) * 2.6f);
            streaks[y * 128 + x] = to_color(mix(v3(0.018f, 0.014f, 0.011f), v3(0.115f, 0.092f, 0.072f), crack));
        }
    pip_material bark = pip_make_material({ .roughness = 0.95f, .texture = pip_make_texture(streaks.data(), 128, 128) });
    pip_material leaf = pip_make_material({ .roughness = 0.8f, .specular = 0.35f, .texture = green, .translucency = 0.9f, .two_sided = true }), autumn = pip_make_material({ .roughness = 0.8f, .specular = 0.35f, .texture = gold, .translucency = 0.9f, .two_sided = true });
    pip_material pine = pip_make_material({ .roughness = 0.9f, .specular = 0.3f, .texture = needle, .translucency = 0.35f, .two_sided = true }), grass = pip_make_material({ .roughness = 0.9f, .specular = 0.08f, .texture = blade, .translucency = 0.6f, .two_sided = true, .in_reflections = false });
    pip_material grass_far = pip_make_material({ .roughness = 0.9f, .specular = 0.08f, .texture = blade, .translucency = 0.6f, .two_sided = true, .casts_shadow = false, .in_reflections = false });
    pip_material rock = pip_make_material({ .roughness = 0.9f, .texture = stone });
    pip_material water = pip_make_material({ .color = pip_rgba(14, 34, 38), .roughness = 0.13f, .normal_map = make_ripples(), .mirror = true });
    pip_mesh lawn[LEVELS][3], rocks[3] = { make_rock(3), make_rock(17), make_rock(44) }, lake = make_water();
    for (int i = 0; i < 3; i++) {
        lawn[0][i] = make_grass(i + 1, 650, 3, 0.0055f, 1); lawn[1][i] = make_grass(i + 5, 260, 2, 0.010f, 1); lawn[2][i] = make_grass(i + 9, 110, 1, 0.022f, 1);
    }
    pip_mesh flowers[3] = { make_flowers(1, 9, 12, 0.036f), make_flowers(2, 14, 5, 0.026f), make_flowers(3, 6, 5, 0.050f) };
    pip_material flower_paint[3] = { flower_material(pip_rgba(245, 243, 235), pip_rgba(240, 180, 30)), flower_material(pip_rgba(128, 92, 215), pip_rgba(250, 225, 120)),
                                     flower_material(pip_rgba(222, 48, 24), pip_rgba(30, 18, 20)) };

    // ---- trees ----
    std::vector<placed_tree> trees;
    rng r{ 4242 };
    auto place = [&](float reach, float cell, float hole, bool distant) {
        for (float z = -reach; z < reach; z += cell)
            for (float x = -reach; x < reach; x += cell) {
                float px = x + r.in(0, cell), pz = z + r.in(0, cell), chance = r.next(), pick = r.next();
                if (fmaxf(fabsf(px), fabsf(pz)) < hole) continue;
                float h = height(px, pz), wood = fbm(px * 0.016f + 40, pz * 0.016f, 3);
                if (h < 1.3f || h > 270 || land_normal(px, pz, 2).y < 0.72f) continue;
                float open = distant ? 1 : ramp(20, 46, hypotf(px - 10, pz - 48)) * ramp(9, 24, fabsf(px - 6 + (pz - 40) * 0.12f) + fmaxf(pz - 60, 0));
                if (chance > open * ramp(-0.12f, 0.28f, wood + ramp(120, 260, hypotf(px, pz)) * 0.4f)) continue;
                int kind = distant ? KINDS : noise(px * 0.02f, pz * 0.02f + 9) + (pick - 0.5f) * 0.7f > -0.02f ? SPRUCE + (pick > 0.5f) : (int)(pick * 9) % 3;
                bool golden = kind < SPRUCE && r.next() < 0.14f;
                float shade = r.in(0.70f, 1);
                trees.push_back({ { px, h, pz }, r.in(0, 6.28f), r.in(0.7f, 1.3f), r.in(0, 6.28f), kind, golden,
                                  pip_rgba((int)(255 * shade), (int)(255 * shade * r.in(0.93f, 1)), (int)(230 * shade)) });
            }
    };
    place(320, 7, 0, false);
    size_t near_trees = trees.size();
    place(1250, 10, 320, true);
    struct placed_rock { mat4 transform; pip_color tint; int kind; };
    std::vector<placed_rock> stones;
    for (int i = 0; i < 2600; i++) {
        float x = r.in(-210, 210), z = r.in(-200, 150), h = height(x, z), pick = r.next();
        bool shore = h > -0.5f && h < 0.7f;
        if (h < -0.5f || (!shore && pick > 0.10f) || (shore && noise(x * 0.06f, z * 0.06f) < 0.02f)) continue;
        float size = powf(r.next(), 3) * 1.5f + 0.14f;
        stones.push_back({ mat4_mul(mat4_translate(x, h + size * 0.15f, z), mat4_mul(mat4_rotate(v3(0.2f, 1, 0.1f), r.in(0, 6.28f)), mat4_scale(size * r.in(0.9f, 1.4f), size * 0.75f, size))),
                           PIP_WHITE, (int)(r.next() * 3) });
    }

    // ---- animals ----
    enum { STAG, FOX };
    species zoo[2] = { { .model = pip_load_model("examples/assets/frostag.glb"), .size = 1, .speed = 1.3f },
                       { .model = pip_load_model("examples/assets/fox.glb"), .size = 0.0075f, .speed = 0.80f } };
    if (!zoo[STAG].model.id || !zoo[FOX].model.id) return pip_shutdown();
    zoo[STAG].walk = pip_find_clip(zoo[STAG].model, "Walk");
    zoo[STAG].rest[0] = pip_find_clip(zoo[STAG].model, "Graze"); zoo[STAG].rest[1] = pip_find_clip(zoo[STAG].model, "Idle");
    zoo[FOX].walk = pip_find_clip(zoo[FOX].model, "Walk");
    zoo[FOX].rest[0] = zoo[FOX].rest[1] = pip_find_clip(zoo[FOX].model, "Survey");
    for (auto [hinge, tip] : { std::pair{ "shin.L", "hoof_h.L" }, { "shin.R", "hoof_h.R" }, { "shin_m.L", "hoof_m.L" }, { "shin_m.R", "hoof_m.R" }, { "forearm.L", "hoof_f.L" }, { "forearm.R", "hoof_f.R" } })
        zoo[STAG].feet.push_back({ .hinge = pip_find_joint(zoo[STAG].model, hinge), .tip = pip_find_joint(zoo[STAG].model, tip) });
    for (auto [hinge, tip] : { std::pair{ "b_LeftLeg02_016", "b_LeftFoot02_018" }, { "b_RightLeg02_020", "b_RightFoot02_022" }, { "b_LeftForeArm_010", "b_LeftHand_011" }, { "b_RightForeArm_07", "b_RightHand_08" } })
        zoo[FOX].feet.push_back({ .hinge = pip_find_joint(zoo[FOX].model, hinge), .tip = pip_find_joint(zoo[FOX].model, tip) });
    std::vector<animal> animals;
    auto clear = [&](const animal& a, vec3 to) {
        float length = hypotf(to.x - a.position.x, to.z - a.position.z);
        auto near_to = [](vec3 p, vec3 q, float reach) { return hypotf(p.x - q.x, p.z - q.z) < reach; };
        for (float d = 0; d <= length; d += 1) {
            vec3 p = mix(a.position, to, length > 0 ? d / length : 0);
            if (height(p.x, p.z) < 0.9f || land_normal(p.x, p.z, 1).y < 0.90f) return false;
            for (size_t i = 0; i < near_trees; i++) if (near_to(trees[i].position, p, 2.5f)) return false;
            for (const placed_rock& s : stones) if (near_to(v3(s.transform.data[12], 0, s.transform.data[14]), p, 2.5f)) return false;
            for (const animal& other : animals)
                if (&other != &a && (near_to(other.position, p, 2.8f) || (other.walking && near_to(other.target, p, 2.8f)))) return false;
        }
        return true;
    };
    struct { int kind, count; float x, z, reach; } groups[] = { { STAG, 6, 3, 31, 10 }, { STAG, 4, 82, 50, 10 }, { FOX, 1, 9, 40, 3 }, { FOX, 2, 72, 60, 5 }, { FOX, 1, -52, 64, 5 } };
    for (auto& g : groups)
        for (int i = 0, tries = 0; i < g.count && tries < 500; tries++) {
            animal a = { .kind = g.kind, .size = g.kind == STAG ? r.in(0.72f, 0.92f) : r.in(0.9f, 1.05f), .home = v3(g.x, 0, g.z), .position = v3(g.x + r.in(-g.reach, g.reach), 0, g.z + r.in(-g.reach, g.reach)),
                         .heading = r.in(0, 6.28f), .r = { hash(tries, (int)animals.size()) }, .feet = zoo[g.kind].feet };
            if (!clear(a, a.position)) continue;
            a.rest(zoo[a.kind]);
            a.now.time = r.in(0, 4); a.wait *= r.next(); a.fade = 1;       // not all in step
            animals.push_back(a);
            i++;
        }

    std::vector<placed_grass> meadow((size_t)MEADOW * MEADOW);
    parallel_rows(MEADOW, [&](int j) {
        for (int i = 0; i < MEADOW; i++) {
            rng c{ hash(i, j) };
            float x = i - MEADOW / 2 + c.in(0.2f, 0.8f), z = j - MEADOW / 2 + c.in(0.2f, 0.8f), h = height(x, z);
            vec3 n = land_normal(x, z, 0.5f);
            float lush = fbm(x * 0.05f, z * 0.05f, 4), size = ramp(0.45f, 1.3f, h + lush * 0.5f) * ramp(0.78f, 0.90f, n.y) * (0.95f + lush * 0.6f) * c.in(0.8f, 1.2f);
            if (size < 0.15f) continue;
            int dry = (int)(c.in(0.72f, 1) * 255);
            int flower = -1;
            for (int k = 0; k < 3; k++) if (noise(x * 0.07f + k * 31, z * 0.07f - k * 17) > 0.10f && c.next() < 0.6f) flower = k;
            meadow[(size_t)j * MEADOW + i] = { { x, h, z }, { -n.x / n.y, -n.z / n.y }, c.in(0, 6.28f), size,
                                               pip_rgba(dry, dry, dry), flower };
        }
    });

    std::vector<vec2> lake_tiles;       // those that have open water anywhere along the way they slide
    for (int z = -5; z < 3; z++)
        for (int x = -5; x < 5; x++) {
            bool wet = false;
            for (int i = 0; i <= 48 && !wet; i++)
                for (int j = 0; j <= 24 && !wet; j++) wet = height((x + i / 24.0f) * WATER_TILE, (z + j / 24.0f) * WATER_TILE) < 0.1f;
            if (wet) lake_tiles.push_back({ x * WATER_TILE, z * WATER_TILE });
        }

    pip_mesh land = make_land();
    pip_material soil = make_land_material();
    pip_log("nature: %zu full trees, %zu distant ones, %zu rocks, %zu animals; made in %.1f s", near_trees, trees.size() - near_trees, stones.size(), animals.size(),
            std::chrono::duration<double>(std::chrono::steady_clock::now() - load_start).count());

    // ---- fly around ----
    pip_camera camera = { .fovy = 0.95f };
    float yaw = 0, pitch = 0, queue_ms = 0;
    bool text = argc < 3, clusters = false;
    auto look_from = [&](int view) {
        vec3 from = VIEWS[view][0], to = VIEWS[view][1];
        camera.position = v3(from.x, fmaxf(height(from.x, from.z), 0) + from.y, from.z);
        vec3 d = v3norm(v3sub(v3(to.x, fmaxf(height(to.x, to.z), 0) + to.y, to.z), camera.position));
        yaw = atan2f(d.x, -d.z); pitch = asinf(d.y);
    };
    look_from(argc > 1 ? std::clamp(atoi(argv[1]), 1, 6) - 1 : 0);

    while (pip_frame()) {
        float time = (float)pip_time();
        if (pip_key_pressed(PIP_KEY_ESC)) pip_quit();
        if (pip_key_pressed('H')) text = !text;
        if (pip_key_pressed('C')) pip_set_view((clusters = !clusters) ? PIP_VIEW_CLUSTERS : PIP_VIEW_SHADED);
        for (int i = 0; i < 6; i++) if (pip_key_pressed('1' + i)) look_from(i);
        if (pip_key_down(PIP_MOUSE_RIGHT)) {
            yaw += pip_mouse_delta().x * 0.003f;
            pitch = std::clamp(pitch - pip_mouse_delta().y * 0.003f, -1.5f, 1.5f);
        }
        camera.direction = v3(sinf(yaw) * cosf(pitch), sinf(pitch), -cosf(yaw) * cosf(pitch));
        float step = pip_dt() * (pip_key_down(PIP_KEY_SHIFT) ? 40.0f : 6.0f);
        camera.position = v3add(camera.position, v3scale(camera.direction, step * (pip_key_down('W') - pip_key_down('S'))));
        camera.position = v3add(camera.position, v3scale(v3(cosf(yaw), 0, sinf(yaw)), step * (pip_key_down('D') - pip_key_down('A'))));
        camera.position.y += step * (pip_key_down('E') - pip_key_down('Q'));
        camera.position.y = fmaxf(camera.position.y, fmaxf(height(camera.position.x, camera.position.z), 0) + 0.3f);

        auto start = std::chrono::steady_clock::now();
        for (const placed_tree& t : trees) {
            vec2 wind = wind_at(t.position.x, t.position.z, time + t.phase);
            mat4 m = plant(t.position, t.turn, t.size, t.size, {}, { wind.x * 0.05f, wind.y * 0.05f });
            if (t.kind == KINDS) { pip_draw({ .mesh = distant_pine, .material = pine, .transform = m, .tint = t.tint }); continue; }
            float away = v3len(v3sub(t.position, camera.position)) / t.size;
            int level = away < 38 ? 0 : away < 130 ? 1 : 2;
            pip_draw({ .mesh = kinds[t.kind].bark[level], .material = bark, .transform = m });
            pip_draw({ .mesh = kinds[t.kind].leaves[level], .material = t.kind >= SPRUCE ? pine : t.golden ? autumn : leaf, .transform = m, .tint = t.tint });
        }
        for (const placed_rock& s : stones) pip_draw({ .mesh = rocks[s.kind], .material = rock, .transform = s.transform, .tint = s.tint });
        for (animal& a : animals) {
            update(a, zoo[a.kind], pip_dt(), clear);
            pip_draw_model_desc draw = { .model = zoo[a.kind].model, .transform = stand(a, a.size * zoo[a.kind].size), .now = a.now, .before = a.before, .fade = a.fade };
            pip_plant_feet(draw, a.feet.data(), (int)a.feet.size(), pip_dt(), [](float x, float z, void*) { return height(x, z); });
            pip_draw_model(draw);
        }
        const int reach = 90;
        int cx = (int)floorf(camera.position.x) + MEADOW / 2, cz = (int)floorf(camera.position.z) + MEADOW / 2;
        for (int j = std::max(cz - reach, 0); j < std::min(cz + reach, MEADOW); j++)
            for (int i = std::max(cx - reach, 0); i < std::min(cx + reach, MEADOW); i++) {
                const placed_grass& g = meadow[(size_t)j * MEADOW + i];
                float away = v3len(v3sub(g.position, camera.position)), fade = 1 - ramp(reach * 0.7f, reach, away);
                if (g.size == 0 || fade <= 0) continue;
                mat4 m = plant(g.position, g.turn, 1, g.size * fade, g.slope, wind_at(g.position.x, g.position.z, time));
                pip_draw({ .mesh = lawn[away < 9 ? 0 : away < 28 ? 1 : 2][(i * 7 + j) % 3], .material = away < 28 ? grass : grass_far, .transform = m, .tint = g.tint });
                if (g.flower >= 0 && away < 55) pip_draw({ .mesh = flowers[g.flower], .material = flower_paint[g.flower], .transform = m, .tint = g.tint });
            }
        // Last, because most of it is hidden: the GPU skips pixels that already have something nearer.
        pip_draw({ .mesh = land, .material = soil });
        float slide = fmodf(time * 0.35f, WATER_TILE);
        for (vec2 tile : lake_tiles) pip_draw({ .mesh = lake, .material = water, .transform = mat4_translate(tile.x + slide, 0, tile.y) });
        queue_ms = mix(queue_ms, std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count(), 0.1f);
        pip_render(camera);

        if (text) {
            pip_stats s = pip_get_stats();
            pip_draw_rect({ 16, 16, 470, 92 }, pip_rgba(0, 0, 0, 120), { .radius = 8 });
            pip_draw_textf(28, 24, 18, PIP_WHITE, "GPU %.1f ms   queueing %.1f ms   render call %.1f ms", s.gpu_ms, queue_ms, s.cpu_ms);
            pip_draw_textf(28, 50, 18, PIP_WHITE, "%u instances   %.1fM triangles, shadows %.1fM, lake %.1fM", s.instances, s.triangles_drawn / 1e6f,
                           s.shadow_triangles / 1e6f, s.mirror_triangles / 1e6f);
            pip_draw_textf(28, 76, 18, PIP_WHITE, "%u of %u clusters", s.clusters_drawn, s.clusters);
        }
    }
    pip_log("nature: queueing took %.2f ms per frame", queue_ms);
    return pip_shutdown();
}
