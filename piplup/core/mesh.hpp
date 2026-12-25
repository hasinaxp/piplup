// piplup - meshes, the clusters they are cut into, and materials.
#ifndef PIP_MESH_HPP
#define PIP_MESH_HPP
#include "texture.hpp"
#include <atomic>
#include <thread>

struct pip_mesh     { uint32_t id; };
struct pip_material { uint32_t id; };

struct pip_vertex { vec3 position; vec3 normal; vec2 uv; };

struct pip_mesh_desc {
    const pip_vertex* vertices = nullptr;   // copied, yours to free afterwards
    uint32_t          vertex_count = 0;
    const uint32_t*   indices = nullptr;    // three per triangle, counter-clockwise from outside
    uint32_t          index_count = 0;
};

struct pip_material_desc {
    pip_color color     = PIP_WHITE;        // alpha below 255 = see-through, like glass: it still reflects
    bool      see_through = false;          // set this when it is the texture that has the alpha: see-through things
                                            // cast no shadow, and are drawn after all others, from far to near
    float     metallic  = 0;                // 0 = plastic, wood, stone; 1 = bare metal
    float     roughness = 0.6f;             // 0 = mirror, 1 = chalk
    float     specular  = 1;                // how much non-metals shine; near 0 for grass, moss, fur
    vec3      emissive  = {};               // linear light given off; may exceed 1
    pip_texture texture = {};               // multiplies color
    vec2      uv_scale  = { 1, 1 };         // how often the texture repeats across the mesh's uvs
    pip_texture normal_map = {};            // glTF style (green = up the picture); load it with .linear = true
    float     normal_strength = 1;
    pip_texture surface_map = {};           // glTF style: green multiplies roughness, blue metallic; load with .linear = true
    float     occlusion = 0;                // how much the red of surface_map darkens creases, 0 to 1
    pip_texture emissive_map = {};          // multiplies emissive, so set that too
    float     alpha_cutoff = 0;             // above 0: holes where the alpha of texture is lower, for leaves, fences and
                                            // hair; 0.5 is usual. Shows both sides, and costs more than a solid material
    float     translucency = 0;             // leaves, cloth: how much sun from behind shines through, 0 to 1
    bool      two_sided = false;            // draws back faces too: for thin things such as leaves
    bool      mirror = false;               // level and flat, like a lake or a polished floor: reflects the whole
                                            // scene instead of just the sky. See mirror_height in pip_environment
    bool      casts_shadow = true;          // turn off for small distant clutter: shadows cost as much as drawing
    bool      in_reflections = true;        // likewise for what .mirror materials show
};

pip_mesh     pip_make_mesh(const pip_mesh_desc& desc);              // returns {} and reports why on bad input
pip_material pip_make_material(const pip_material_desc& desc = {});
void         pip_set_material(pip_material material, const pip_material_desc& desc);   // change it, any frame
// Freeing: at any time, also something queued this frame. Its memory is used for the next thing loaded. A handle of
// something freed is an error to use, never something else.
void         pip_free_mesh(pip_mesh mesh);
void         pip_free_material(pip_material material);              // its textures stay: see pip_free_texture
pip_mesh     pip_gen_cube(vec3 size);
pip_mesh     pip_gen_sphere(float radius, int rings = 32, int segments = 64);
pip_mesh     pip_gen_plane(float width, float depth);               // flat on the ground, facing up

#endif // PIP_MESH_HPP

// ============================================================================
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_MESH_IMPL)
#define PIP_MESH_IMPL

#define PIP__CLUSTER_TRIANGLES 128
#define PIP__NO_COARSER 1e30f
#include "simplify.hpp"

// mirrors shaders/common.glsl
struct pip__gpu_cluster  { vec4 sphere; vec3 cone_axis; float cone_cutoff; uint32_t first_index, triangle_count, first_joint, joint_count;
                           vec4 lod_sphere, coarser_sphere; float lod_error, coarser_error, pad[2]; };     // metres off from the full mesh: this one, and what replaces it
