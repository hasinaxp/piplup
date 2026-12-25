// CPU-side checks: clusters, PNG, fonts, models. No window, no GPU. Exit code 0 = all passed.
#define PIP_IMPLEMENTATION
#include "../piplup/piplup.h"

#define CHECK(condition) do { if (!(condition)) { printf("FAILED line %d: %s\n", __LINE__, #condition); return 1; } } while (0)

// The names of a struct's fields in order, without padding, read from the source text after `opening`.
static std::vector<std::string> field_names(const char* path, const char* opening) {
    std::vector<uint8_t> file;
    pip__platform_read_file(path, file);
    std::string text(file.begin(), file.end()), name;
    size_t at = text.find(opening);
    if (at == std::string::npos) return {};
    std::vector<std::string> names;
    int bracket = 0;
    for (at += strlen(opening); text[at] != '}'; at++) {
        char c = text[at];
        if (c == '/' && text[at + 1] == '/') at = text.find('\n', at);
        else if (c == '[' || c == ']') bracket += c == '[' ? 1 : -1;
        else if (bracket) continue;
        else if (c == ',' || c == ';') { if (name.compare(0, 3, "pad")) names.push_back(name); name.clear(); }
        else if (isalnum((uint8_t)c) || c == '_') name += c;
        else if (at + 1 < text.size() && (isalpha((uint8_t)text[at + 1]) || text[at + 1] == '_')) name.clear();   // that was the type
    }
    return names;
}