struct pip__vertex_skin  { uint16_t joints[4], weights[4]; };     // which bones move a vertex; the weights add up to 65535
struct pip__gpu_material { vec3 color; float specular; vec3 emissive; float metallic; float roughness; uint32_t texture_id; vec2 uv_scale;
                           uint32_t normal_map; float normal_strength, translucency; uint32_t flags;
                           uint32_t surface_map, emissive_map; float occlusion, alpha_cutoff; float opacity, pad[3]; };

#define PIP__MIRROR 4u          // in pip__gpu_material.flags
#define PIP__CUTOUT 16u
#define PIP__SEE_THROUGH 32u

struct pip__span { uint64_t offset, bytes; };
struct pip__mesh_range { uint32_t first_cluster, cluster_count, skin_offset; vec3 low, high; pip__span vertices, indices, clusters, skins, joints; };

// One big buffer that holds a kind of data for all meshes. What is freed leaves a hole for the next that fits.
// shortcut: it never gets smaller, and holes too small for anything stay; pack it between levels if that adds up
struct pip__pool {
    pip__buffer buffer;
    uint64_t end;                           // nothing is used after this
    std::vector<pip__span> holes;           // in order, never touching each other or the end

    uint64_t place(uint64_t bytes) {        // in the smallest hole that is big enough, or at the end
        size_t best = holes.size();
        for (size_t i = 0; i < holes.size(); i++)
            if (holes[i].bytes >= bytes && (best == holes.size() || holes[i].bytes < holes[best].bytes)) best = i;
        if (best == holes.size()) return (end += bytes) - bytes;
        uint64_t offset = holes[best].offset;
        holes[best] = { offset + bytes, holes[best].bytes - bytes };
        if (!holes[best].bytes) holes.erase(holes.begin() + best);
        return offset;
    }
    void free(pip__span span) {
        if (!span.bytes) return;
        size_t at = 0;
        while (at < holes.size() && holes[at].offset < span.offset) at++;
        holes.insert(holes.begin() + at, span);
        if (at + 1 < holes.size() && span.offset + span.bytes == holes[at + 1].offset) { holes[at].bytes += holes[at + 1].bytes; holes.erase(holes.begin() + at + 1); }
        if (at && holes[at - 1].offset + holes[at - 1].bytes == holes[at].offset) { holes[at - 1].bytes += holes[at].bytes; holes.erase(holes.begin() + at); }
        if (holes.back().offset + holes.back().bytes == end) { end = holes.back().offset; holes.pop_back(); }
    }
};

static struct {
    pip__pool vertices, indices, clusters;      // shared by all meshes
    pip__pool skins;                            // a pip__vertex_skin for each vertex of the meshes that have bones
    pip__pool joints;                           // for each cluster of those, the bones that move it
    pip__slots mesh_slots = { .uses = { 0 } }, material_slots;      // no mesh has number 0
    std::vector<pip__mesh_range> meshes = { {} };       // by number
    std::vector<pip__gpu_material> materials;   // by number; 0 is the default
} pip__geo;

// Puts `items` in an order where each run of `size` lies close together: cuts the longest side in two, again and again.
// `share` is where to cut; `center` gives the place of an item.
template <typename F> static void pip__sort_by_place(uint32_t* items, size_t count, size_t size, float share, const F& center) {
    if (count <= 4) return;
    vec3 low = center(items[0]), high = low;
    for (size_t i = 1; i < count; i++) {
        vec3 p = center(items[i]);
        low  = { fminf(low.x, p.x),  fminf(low.y, p.y),  fminf(low.z, p.z) };
        high = { fmaxf(high.x, p.x), fmaxf(high.y, p.y), fmaxf(high.z, p.z) };
    }
    vec3 side = v3sub(high, low);
    auto key = [&](uint32_t item) { vec3 p = center(item); return side.x >= side.y && side.x >= side.z ? p.x : side.y >= side.z ? p.y : p.z; };
    size_t runs = (count + size - 1) / size, middle = count / 2;        // inside a run the order only helps the GPU reuse vertices
    if (runs > 1) middle = std::clamp<size_t>((size_t)(runs * share + 0.5f), 1, runs - 1) * size;
    std::nth_element(items, items + middle, items + count, [&](uint32_t a, uint32_t b) { float x = key(a), y = key(b); return x != y ? x < y : a < b; });
    std::thread other;
    if (count > 50000) other = std::thread([&] { pip__sort_by_place(items, middle, size, share, center); });
    else pip__sort_by_place(items, middle, size, share, center);
    pip__sort_by_place(items + middle, count - middle, size, share, center);
    if (other.joinable()) other.join();
}

// The bounds of the triangles from `first` on: at most 128 of them.
static pip__gpu_cluster pip__make_cluster(const pip_vertex* vertices, const std::vector<uint32_t>& indices, uint32_t first, uint32_t triangle_count) {
    auto corner = [&](uint32_t i) { return vertices[i].position; };
    pip__gpu_cluster cluster{ .first_index = first, .triangle_count = triangle_count };
    const uint32_t* begin = &indices[first];
    uint32_t count = triangle_count * 3;

    // bounding sphere around the middle of the bounding box
    vec3 low = corner(begin[0]), high = low;
    for (uint32_t i = 0; i < count; i++) {
        vec3 p = corner(begin[i]);
        low  = { fminf(low.x, p.x),  fminf(low.y, p.y),  fminf(low.z, p.z) };
        high = { fmaxf(high.x, p.x), fmaxf(high.y, p.y), fmaxf(high.z, p.z) };
    }
    vec3 center = v3scale(v3add(low, high), 0.5f);
    float radius = 0;
    for (uint32_t i = 0; i < count; i++) radius = fmaxf(radius, v3len(v3sub(corner(begin[i]), center)));
    cluster.sphere = cluster.lod_sphere = { center.x, center.y, center.z, radius * 1.0001f };   // a hair over, for rounding
    cluster.coarser_error = PIP__NO_COARSER;

    // normal cone: the average direction, and how far any triangle strays from it
    vec3 normals[PIP__CLUSTER_TRIANGLES], sum = {};
    for (uint32_t t = 0; t < triangle_count; t++) {
        vec3 a = corner(begin[t * 3]), b = corner(begin[t * 3 + 1]), c = corner(begin[t * 3 + 2]);
        normals[t] = v3norm(v3cross(v3sub(b, a), v3sub(c, a)));
        sum = v3add(sum, normals[t]);
    }
    cluster.cone_axis = v3norm(sum);
    float spread = 1;
    for (uint32_t t = 0; t < triangle_count; t++)
        if (v3len(normals[t]) > 0) spread = fminf(spread, v3dot(normals[t], cluster.cone_axis));
    // a cone near or past a half sphere always shows something: cutoff 1 never culls
    cluster.cone_cutoff = spread <= 0.1f ? 1.0f : fminf(sqrtf(fmaxf(1 - spread * spread, 0)) + 0.001f, 1.0f);
    return cluster;
}

// Cuts triangles into compact clusters of 128, and adds them to both lists. first_index is relative to `indices`.
static void pip__add_clusters(const pip_vertex* vertices, const uint32_t* triangles, size_t triangle_count, std::vector<uint32_t>& indices, std::vector<pip__gpu_cluster>& clusters) {
    std::vector<uint32_t> order(triangle_count);
    std::vector<vec3> centers(triangle_count);
    for (uint32_t t = 0; t < triangle_count; t++) {
        order[t] = t;
        centers[t] = v3scale(v3add(v3add(vertices[triangles[t * 3]].position, vertices[triangles[t * 3 + 1]].position), vertices[triangles[t * 3 + 2]].position), 1 / 3.0f);
    }
    pip__sort_by_place(order.data(), order.size(), PIP__CLUSTER_TRIANGLES, 0.5f, [&](uint32_t t) { return centers[t]; });
    uint32_t start = (uint32_t)indices.size();
    for (uint32_t t : order) indices.insert(indices.end(), triangles + t * 3, triangles + t * 3 + 3);
    for (uint32_t first = 0; first < triangle_count; first += PIP__CLUSTER_TRIANGLES)
        clusters.push_back(pip__make_cluster(vertices, indices, start + first * 3, std::min<uint32_t>(PIP__CLUSTER_TRIANGLES, (uint32_t)triangle_count - first)));
}