int main() {
    // The shaders read these structs by position. Two fields swapped once made the GPU write all over its memory.
    for (auto pair : { std::pair{ "buffer Scene {", "struct pip__gpu_scene {" }, std::pair{ "struct Cluster  {", "struct pip__gpu_cluster  {" }, std::pair{ "struct Instance {", "struct pip__gpu_instance {" }, std::pair{ "struct Material {", "struct pip__gpu_material {" },
                       std::pair{ "struct Light    {", "struct pip__gpu_light    {" }, std::pair{ "struct Particle {", "struct pip__gpu_particle {" } }) {
        auto glsl = field_names("piplup/shaders/common.glsl", pair.first), cpp = field_names(strstr(pair.second, "material") || strstr(pair.second, "cluster") ? "piplup/core/mesh.hpp" : "piplup/core/renderer.hpp", pair.second);
        for (size_t i = 0; i < std::max(glsl.size(), cpp.size()); i++)
            if (i >= glsl.size() || i >= cpp.size() || glsl[i] != cpp[i])
                printf("%s field %zu: %s in the shader, %s in C++\n", pair.first, i, i < glsl.size() ? glsl[i].c_str() : "-", i < cpp.size() ? cpp[i].c_str() : "-");
        CHECK(!glsl.empty() && glsl == cpp);
    }

    // a bumpy, open grid: 2 * 60 * 50 triangles, with a flat part and a curved part
    std::vector<pip_vertex> vertices;
    std::vector<uint32_t> source;
    for (int z = 0; z <= 50; z++)
        for (int x = 0; x <= 60; x++)
            vertices.push_back({ v3((float)x, x > 30 ? sinf(x * 0.4f) * cosf(z * 0.3f) * 2 : 0, (float)z), v3(0, 1, 0), {} });
    for (uint32_t z = 0; z < 50; z++)
        for (uint32_t x = 0; x < 60; x++) {
            uint32_t a = z * 61 + x, b = a + 61;
            for (uint32_t i : { a, b, a + 1, a + 1, b, b + 1 }) source.push_back(i);
        }
    std::vector<uint32_t> indices;
    auto clusters = pip__build_clusters({ vertices.data(), (uint32_t)vertices.size(), source.data(), (uint32_t)source.size() }, indices);

    // the same triangles come out, each exactly once, with the same winding
    auto sorted = [](const std::vector<uint32_t>& list) {
        std::vector<std::string> keys;
        for (size_t i = 0; i < list.size(); i += 3)
            keys.push_back(std::to_string(list[i]) + "," + std::to_string(list[i + 1]) + "," + std::to_string(list[i + 2]));
        std::sort(keys.begin(), keys.end());
        return keys;
    };
    CHECK(sorted(source) == sorted(indices));
    CHECK(clusters.size() == (6000 + 127) / 128);

    uint32_t next = 0, cone_culled = 0;
    for (auto& cluster : clusters) {
        CHECK(cluster.first_index == next);
        CHECK(cluster.triangle_count >= 1 && cluster.triangle_count <= 128);
        next += cluster.triangle_count * 3;
        vec3 center = { cluster.sphere.x, cluster.sphere.y, cluster.sphere.z };
        for (uint32_t i = 0; i < cluster.triangle_count * 3; i++)
            CHECK(v3len(v3sub(vertices[indices[cluster.first_index + i]].position, center)) <= cluster.sphere.w);

        // from any eye, a cluster the cone test drops must have no triangle facing that eye
        for (int e = 0; e < 500; e++) {
            vec3 eye = v3(30 + 80 * sinf(e * 1.3f), 60 * sinf(e * 2.1f), 25 + 80 * cosf(e * 0.7f));
            vec3 to = v3sub(center, eye);
            if (v3dot(to, cluster.cone_axis) < cluster.cone_cutoff * v3len(to) + cluster.sphere.w) continue;
            cone_culled++;
            for (uint32_t t = 0; t < cluster.triangle_count; t++) {
                const uint32_t* tri = &indices[cluster.first_index + t * 3];
                vec3 a = vertices[tri[0]].position, b = vertices[tri[1]].position, c = vertices[tri[2]].position;
                CHECK(v3dot(v3cross(v3sub(b, a), v3sub(c, a)), v3sub(eye, a)) <= 1e-3f);
            }
        }
    }
    CHECK(next == indices.size());
    CHECK(cone_culled > 0);     // otherwise the loop above proved nothing

    // Levels of detail: seen from anywhere, what cull.comp picks from a closed ball is closed too, and near the real shape.
    {
        const int rings = 64, segments = 128;
        std::vector<pip_vertex> ball;
        std::vector<uint32_t> triangles, all;
        for (int r = 0; r <= rings; r++)
            for (int s = 0; s <= segments; s++) {
                float down = PIP_PI * r / rings, around = 2 * PIP_PI * (s % segments) / segments, wide = r % rings ? sinf(down) : 0;
                vec3 n = { wide * cosf(around), cosf(down), wide * sinf(around) };
                ball.push_back({ n, n, { (float)s / segments, (float)r / rings } });       // the texture has a seam
            }
        for (int r = 0; r < rings; r++)
            for (int s = 0; s < segments; s++) {
                uint32_t a = r * (segments + 1) + s, b = a + segments + 1;
                if (r > 0)         for (uint32_t i : { a, a + 1, b })     triangles.push_back(i);
                if (r < rings - 1) for (uint32_t i : { a + 1, b + 1, b }) triangles.push_back(i);
            }
        auto levels = pip__build_clusters({ ball.data(), (uint32_t)ball.size(), triangles.data(), (uint32_t)triangles.size() }, all);
        pip__add_lods(ball.data(), (uint32_t)ball.size(), all, levels);
        std::vector<uint32_t> point_of = pip__find_points(ball.data(), (uint32_t)ball.size());
        size_t fewest = SIZE_MAX;
        for (float away : { 1.1f, 1.5f, 3.f, 6.f, 12.f, 25.f, 50.f, 200.f, 5000.f }) {
            auto shows = [&](float error, vec4 s) { return error * 800 > fmaxf(v3len(v3sub({ s.x, s.y, s.z }, v3(away, 0, 0))) - s.w, 0.05f); };
            std::vector<std::pair<uint32_t, uint32_t>> edges, turned;
            float error = 0;
            for (auto& c : levels) {
                CHECK(c.coarser_error > c.lod_error);
                if (shows(c.lod_error, c.lod_sphere) || !shows(c.coarser_error, c.coarser_sphere)) continue;
                error = fmaxf(error, c.lod_error);
                for (uint32_t i = 0; i < c.triangle_count * 3; i++) {
                    uint32_t from = point_of[all[c.first_index + i]], to = point_of[all[c.first_index + (i % 3 == 2 ? i - 2 : i + 1)]];
                    edges.push_back({ from, to });
                    turned.push_back({ to, from });
                    vec3 middle = v3scale(v3add(ball[all[c.first_index + i]].position, ball[all[c.first_index + (i % 3 == 2 ? i - 2 : i + 1)]].position), 0.5f);
                    CHECK(1 - v3len(middle) < error * 2 + 0.002f);
                }
            }
            std::sort(edges.begin(), edges.end());
            std::sort(turned.begin(), turned.end());
            CHECK(!edges.empty() && edges == turned);       // every edge has its other side: no cracks, nothing twice
            fewest = std::min(fewest, edges.size() / 3);
        }
        CHECK(fewest < 200);        // of 16128

        // loose blades of grass must not vanish one by one
        std::vector<pip_vertex> grass;
        std::vector<uint32_t> blades;
        for (int i = 0; i < 1000; i++) {
            vec3 at = { sinf(i * 1.7f), 0, cosf(i * 2.9f) };
            for (vec3 p : { v3(0, 0, 0), v3(0.01f, 0, 0), v3(0.005f, 0.3f, 0) }) { blades.push_back((uint32_t)grass.size()); grass.push_back({ v3add(at, p), v3(0, 0, 1), {} }); }
        }
        levels = pip__build_clusters({ grass.data(), 3000, blades.data(), 3000 }, all);
        pip__add_lods(grass.data(), 3000, all, levels);
        for (auto& c : levels) CHECK(c.coarser_error > 0.1f);
    }

    // images survive being saved and loaded; noise, flat areas and repeats take different paths
    const char* file = "build\\check.png";
    for (int channels : { 3, 4 }) {
        const int width = 301, height = 97;
        std::vector<uint8_t> pixels((size_t)width * height * channels);
        uint32_t random = 1;
        for (size_t i = 0; i < pixels.size(); i++) {
            random = random * 1664525 + 1013904223;
            size_t row = i / ((size_t)width * channels);
            pixels[i] = row < 30 ? (uint8_t)(random >> 24) : row < 60 ? 200 : (uint8_t)(i * 7 % 50);
        }
        CHECK(pip_save_image(file, pixels.data(), width, height, channels));
        pip_image back = pip_load_image(file);
        CHECK(back.width == width && back.height == height);
        for (int i = 0; i < width * height; i++)
            for (int c = 0; c < 4; c++) CHECK(back.pixels[i * 4 + c] == (c < channels ? pixels[(size_t)i * channels + c] : 255));
        pip_free_image(back);
    }
    CHECK(pip_error_count() == 0);

    // damaged files are refused or decode to something, but never read or write out of bounds
    std::vector<uint8_t> good, font;
    CHECK(pip__platform_read_file(file, good));
    CHECK(pip__platform_read_file(pip__platform_default_fonts()[0].c_str(), font));
    uint32_t random = 7;
    auto roll = [&] { return random = random * 1664525 + 1013904223, random >> 8; };
    for (int i = 0; i < 300; i++) {
        std::vector<uint8_t> bad = good;
        for (int n = 0; n < 4; n++) bad[roll() % bad.size()] = (uint8_t)roll();
        if (i % 3 == 0) bad.resize(roll() % bad.size());
        pip_image image = {};
        pip__decode_png(bad.data(), bad.size(), image);
        pip_free_image(image);
    }

    // letters: '=' is two bars, so solid, empty and solid again going down its middle
    CHECK(pip_measure_text("hello", 48).x > pip_measure_text("hell", 48).x);
    CHECK(fabsf(pip_measure_text("hello", 24).x * 2 - pip_measure_text("hello", 48).x) < 0.01f);
    pip__glyph equals = pip__get_glyph(pip__fonts.files[0], '=');
    std::string down;
    for (int y = 0; y < equals.height; y++) {
        bool solid = pip__fonts.atlas[(size_t)(equals.y + y) * PIP__ATLAS_SIZE + equals.x + equals.width / 2] > 127;
        if (down.empty() || (down.back() == '#') != solid) down += solid ? '#' : '.';
    }
    CHECK(down == ".#.#.");
    CHECK(pip__get_glyph(pip__fonts.files[0], 0xE9).height > pip__get_glyph(pip__fonts.files[0], 'e').height);   // e with an accent
    for (int i = 0; i < 100; i++) {
        pip__font_file f = {};
        f.data = font;
        for (int n = 0; n < 2000; n++) f.data[roll() % f.data.size()] = (uint8_t)roll();
        size_t head = pip__font_table(f, "head"), maxp = pip__font_table(f, "maxp");
        f.loca = pip__font_table(f, "loca"); f.glyf = pip__font_table(f, "glyf"); f.hmtx = pip__font_table(f, "hmtx");
        f.cmap = pip__pick_cmap(f, pip__font_table(f, "cmap"));
        f.long_loca = f.u16(head + 50); f.glyph_count = f.u16(maxp + 4); f.metric_count = 1; f.scale = 0.02f;
        pip__fonts.shelf_x = pip__fonts.shelf_y = pip__fonts.shelf_height = 0;
        for (uint32_t c = 33; c < 60; c++) pip__make_glyph(f, c);
    }
    const char* broken = "\xC3";     // half a character, then the end
    CHECK(pip__next_character(broken) == 0xFFFD && *broken == 0);

    // a curve goes through its keys: linear and stepped half way between two, cubic with flat slopes too
    pip__gltf_channel curve = { 0, pip__gltf_channel::MOVE, pip__gltf_channel::LINEAR, { 1, 3 }, { 0, 0, 0, 4, 8, 0 } };
    float v[4];
    pip__sample_channel(curve, 2, v);
    CHECK(v[0] == 2 && v[1] == 4);
    pip__sample_channel(curve, 9, v);
    CHECK(v[0] == 4 && v[1] == 8);
    curve.curve = pip__gltf_channel::STEP;
    pip__sample_channel(curve, 2.9f, v);
    CHECK(v[0] == 0 && v[1] == 0);
    curve.curve = pip__gltf_channel::CUBIC;
    curve.values = { 0,0,0, 0,0,0, 2,0,0,  2,0,0, 4,8,0, 0,0,0 };      // x is the straight line with slope 2, y eases in and out
    pip__sample_channel(curve, 1.5f, v);
    CHECK(fabsf(v[0] - 1) < 1e-5f && fabsf(v[1] - 1.25f) < 1e-5f);

    pip__gltf fox;
    std::string why;
    CHECK(pip__load_gltf("examples/assets/fox.glb", fox, why));
    CHECK(fox.clips.size() == 3 && fox.clips[1].name == "Walk" && fox.skins[0].joints.size() == 24 && fox.parts.size() == 1);
    const pip__gltf_primitive& body = fox.primitives[0];
    CHECK(body.vertices.size() == 1728 && fabsf(v3len(body.vertices[5].normal) - 1) < 1e-4f);
    pip_mesh_desc fox_mesh = { body.vertices.data(), (uint32_t)body.vertices.size(), body.indices.data(), (uint32_t)body.indices.size() };
    clusters = pip__build_clusters(fox_mesh, indices);
    std::vector<uint32_t> joints = pip__find_joints(clusters, indices, body.skins.data());
    // What cull.comp relies on: a cluster whose sphere is outside a plane under each of its bones is outside it altogether.
    uint32_t bone_culled = 0;
    auto move = [](const mat4& m, vec3 p) {
        return v3(m.data[0] * p.x + m.data[4] * p.y + m.data[8] * p.z + m.data[12], m.data[1] * p.x + m.data[5] * p.y + m.data[9] * p.z + m.data[13],
                  m.data[2] * p.x + m.data[6] * p.y + m.data[10] * p.z + m.data[14]);
    };
    for (int t = 0; t < 40; t++) {
        std::vector<mat4> bones;
        pip__pose_nodes(fox, { t % 3, t * 0.13f }, { 0, t * 0.2f }, t % 5 / 4.0f, bones);
        std::vector<mat4> skin;
        for (int j = 0; j < 24; j++) skin.push_back(mat4_mul(bones[fox.skins[0].joints[j]], fox.skins[0].inverse_bind[j]));
        vec3 n = v3norm(v3(sinf(t * 1.7f), sinf(t * 2.9f), cosf(t * 1.1f)));
        float d = 30 * sinf(t * 0.9f) - v3dot(n, v3(0, 40, 0));
        for (auto& cluster : clusters) {
            bool outside = true;
            for (uint32_t j = 0; j < cluster.joint_count; j++) {
                const mat4& m = skin[joints[cluster.first_joint + j]];
                float scale = sqrtf(fmaxf(v3dot({ m.data[0], m.data[1], m.data[2] }, { m.data[0], m.data[1], m.data[2] }),
                                    fmaxf(v3dot({ m.data[4], m.data[5], m.data[6] }, { m.data[4], m.data[5], m.data[6] }), v3dot({ m.data[8], m.data[9], m.data[10] }, { m.data[8], m.data[9], m.data[10] }))));
                outside = outside && v3dot(n, move(m, { cluster.sphere.x, cluster.sphere.y, cluster.sphere.z })) + d < -cluster.sphere.w * scale;
            }
            if (!outside) continue;
            bone_culled++;
            for (uint32_t i = 0; i < cluster.triangle_count * 3; i++) {
                uint32_t vertex = indices[cluster.first_index + i];
                vec3 p = {};
                for (int k = 0; k < 4; k++) p = v3add(p, v3scale(move(skin[body.skins[vertex].joints[k]], body.vertices[vertex].position), body.skins[vertex].weights[k] / 65535.0f));
                CHECK(v3dot(n, p) + d < 0.01f);     // a ten-thousandth of the fox
            }
        }
    }
    CHECK(bone_culled > 0);

    // a bent leg: the foot arrives, bones keep their length, the ankle keeps its angle, and nothing else moves
    auto joint = [&](const char* name) { for (int i = 0; i < (int)fox.nodes.size(); i++) if (fox.nodes[i].name == name) return i; return -1; };
    const int hip = joint("b_LeftLeg01_015"), knee = joint("b_LeftLeg02_016"), ankle = joint("b_LeftFoot01_017"), foot = joint("b_LeftFoot02_018"), head = joint("b_Head_05");
    pip_limb leg = { .hinge = knee, .tip = foot };
    CHECK(pip__good_limb(fox, leg) && !pip__good_limb(fox, { .hinge = foot, .tip = knee }) && !pip__good_limb(fox, { .hinge = knee, .tip = head }) && !pip__good_limb(fox, {}));
    for (int t = 0; t < 60; t++) {
        std::vector<mat4> posed, bent;
        pip__pose_nodes(fox, { t % 3, t * 0.07f }, {}, 1, posed);
        bent = posed;
        auto apart = [](const std::vector<mat4>& n, int a, int b) { return v3len(v3sub(pip__place(n[a]), pip__place(n[b]))); };
        bool too_far = t % 6 == 5;
        vec3 from = pip__place(posed[foot]), target = v3add(from, too_far ? v3(300, -200, 90) : v3(3 * sinf(t * 1.f), 4 + 4 * sinf(t * 2.f), 4 * cosf(t * 3.f)));
        pip__bend_limb(fox, leg, target, bent);
        if (!too_far) CHECK(v3len(v3sub(pip__place(bent[foot]), target)) < 0.05f);      // of a leg 48 long
        for (auto [a, b] : { std::pair{ hip, knee }, { knee, ankle }, { ankle, foot } }) CHECK(fabsf(apart(posed, a, b) - apart(bent, a, b)) < 0.01f);
        for (int i = 0; i < 12; i++) CHECK(fabsf(posed[ankle].data[i] - bent[ankle].data[i]) < 1e-3f);
        CHECK(!memcmp(&posed[head], &bent[head], sizeof(mat4)) && v3len(v3sub(pip__place(posed[hip]), pip__place(bent[hip]))) < 0.001f);
    }

    // damaged models too are refused or load as something harmless
    std::vector<uint8_t> model;
    int survived = 0;
    CHECK(pip__platform_read_file("examples/assets/fox.glb", model));
    uint32_t json_size;
    memcpy(&json_size, &model[12], 4);
    for (int i = 0; i < 400; i++) {
        std::vector<uint8_t> bad = model;
        for (int n = 0; n < 3; n++) bad[i % 2 ? 20 + roll() % json_size : roll() % bad.size()] = (uint8_t)(i % 4 == 1 ? '0' + roll() % 10 : roll());
        if (i % 10 == 0) bad.resize(roll() % bad.size());
        CHECK(pip__platform_write_file("build/check.glb", bad.data(), bad.size()));
        pip__gltf broken_model;
        if (!pip__load_gltf("build/check.glb", broken_model, why)) continue;
        survived++;
        std::vector<mat4> bones;
        for (int c = 0; c < (int)broken_model.clips.size(); c++) pip__pose_nodes(broken_model, { c, i * 0.1f }, {}, 0.5f, bones);
    }
    CHECK(survived > 20 && survived < 380);
    std::string deep(100000, '[');
    pip__json nested;
    CHECK(!pip__parse_json(deep.data(), deep.size(), nested));

    // handles: one of something freed never fits again, though its number does
    pip__slots slots;
    uint32_t a = slots.take(), b = slots.take();
    CHECK(a == 0 && b == 1 && slots.holds(a) && slots.holds(b) && !slots.holds(2));
    slots.end(b);
    CHECK(!slots.holds(b) && pip__slots::index(slots.take()) == 2);     // not used again before it is let go
    slots.reuse(b);
    uint32_t c = slots.take();
    CHECK(pip__slots::index(c) == 1 && c != b && slots.holds(c) && !slots.holds(b));

    // memory for meshes: nothing overlaps, neighbouring holes become one, and in the end all of it is free again
    pip__pool pool = {};
    std::vector<pip__span> live;
    uint64_t used = 0, most = 0;
    for (int i = 0; i < 20000; i++) {
        if (live.empty() || (roll() % 100 < 52 && live.size() < 200)) {
            pip__span span = { 0, (1 + roll() % 50) * 32 };
            span.offset = pool.place(span.bytes);
            CHECK(span.offset % 32 == 0 && span.offset + span.bytes <= pool.end);
            for (auto& other : live) CHECK(span.offset + span.bytes <= other.offset || other.offset + other.bytes <= span.offset);
            live.push_back(span);
            used += span.bytes;
        } else {
            size_t which = roll() % live.size();
            pool.free(live[which]);
            used -= live[which].bytes;
            live[which] = live.back();
            live.pop_back();
        }
        most = std::max(most, used);
        uint64_t holes = 0;
        for (size_t h = 0; h < pool.holes.size(); h++) {
            holes += pool.holes[h].bytes;
            CHECK(pool.holes[h].offset + pool.holes[h].bytes < (h + 1 < pool.holes.size() ? pool.holes[h + 1].offset : pool.end));
        }
        CHECK(used + holes == pool.end);
    }
    CHECK(pool.end < most * 2);
    for (auto& span : live) pool.free(span);
    CHECK(pool.end == 0 && pool.holes.empty());

    // see-through things: far to near, clusters numbered on from the solid ones, neighbours joined, a glass's back first
    pip__scene scene = {};
    scene.solid = 10;
    auto thing = [&](float z, uint32_t mesh_clusters, uint32_t flags) { scene.see_through.push_back({ .center = v3(0, 0, z), .instance = { .flags = flags }, .clusters = mesh_clusters }); };
    thing(-2, 3, 11); thing(-9, 4, 12); thing(-5, 1, 13); thing(-5, 1, 14);
    scene.see_through.push_back({ .center = v3(0, 0, -3), .first_particle = 1, .particle_count = 3 });
    for (float z : { 0.f, -3.f, -4.f, -2.f }) scene.particles.push_back({ .position = v3(0, 0, z) });
    auto runs = pip__sort_see_through(scene, v3(0, 0, 0));
    CHECK(runs.size() == 3 && !runs[0].particles && runs[0].first == 0 && runs[0].count == 6 && runs[1].particles && runs[1].count == 3 && runs[2].first == 6 && runs[2].count == 3);
    uint32_t order[] = { 12, 13, 14, 11 }, starts[] = { 10, 14, 15, 16 };
    for (int i = 0; i < 4; i++) CHECK(scene.instances[i].flags == order[i] && scene.instances[i].first_candidate == starts[i]);
    CHECK(scene.particles[1].position.z == -4 && scene.particles[2].position.z == -3 && scene.particles[3].position.z == -2);

    // an emitter makes as many as it should at any frame rate, moves them alike, leaves an even trail, and lets them die
    for (float fps : { 20.f, 144.f }) {
        pip__emitters.clear();
        pip__emitters.push_back({ .desc = { .rate = 50, .life = 100, .velocity = { 0, 0, 0 }, .spread = 0, .pull = { 0, 2, 0 }, .variety = 0 }, .random = 1, .alive = true });
        int steps = (int)(2 * fps);
        for (int i = 1; i <= steps; i++) pip_update_emitter({ 1 }, v3(10.0f * i / steps, 0, 0), 1 / fps);
        CHECK(abs(pip_particle_count({ 1 }) - 100) <= 1);
        std::vector<float> x;
        float highest = 0;
        for (auto& p : pip__emitters[0].particles) { x.push_back(p.position.x); highest = fmaxf(highest, p.position.y); }
        std::sort(x.begin(), x.end());
        for (size_t i = 1; i < x.size(); i++) if (x[i] > 0.5f) CHECK(x[i] - x[i - 1] < 0.25f);     // 0.1 apart
        CHECK(fabsf(highest - 4) < 0.25f);                                                       // 1/2 * 2 * 2^2
        pip_update_emitter({ 1 }, {}, 200, false);
        CHECK(pip_particle_count({ 1 }) == 0);
        pip_free_emitter({ 1 });
    }

    // misuse reports an error instead of crashing
    CHECK(pip_gen_cube(v3(1, 1, 1)).id == 0 && pip_error_count() > 0);
    printf("all checks passed (%u cone and %u bone rejections verified, %d of 400 damaged models still loaded)\n", cone_culled, bone_culled, survived);
    return 0;
}