// The mesh at full detail.
static std::vector<pip__gpu_cluster> pip__build_clusters(const pip_mesh_desc& mesh, std::vector<uint32_t>& indices) {
    std::vector<pip__gpu_cluster> clusters;
    indices.clear();
    pip__add_clusters(mesh.vertices, mesh.indices, mesh.index_count / 3, indices, clusters);
    return clusters;
}

// Levels of detail, the way Nanite makes them. Neighbouring clusters form a group; the group is simplified to half its
// triangles, with its outline locked, and cut into new clusters. These are grouped again, and so on up.
//
// A group and what replaces it share an outline, so either fits next to anything else. Which one is drawn depends on one
// number, how large the error of the simplified one is on screen, and both sides carry the same error and sphere to
// work it out from. So each cluster can decide alone (see cull.comp), and still exactly one of the two is drawn.
static void pip__add_lods(const pip_vertex* vertices, uint32_t vertex_count, std::vector<uint32_t>& indices, std::vector<pip__gpu_cluster>& clusters) {
    const uint32_t GROUP = 16, MIXED = UINT32_MAX - 1;
    std::vector<uint32_t> point_of = pip__find_points(vertices, vertex_count), pool(clusters.size());
    for (uint32_t i = 0; i < pool.size(); i++) pool[i] = i;
    // Loose leaves and grass cannot get simpler without going thin. What failed twice stays as it is, outline and all.
    std::vector<bool> locked(vertex_count), failed(clusters.size());
    for (int level = 0; !pool.empty(); level++) {
        // The cuts move from level to level, or the same outlines would stay locked all the way up.
        pip__sort_by_place(pool.data(), pool.size(), GROUP, level % 2 ? 0.38f : 0.62f, [&](uint32_t c) { vec4 s = clusters[c].sphere; return v3(s.x, s.y, s.z); });
        std::vector<uint32_t> owner(vertex_count, UINT32_MAX);
        for (uint32_t i = 0; i < pool.size(); i++)
            for (uint32_t k = 0; k < clusters[pool[i]].triangle_count * 3; k++) {
                uint32_t& o = owner[point_of[indices[clusters[pool[i]].first_index + k]]];
                o = o == UINT32_MAX || o == i / GROUP ? i / GROUP : MIXED;
            }
        std::vector<bool> fixed = locked;
        for (uint32_t p = 0; p < vertex_count; p++) if (owner[p] == MIXED) fixed[p] = true;

        // This takes nearly all the time, and no group needs another.
        struct simpler { std::vector<uint32_t> indices; std::vector<pip__gpu_cluster> clusters; float added; };     // no clusters: it did not work
        std::vector<simpler> groups((pool.size() + GROUP - 1) / GROUP);
        std::atomic<size_t> taken = 0;
        auto work = [&] {
            for (size_t g; (g = taken++) < groups.size();) {
                simpler& s = groups[g];
                std::vector<uint32_t> triangles;
                for (size_t i = g * GROUP; i < std::min<size_t>((g + 1) * GROUP, pool.size()); i++) {
                    const pip__gpu_cluster& c = clusters[pool[i]];
                    triangles.insert(triangles.end(), indices.begin() + c.first_index, indices.begin() + c.first_index + c.triangle_count * 3);
                }
                size_t before = triangles.size() / 3;
                if (before <= 32) continue;
                vec3 low = vertices[triangles[0]].position, high = low;
                for (uint32_t v : triangles) {
                    vec3 p = vertices[v].position;
                    low  = { fminf(low.x, p.x),  fminf(low.y, p.y),  fminf(low.z, p.z) };
                    high = { fmaxf(high.x, p.x), fmaxf(high.y, p.y), fmaxf(high.z, p.z) };
                }
                s.added = pip__simplify(vertices, point_of, fixed, triangles, before / 2, v3len(v3sub(high, low)) * 0.15f);
                size_t after = triangles.size() / 3;
                if (after && after <= before * 0.8f) pip__add_clusters(vertices, triangles.data(), after, s.indices, s.clusters);
            }
        };
        std::vector<std::thread> threads;
        for (size_t i = 1; i < std::min<size_t>(groups.size(), std::thread::hardware_concurrency()); i++) threads.emplace_back(work);
        work();
        for (auto& thread : threads) thread.join();

        std::vector<uint32_t> next;
        bool progress = false;
        for (size_t first = 0; first < pool.size(); first += GROUP) {
            size_t last = std::min<size_t>(first + GROUP, pool.size());
            simpler& s = groups[first / GROUP];
            float error = 0;
            vec3 center = {};
            for (size_t i = first; i < last; i++) {
                const pip__gpu_cluster& c = clusters[pool[i]];
                error = fmaxf(error, c.lod_error);
                center = v3add(center, v3scale({ c.lod_sphere.x, c.lod_sphere.y, c.lod_sphere.z }, 1.0f / (last - first)));
            }
            if (s.clusters.empty()) {       // perhaps in other company
                for (size_t i = first; i < last; i++) {
                    const pip__gpu_cluster& c = clusters[pool[i]];
                    if (!failed[pool[i]]) { failed[pool[i]] = true; next.push_back(pool[i]); continue; }
                    for (uint32_t k = 0; k < c.triangle_count * 3; k++) locked[point_of[indices[c.first_index + k]]] = true;
                }
                continue;
            }
            progress = true;
            // Never smaller than those of the finer ones: from any distance the coarser level then has the larger error.
            error = (error + s.added) * 1.0001f;
            float radius = 0;
            for (size_t i = first; i < last; i++) {
                vec4 finer = clusters[pool[i]].lod_sphere;
                radius = fmaxf(radius, v3len(v3sub({ finer.x, finer.y, finer.z }, center)) + finer.w);
            }
            vec4 sphere = { center.x, center.y, center.z, radius * 1.0001f };
            for (size_t i = first; i < last; i++) { clusters[pool[i]].coarser_sphere = sphere; clusters[pool[i]].coarser_error = error; }
            for (pip__gpu_cluster& c : s.clusters) {
                c.first_index += (uint32_t)indices.size();
                c.lod_sphere = sphere;
                c.lod_error = error;
                next.push_back((uint32_t)clusters.size());
                clusters.push_back(c);
            }
            indices.insert(indices.end(), s.indices.begin(), s.indices.end());
            failed.resize(clusters.size());
        }
        if (!progress && level) break;
        pool = std::move(next);
    }
}

// Lists the bones that move each cluster. They can carry it anywhere, so its sphere alone cannot tell the culling
// shader where it is. first_joint is relative to the list; `indices` are those of the clusters, from vertex 0.
static std::vector<uint32_t> pip__find_joints(std::vector<pip__gpu_cluster>& clusters, const std::vector<uint32_t>& indices, const pip__vertex_skin* skins) {
    std::vector<uint32_t> joints;
    for (auto& cluster : clusters) {
        cluster.first_joint = (uint32_t)joints.size();
        for (uint32_t i = 0; i < cluster.triangle_count * 3; i++) {
            const pip__vertex_skin& skin = skins[indices[cluster.first_index + i]];
            for (int k = 0; k < 4; k++)
                if (skin.weights[k] && std::find(joints.begin() + cluster.first_joint, joints.end(), skin.joints[k]) == joints.end()) joints.push_back(skin.joints[k]);
        }
        cluster.joint_count = (uint32_t)joints.size() - cluster.first_joint;
    }
    return joints;
}

// `skins` is null, or one per vertex.
static pip_mesh pip__make_mesh(const pip_mesh_desc& desc, const pip__vertex_skin* skins) {
    if (!pip__need_init("pip_make_mesh")) return {};
    if (!desc.vertices || !desc.indices || !desc.vertex_count || !desc.index_count || desc.index_count % 3) {
        pip__error("pip_make_mesh needs vertices, and indices in groups of three (got %u vertices, %u indices)", desc.vertex_count, desc.index_count);
        return {};
    }
    for (uint32_t i = 0; i < desc.index_count; i++)
        if (desc.indices[i] >= desc.vertex_count) {
            pip__error("pip_make_mesh: indices[%u] is %u, but there are only %u vertices", i, desc.indices[i], desc.vertex_count);
            return {};
        }

    std::vector<uint32_t> indices;
    std::vector<pip__gpu_cluster> clusters = pip__build_clusters(desc, indices);
    pip__add_lods(desc.vertices, desc.vertex_count, indices, clusters);
    pip__mesh_range range{ .cluster_count = (uint32_t)clusters.size() };
    range.vertices.bytes = desc.vertex_count * sizeof(pip_vertex);
    range.indices.bytes = indices.size() * sizeof(uint32_t);
    range.clusters.bytes = clusters.size() * sizeof(pip__gpu_cluster);
    for (auto [pool, span] : { std::pair{ &pip__geo.vertices, &range.vertices }, { &pip__geo.indices, &range.indices }, { &pip__geo.clusters, &range.clusters } })
        span->offset = pool->place(span->bytes);
    uint32_t base_vertex = (uint32_t)(range.vertices.offset / sizeof(pip_vertex)), base_index = (uint32_t)(range.indices.offset / sizeof(uint32_t));
    range.first_cluster = (uint32_t)(range.clusters.offset / sizeof(pip__gpu_cluster));
    range.low = range.high = desc.vertices[desc.indices[0]].position;
    for (uint32_t i = 0; i < desc.index_count; i++) {
        vec3 p = desc.vertices[desc.indices[i]].position;
        range.low  = { fminf(range.low.x, p.x),  fminf(range.low.y, p.y),  fminf(range.low.z, p.z) };
        range.high = { fmaxf(range.high.x, p.x), fmaxf(range.high.y, p.y), fmaxf(range.high.z, p.z) };
    }
    if (skins) {
        // Bones carry the clusters about, so all of them decide by the same sphere, around the whole mesh in most poses.
        vec3 center = v3scale(v3add(range.low, range.high), 0.5f);
        vec4 sphere = { center.x, center.y, center.z, v3len(v3sub(range.high, center)) * 1.5f };
        for (auto& cluster : clusters) cluster.lod_sphere = cluster.coarser_sphere = sphere;
        std::vector<uint32_t> joints = pip__find_joints(clusters, indices, skins);
        range.skins.bytes = desc.vertex_count * sizeof(pip__vertex_skin);
        range.joints.bytes = joints.size() * sizeof(uint32_t);
        range.skins.offset = pip__geo.skins.place(range.skins.bytes);
        range.joints.offset = pip__geo.joints.place(range.joints.bytes);
        for (auto& cluster : clusters) cluster.first_joint += (uint32_t)(range.joints.offset / sizeof(uint32_t));
        range.skin_offset = (uint32_t)(range.skins.offset / sizeof(pip__vertex_skin)) - base_vertex;     // may wrap below zero, and back when added
        pip__gpu_write(pip__geo.skins.buffer, range.skins.offset, skins, range.skins.bytes);
        pip__gpu_write(pip__geo.joints.buffer, range.joints.offset, joints.data(), range.joints.bytes);
    }
    for (uint32_t& index : indices) index += base_vertex;
    for (auto& cluster : clusters) cluster.first_index += base_index;

    pip__gpu_write(pip__geo.vertices.buffer, range.vertices.offset, desc.vertices, range.vertices.bytes);
    pip__gpu_write(pip__geo.indices.buffer, range.indices.offset, indices.data(), range.indices.bytes);
    pip__gpu_write(pip__geo.clusters.buffer, range.clusters.offset, clusters.data(), range.clusters.bytes);
    uint32_t handle = pip__geo.mesh_slots.take(), number = pip__slots::index(handle);
    if (number == pip__geo.meshes.size()) pip__geo.meshes.emplace_back();
    pip__geo.meshes[number] = range;
    return { handle };
}

static bool pip__is_mesh(pip_mesh mesh) { return pip__slots::index(mesh.id) && pip__geo.mesh_slots.holds(mesh.id); }

void pip_free_mesh(pip_mesh mesh) {
    if (!pip__is_mesh(mesh)) { pip__error("pip_free_mesh: that mesh was freed already, or never made"); return; }
    pip__geo.mesh_slots.end(mesh.id);
    pip__gpu_when_done([mesh] {
        pip__mesh_range& range = pip__geo.meshes[pip__slots::index(mesh.id)];
        pip__geo.vertices.free(range.vertices);
        pip__geo.indices.free(range.indices);
        pip__geo.clusters.free(range.clusters);
        pip__geo.skins.free(range.skins);
        pip__geo.joints.free(range.joints);
        pip__geo.mesh_slots.reuse(mesh.id);
    });
}

pip_mesh pip_make_mesh(const pip_mesh_desc& desc) { return pip__make_mesh(desc, nullptr); }

static vec4 pip__linear(pip_color c) {
    auto channel = [](uint8_t v) { float x = v / 255.0f; return x <= 0.04045f ? x / 12.92f : powf((x + 0.055f) / 1.055f, 2.4f); };
    return { channel(c.r), channel(c.g), channel(c.b), c.a / 255.0f };
}

static pip__gpu_material pip__pack_material(const pip_material_desc& desc) {
    auto known = [](pip_texture t) { return pip__texture_index("a material", t); };
    vec4 color = pip__linear(desc.color);
    return { .color = { color.x, color.y, color.z }, .specular = desc.specular, .emissive = desc.emissive, .metallic = desc.metallic, .roughness = desc.roughness,
             .texture_id = known(desc.texture), .uv_scale = desc.uv_scale, .normal_map = known(desc.normal_map),
             .normal_strength = desc.normal_strength, .translucency = desc.translucency, 
             .flags = (desc.two_sided || desc.alpha_cutoff > 0 ? 1u : 0u) | (desc.alpha_cutoff > 0 ? PIP__CUTOUT : 0u) | (desc.casts_shadow ? 0u : 2u) | (desc.mirror ? PIP__MIRROR : 0u) |
                      (desc.in_reflections ? 0u : 8u) |
                      (desc.see_through || (desc.color.a < 255 && desc.alpha_cutoff <= 0) ? PIP__SEE_THROUGH : 0u),
             .surface_map = known(desc.surface_map), .emissive_map = known(desc.emissive_map), .occlusion = desc.occlusion,
             .alpha_cutoff = desc.alpha_cutoff / fmaxf(color.w, 1e-3f), .opacity = color.w };
}

pip_material pip_make_material(const pip_material_desc& desc) {
    if (!pip__need_init("pip_make_material")) return {};
    uint32_t handle = pip__geo.material_slots.take(), number = pip__slots::index(handle);
    if (number == pip__geo.materials.size()) pip__geo.materials.emplace_back();
    pip__geo.materials[number] = pip__pack_material(desc);
    return { handle };
}

void pip_set_material(pip_material material, const pip_material_desc& desc) {
    if (!material.id || !pip__geo.material_slots.holds(material.id)) { pip__error("pip_set_material: that material was freed, or never made"); return; }
    pip__geo.materials[pip__slots::index(material.id)] = pip__pack_material(desc);
}

void pip_free_material(pip_material material) {
    if (!material.id || !pip__geo.material_slots.holds(material.id)) { pip__error("pip_free_material: that material was freed already, or never made"); return; }
    pip__geo.material_slots.end(material.id);
    pip__gpu_when_done([material] { pip__geo.material_slots.reuse(material.id); });     // something queued this frame may still wear it
}

// Declared in texture.hpp, but materials have to let go of it.
void pip_free_texture(pip_texture texture) {
    if (!texture.id || !pip__texture_slots.holds(texture.id)) { pip__error("pip_free_texture: that texture was freed already, or never made"); return; }
    uint32_t index = pip__slots::index(texture.id);
    for (pip__gpu_material& m : pip__geo.materials)
        for (uint32_t* used : { &m.texture_id, &m.normal_map, &m.surface_map, &m.emissive_map }) if (*used == index) *used = 0;
    pip__texture_slots.end(texture.id);
    pip__gpu_free_texture(index);
}

pip_mesh pip_gen_cube(vec3 size) {
    std::vector<pip_vertex> vertices;
    std::vector<uint32_t> indices;
    for (int face = 0; face < 6; face++) {
        int axis = face % 3;
        float side = face < 3 ? 1.0f : -1.0f;
        uint32_t base = (uint32_t)vertices.size();
        for (vec2 q : { vec2{ -1, -1 }, vec2{ 1, -1 }, vec2{ 1, 1 }, vec2{ -1, 1 } }) {
            float p[3], n[3] = {};
            n[axis] = p[axis] = side;
            p[(axis + 1) % 3] = q.x * side;     // mirrored on negative faces, so the winding stays outward
            p[(axis + 2) % 3] = q.y;
            vertices.push_back({ { p[0] * size.x / 2, p[1] * size.y / 2, p[2] * size.z / 2 }, { n[0], n[1], n[2] },
                                 { q.x * 0.5f + 0.5f, 0.5f - q.y * 0.5f } });
        }
        for (uint32_t i : { 0, 1, 2, 0, 2, 3 }) indices.push_back(base + i);
    }
    return pip_make_mesh({ vertices.data(), (uint32_t)vertices.size(), indices.data(), (uint32_t)indices.size() });
}

pip_mesh pip_gen_sphere(float radius, int rings, int segments) {
    if (rings < 2 || segments < 3) { pip__error("pip_gen_sphere needs at least 2 rings and 3 segments"); return {}; }
    std::vector<pip_vertex> vertices;
    std::vector<uint32_t> indices;
    for (int r = 0; r <= rings; r++)
        for (int s = 0; s <= segments; s++) {
            float v = (float)r / rings, u = (float)s / segments;
            float down = v * PIP_PI, around = u * 2 * PIP_PI;
            vec3 n = { sinf(down) * cosf(around), cosf(down), -sinf(down) * sinf(around) };
            vertices.push_back({ v3scale(n, radius), n, { u, v } });
        }
    for (int r = 0; r < rings; r++)
        for (int s = 0; s < segments; s++) {
            uint32_t a = r * (segments + 1) + s, b = a + segments + 1;
            if (r > 0)         for (uint32_t i : { a, b, a + 1 })         indices.push_back(i);     // the poles need
            if (r < rings - 1) for (uint32_t i : { a + 1, b, b + 1 })     indices.push_back(i);     // one triangle, not two
        }
    return pip_make_mesh({ vertices.data(), (uint32_t)vertices.size(), indices.data(), (uint32_t)indices.size() });
}

pip_mesh pip_gen_plane(float width, float depth) {
    float x = width / 2, z = depth / 2;
    pip_vertex vertices[] = { { { -x, 0, z }, { 0, 1, 0 }, { 0, 1 } }, { { x, 0, z }, { 0, 1, 0 }, { 1, 1 } },
                              { { x, 0, -z }, { 0, 1, 0 }, { 1, 0 } }, { { -x, 0, -z }, { 0, 1, 0 }, { 0, 0 } } };
    uint32_t indices[] = { 0, 1, 2, 0, 2, 3 };
    return pip_make_mesh({ vertices, 4, indices, 6 });
}

#endif // PIP_MESH_IMPL
