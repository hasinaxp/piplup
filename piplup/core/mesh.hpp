// piplup - meshes, the clusters they are cut into, and materials.
#ifndef PIP_MESH_HPP
#define PIP_MESH_HPP
#include "texture.hpp"
#include "shader.hpp"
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
    bool              changing = false;     // for one that is updated often: quick to make, but without levels of detail.
                                            // It may also be empty, like a block of ground that is all dug away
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
    pip_shader shader = {};                 // a look of your own: see shader.hpp. The next four are for it
    float     reach = 0;                    // metres; needed when it has a vertex function: how far that moves things at most
    vec4      params[2] = {};               // eight numbers that mean what you like
    pip_texture extra_map = {};
};

pip_mesh     pip_make_mesh(const pip_mesh_desc& desc);              // returns {} and reports why on bad input
// A mesh can get a new shape at any time; what was drawn with it earlier in the frame keeps the old one. For digging,
// voxels, or a fine version with levels of detail once a .changing one has come to rest.
void         pip_update_mesh(pip_mesh mesh, const pip_mesh_desc& desc);
// For cloth, water, jelly: only the vertices are new, in the same number, and the triangles stay. Cheaper; the mesh has to
// be made with .changing.
// Both work on the CPU, at once: updating takes about 0.35 ms per 1000 triangles, moving 0.15 ms per 1000 vertices. So cut
// ground that is dug into pieces of a few thousand triangles, and update only those that changed.
void         pip_move_vertices(pip_mesh mesh, const pip_vertex* vertices, uint32_t vertex_count);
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
                           uint32_t surface_map, emissive_map; float occlusion, alpha_cutoff; float opacity, reach; uint32_t extra_map, pad[1]; vec4 params[2]; };

#define PIP__MIRROR 4u          // in pip__gpu_material.flags
#define PIP__CUTOUT 16u
#define PIP__SEE_THROUGH 32u
#define PIP__SHADER_SHIFT 8     // the number of its shader; only the CPU looks at it

struct pip__mesh_range { uint32_t first_cluster, cluster_count, skin_offset; vec3 low, high; pip__span vertices, indices, clusters, skins, joints, ray_indices; pip__ray_shape rays; };

// All about a mesh that can be worked out without the GPU. Numbers in it count from the start of the mesh.
struct pip__baked_mesh {
    std::vector<uint32_t> indices, joints;
    std::vector<pip__gpu_cluster> clusters;
    std::vector<pip_vertex> extra;          // vertices that only coarser levels use, after those of the mesh
    vec3 low, high;
    bool refused = false;
};

static struct {
    pip__pool vertices, indices, clusters;      // shared by all meshes
    pip__pool skins;                            // a pip__vertex_skin for each vertex of the meshes that have bones
    pip__pool joints;                           // for each cluster of those, the bones that move it
    pip__pool ray_indices;                      // the triangles that rays hit, when the GPU has rays
    pip__slots mesh_slots = { .uses = { 0 } }, material_slots;      // no mesh has number 0
    std::vector<pip__mesh_range> meshes = { {} };       // by number
    struct changing_mesh { uint32_t vertex_count; pip__baked_mesh mesh; };
    std::unordered_map<uint32_t, changing_mesh> changing;       // a copy of these stays here, by number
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
    if (count > 3000) other = std::thread([&] { pip__sort_by_place(items, middle, size, share, center); });
    else pip__sort_by_place(items, middle, size, share, center);
    pip__sort_by_place(items + middle, count - middle, size, share, center);
    if (other.joinable()) other.join();
}

// Does the same many times faster, but the runs are less compact: orders items along a curve through space that mostly
// stays near where it was (Morton's), by sorting on the mixed bits of x, y and z.
static void pip__sort_along_curve(std::vector<uint32_t>& items, const std::vector<vec3>& centers) {
    if (items.empty()) return;
    vec3 low = centers[0], high = low;
    for (vec3 p : centers) {
        low  = { fminf(low.x, p.x),  fminf(low.y, p.y),  fminf(low.z, p.z) };
        high = { fmaxf(high.x, p.x), fmaxf(high.y, p.y), fmaxf(high.z, p.z) };
    }
    float scale = 1023 / fmaxf(fmaxf(high.x - low.x, high.y - low.y), fmaxf(high.z - low.z, 1e-20f));
    auto spread = [](float value) {         // two empty bits after each of the ten
        uint32_t v = (uint32_t)value;
        v = (v | v << 16) & 0x030000FF;
        v = (v | v << 8)  & 0x0300F00F;
        v = (v | v << 4)  & 0x030C30C3;
        return (v | v << 2) & 0x09249249;
    };
    struct keyed { uint32_t key, item; };
    std::vector<keyed> from(items.size()), to(items.size());
    for (size_t i = 0; i < items.size(); i++) {
        vec3 p = v3scale(v3sub(centers[items[i]], low), scale);
        from[i] = { spread(p.x) | spread(p.y) << 1 | spread(p.z) << 2, items[i] };
    }
    for (int shift = 0; shift < 30; shift += 10) {      // radix sort
        uint32_t starts[1025] = {};
        for (auto& k : from) starts[(k.key >> shift & 1023) + 1]++;
        for (int i = 0; i < 1024; i++) starts[i + 1] += starts[i];
        for (auto& k : from) to[starts[k.key >> shift & 1023]++] = k;
        std::swap(from, to);
    }
    for (size_t i = 0; i < items.size(); i++) items[i] = from[i].item;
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

// Works out the bounds of all clusters from `first` on, from their triangles.
static void pip__bound_clusters(const pip_vertex* vertices, const std::vector<uint32_t>& indices, std::vector<pip__gpu_cluster>& clusters, size_t first) {
    const size_t RUN = 64;              // at a time: fewer are not worth a thread
    pip__on_all_cores((clusters.size() - first + RUN - 1) / RUN, [&](size_t run) {
        for (size_t i = first + run * RUN; i < std::min(first + run * RUN + RUN, clusters.size()); i++)
            clusters[i] = pip__make_cluster(vertices, indices, clusters[i].first_index, clusters[i].triangle_count);
    });
}

// Cuts triangles into compact clusters of 128, and adds them to both lists. first_index is relative to `indices`.
static void pip__add_clusters(const pip_vertex* vertices, const uint32_t* triangles, size_t triangle_count, std::vector<uint32_t>& indices, std::vector<pip__gpu_cluster>& clusters, bool quick = false) {
    std::vector<uint32_t> order(triangle_count);
    std::vector<vec3> centers(triangle_count);
    for (uint32_t t = 0; t < triangle_count; t++) {
        order[t] = t;
        centers[t] = v3scale(v3add(v3add(vertices[triangles[t * 3]].position, vertices[triangles[t * 3 + 1]].position), vertices[triangles[t * 3 + 2]].position), 1 / 3.0f);
    }
    if (quick) pip__sort_along_curve(order, centers);
    else pip__sort_by_place(order.data(), order.size(), PIP__CLUSTER_TRIANGLES, 0.5f, [&](uint32_t t) { return centers[t]; });
    uint32_t start = (uint32_t)indices.size(), first_cluster = (uint32_t)clusters.size();
    for (uint32_t t : order) indices.insert(indices.end(), triangles + t * 3, triangles + t * 3 + 3);
    for (uint32_t first = 0; first < triangle_count; first += PIP__CLUSTER_TRIANGLES)
        clusters.push_back({ .first_index = start + first * 3, .triangle_count = std::min<uint32_t>(PIP__CLUSTER_TRIANGLES, (uint32_t)triangle_count - first) });
    pip__bound_clusters(vertices, indices, clusters, first_cluster);
}

// The mesh at full detail.
static std::vector<pip__gpu_cluster> pip__build_clusters(const pip_mesh_desc& mesh, std::vector<uint32_t>& indices) {
    std::vector<pip__gpu_cluster> clusters;
    indices.clear();
    pip__add_clusters(mesh.vertices, mesh.indices, mesh.index_count / 3, indices, clusters, mesh.changing);
    return clusters;
}

// What a group of clusters becomes one level up. Vertices it adds are numbered from the end of those there are now.
struct pip__simpler {
    std::vector<uint32_t> indices;
    std::vector<pip__gpu_cluster> clusters;     // none: it did not work
    std::vector<pip_vertex> vertices;
    std::vector<uint32_t> points;               // for each of those: the point it was copied from
    float added = 0;                            // metres of error, on top of what the group had
};

// Loose leaves and grass cannot get simpler one by one: collapsing edges makes them go thin. So half of them go, and the
// others grow until they cover as much together as all did. Cook et al., "Stochastic Simplification of Aggregate Detail"
// (2007). Long pieces only get wider, so grass keeps its height until that
// is about two pixels.
// Pieces with a point in `fixed` stay as they are; those too big to be a leaf are simplified the usual way, as far as the
// error of the leaves allows.
static pip__simpler pip__thin_out(const std::vector<pip_vertex>& vertices, const std::vector<uint32_t>& point_of, const std::vector<bool>& fixed, const std::vector<uint32_t>& triangles) {
    const size_t BIGGEST = 32;                  // triangles in a leaf
    // which triangles hang together: follow each point to the first of its piece
    std::vector<uint32_t> points;
    for (uint32_t v : triangles) points.push_back(point_of[v]);
    std::sort(points.begin(), points.end());
    points.erase(std::unique(points.begin(), points.end()), points.end());
    auto local = [&](uint32_t v) { return (uint32_t)(std::lower_bound(points.begin(), points.end(), point_of[v]) - points.begin()); };
    std::vector<uint32_t> first(points.size());
    for (uint32_t i = 0; i < first.size(); i++) first[i] = i;
    auto root = [&](uint32_t i) { while (first[i] != i) i = first[i] = first[first[i]]; return i; };
    for (size_t t = 0; t < triangles.size(); t += 3)
        for (int k = 1; k < 3; k++) first[root(local(triangles[t + k]))] = root(local(triangles[t]));

    struct piece { std::vector<uint32_t> corners; vec3 center, normal; float area; bool loose; };
    std::vector<piece> pieces;
    std::vector<uint32_t> number(points.size(), UINT32_MAX);
    for (size_t t = 0; t < triangles.size(); t += 3) {
        uint32_t& n = number[root(local(triangles[t]))];
        if (n == UINT32_MAX) { n = (uint32_t)pieces.size(); pieces.push_back({ .loose = true }); }
        piece& p = pieces[n];
        vec3 a = vertices[triangles[t]].position, b = vertices[triangles[t + 1]].position, c = vertices[triangles[t + 2]].position;
        vec3 normal = v3scale(v3cross(v3sub(b, a), v3sub(c, a)), 0.5f);
        float area = v3len(normal);
        p.area += area;
        p.normal = v3add(p.normal, normal);
        p.center = v3add(p.center, v3scale(v3add(v3add(a, b), c), area / 3));
        for (int k = 0; k < 3; k++) { p.corners.push_back(triangles[t + k]); if (fixed[point_of[triangles[t + k]]]) p.loose = false; }
    }

    std::vector<uint32_t> loose, big, left;
    float all_area = 0, kept_area = 0;
    size_t loose_corners = 0;
    for (uint32_t i = 0; i < pieces.size(); i++) {
        piece& p = pieces[i];
        if (p.area > 0) p.center = v3scale(p.center, 1 / p.area);
        p.loose = p.loose && p.area > 0 && p.corners.size() <= BIGGEST * 3;
        if (p.loose) { loose.push_back(i); all_area += p.area; loose_corners += p.corners.size(); }
        else {
            std::vector<uint32_t>& to = p.corners.size() > BIGGEST * 3 ? big : left;
            to.insert(to.end(), p.corners.begin(), p.corners.end());
        }
    }
    if (loose_corners * 2 < triangles.size()) return {};
    // Neighbours follow each other, and of every two one goes: so no place goes bare. Never the much larger one: a stem
    // cannot stand in for a petal.
    pip__sort_by_place(loose.data(), loose.size(), 2, 0.5f, [&](uint32_t i) { return pieces[i].center; });
    std::vector<uint32_t> kept;
    for (size_t i = 0; i < loose.size(); i += 2) {
        uint32_t one = loose[i];
        if (i + 1 < loose.size()) {
            uint32_t other = loose[i + 1];
            float ratio = pieces[other].area / pieces[one].area;
            if (ratio > 1.5f || (ratio > 1 / 1.5f && (one * 2654435761u >> 31))) one = other;
        }
        kept.push_back(one);
        kept_area += pieces[one].area;
    }
    const float grow = all_area / kept_area;

    pip__simpler result;
    for (uint32_t i : kept) {
        const piece& p = pieces[i];
        // The long axis: turn any direction by how the corners are spread, a few times.
        vec3 axis = { 0.48f, 0.62f, 0.62f };
        for (int turn = 0; turn < 8; turn++) {
            vec3 next = {};
            for (uint32_t v : p.corners) { vec3 d = v3sub(vertices[v].position, p.center); next = v3add(next, v3scale(d, v3dot(d, axis))); }
            if (v3len(next) > 0) axis = v3norm(next);
        }
        float low = 0, high = 0;
        for (uint32_t v : p.corners) { float along = v3dot(v3sub(vertices[v].position, p.center), axis); low = fminf(low, along); high = fmaxf(high, along); }
        vec3 across = v3cross(p.normal, axis);
        bool flat = v3len(across) > p.area * 0.5f;          // else it is closed, like a berry
        if (flat) across = v3norm(across);
        float length = high - low, width = length;
        if (flat) {
            low = high = 0;
            for (uint32_t v : p.corners) { float at = v3dot(v3sub(vertices[v].position, p.center), across); low = fminf(low, at); high = fmaxf(high, at); }
            width = high - low;
        }
        bool blade = length > width * 1.5f;
        // Not how far things move, but how wide they may look afterwards for one pixel of error: blades of grass one pixel,
        // but leaves, which hide each other in a crown, about six.
        float slim = fminf(fmaxf((length / fmaxf(width, 1e-9f) - 2) / 6, 0), 1);
        result.added = fmaxf(result.added, width * (blade ? grow : sqrtf(grow)) * (0.15f + 0.85f * slim));

        std::vector<std::pair<uint32_t, uint32_t>> copies;         // a vertex, and what it became
        for (uint32_t v : p.corners) {
            auto found = std::find_if(copies.begin(), copies.end(), [&](auto& c) { return c.first == v; });
            if (found == copies.end()) {
                pip_vertex moved = vertices[v];
                vec3 d = v3sub(moved.position, p.center);
                moved.position = v3add(p.center, blade ? v3add(d, v3scale(across, v3dot(d, across) * (grow - 1))) : v3scale(d, sqrtf(grow)));
                copies.push_back({ v, (uint32_t)(vertices.size() + result.vertices.size()) });
                found = copies.end() - 1;
                result.vertices.push_back(moved);
                result.points.push_back(point_of[v]);
            }
            left.push_back(found->second);
        }
    }
    if (!big.empty()) {
        result.added += pip__simplify(vertices.data(), point_of, fixed, big, big.size() / 6, result.added);
        left.insert(left.end(), big.begin(), big.end());
    }
    if (left.size() > triangles.size() * 0.8f) return {};

    // Clusters are cut from a list of vertices of their own, as the new ones are not in the big one yet.
    std::vector<uint32_t> used = left;
    std::sort(used.begin(), used.end());
    used.erase(std::unique(used.begin(), used.end()), used.end());
    std::vector<pip_vertex> own;
    for (uint32_t v : used) own.push_back(v < vertices.size() ? vertices[v] : result.vertices[v - vertices.size()]);
    for (uint32_t& v : left) v = (uint32_t)(std::lower_bound(used.begin(), used.end(), v) - used.begin());
    pip__add_clusters(own.data(), left.data(), left.size() / 3, result.indices, result.clusters);
    for (uint32_t& v : result.indices) v = used[v];
    return result;
}

// Levels of detail, the way Nanite makes them. Neighbouring clusters form a group; the group is simplified to half its
// triangles, with its outline locked, and cut into new clusters. These are grouped again, and so on up.
//
// A group and what replaces it share an outline, so either fits next to anything else. Which one is drawn depends on one
// number, how large the error of the simplified one is on screen, and both sides carry the same error and sphere to
// work it out from. So each cluster can decide alone (see cull.comp), and still exactly one of the two is drawn.
// Leaves and grass are thinned out instead, which takes vertices of its own: those go to `extra`, numbered after the others.
static void pip__add_lods(const pip_vertex* mesh_vertices, uint32_t mesh_vertex_count, std::vector<uint32_t>& indices, std::vector<pip__gpu_cluster>& clusters, std::vector<pip_vertex>* extra) {
    std::vector<pip_vertex> vertices(mesh_vertices, mesh_vertices + mesh_vertex_count);
    const uint32_t GROUP = 16, MIXED = UINT32_MAX - 1;
    std::vector<uint32_t> point_of = pip__find_points(mesh_vertices, mesh_vertex_count), pool(clusters.size());
    for (uint32_t i = 0; i < pool.size(); i++) pool[i] = i;
    uint32_t point_count = mesh_vertex_count;       // at most: more are only added
    // What failed twice stays as it is, outline and all.
    std::vector<bool> locked(point_count), failed(clusters.size());
    for (int level = 0; !pool.empty(); level++) {
        // The cuts move from level to level, or the same outlines would stay locked all the way up.
        pip__sort_by_place(pool.data(), pool.size(), GROUP, level % 2 ? 0.38f : 0.62f, [&](uint32_t c) { vec4 s = clusters[c].sphere; return v3(s.x, s.y, s.z); });
        std::vector<uint32_t> owner(point_count, UINT32_MAX);
        for (uint32_t i = 0; i < pool.size(); i++)
            for (uint32_t k = 0; k < clusters[pool[i]].triangle_count * 3; k++) {
                uint32_t& o = owner[point_of[indices[clusters[pool[i]].first_index + k]]];
                o = o == UINT32_MAX || o == i / GROUP ? i / GROUP : MIXED;
            }
        std::vector<bool> fixed = locked;
        for (uint32_t p = 0; p < point_count; p++) if (owner[p] == MIXED) fixed[p] = true;

        // This takes nearly all the time, and no group needs another.
        std::vector<pip__simpler> groups((pool.size() + GROUP - 1) / GROUP);
        pip__on_all_cores(groups.size(), [&](size_t g) {
            pip__simpler& s = groups[g];
            std::vector<uint32_t> triangles;
            for (size_t i = g * GROUP; i < std::min<size_t>((g + 1) * GROUP, pool.size()); i++) {
                const pip__gpu_cluster& c = clusters[pool[i]];
                triangles.insert(triangles.end(), indices.begin() + c.first_index, indices.begin() + c.first_index + c.triangle_count * 3);
            }
            size_t before = triangles.size() / 3;
            if (before <= 32) return;
            vec3 low = vertices[triangles[0]].position, high = low;
            for (uint32_t v : triangles) {
                vec3 p = vertices[v].position;
                low  = { fminf(low.x, p.x),  fminf(low.y, p.y),  fminf(low.z, p.z) };
                high = { fmaxf(high.x, p.x), fmaxf(high.y, p.y), fmaxf(high.z, p.z) };
            }
            pip__simpler thinner;
            if (extra) thinner = pip__thin_out(vertices, point_of, fixed, triangles);
            s.added = pip__simplify(vertices.data(), point_of, fixed, triangles, before / 2, v3len(v3sub(high, low)) * 0.15f);
            size_t after = triangles.size() / 3;
            bool worked = after && after <= before * 0.8f;
            if (!thinner.clusters.empty() && (!worked || thinner.added < s.added)) s = std::move(thinner);
            else if (worked) pip__add_clusters(vertices.data(), triangles.data(), after, s.indices, s.clusters);
        });

        std::vector<uint32_t> next;
        bool progress = false;
        const uint32_t there = (uint32_t)vertices.size();
        for (size_t first = 0; first < pool.size(); first += GROUP) {
            size_t last = std::min<size_t>(first + GROUP, pool.size());
            pip__simpler& s = groups[first / GROUP];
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
            for (uint32_t& v : s.indices) if (v >= there) v += (uint32_t)vertices.size() - there;
            vertices.insert(vertices.end(), s.vertices.begin(), s.vertices.end());
            // Each copy of a piece is one of its own, so its points are new ones too.
            std::vector<std::pair<uint32_t, uint32_t>> renamed;
            for (uint32_t old : s.points) renamed.push_back({ old, 0 });
            std::sort(renamed.begin(), renamed.end());
            renamed.erase(std::unique(renamed.begin(), renamed.end()), renamed.end());
            for (auto& r : renamed) r.second = point_count++;
            for (uint32_t old : s.points) point_of.push_back(std::lower_bound(renamed.begin(), renamed.end(), std::pair{ old, 0u })->second);
            locked.resize(point_count);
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
    if (extra) extra->assign(vertices.begin() + mesh_vertex_count, vertices.end());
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

// Runs on any thread. `skins` is null, or one per vertex.
static pip__baked_mesh pip__bake_mesh(const pip_mesh_desc& desc, const pip__vertex_skin* skins) {
    pip__baked_mesh mesh;
    if (desc.changing && !desc.index_count) return mesh;
    mesh.refused = true;                                // until it is known to be good
    if (!desc.vertices || !desc.indices || !desc.vertex_count || !desc.index_count || desc.index_count % 3) {
        pip__error("pip_make_mesh needs vertices, and indices in groups of three (got %u vertices, %u indices)", desc.vertex_count, desc.index_count);
        return mesh;
    }
    for (uint32_t i = 0; i < desc.index_count; i++)
        if (desc.indices[i] >= desc.vertex_count) {
            pip__error("pip_make_mesh: indices[%u] is %u, but there are only %u vertices", i, desc.indices[i], desc.vertex_count);
            return mesh;
        }
    vec3 low = desc.vertices[desc.indices[0]].position, high = low;
    for (uint32_t i = 0; i < desc.index_count; i++) {
        vec3 p = desc.vertices[desc.indices[i]].position;
        low  = { fminf(low.x, p.x),  fminf(low.y, p.y),  fminf(low.z, p.z) };
        high = { fmaxf(high.x, p.x), fmaxf(high.y, p.y), fmaxf(high.z, p.z) };
    }
    mesh.refused = false;
    mesh.low = low;
    mesh.high = high;

    if (desc.changing) {
        mesh.clusters = pip__build_clusters(desc, mesh.indices);
        return mesh;
    }

    const bool keep = desc.index_count >= 5000 * 3;     // smaller ones are made as fast as a file is read
    uint64_t key = 0;
    if (keep && !pip__cache.folder.empty()) {
        key = pip__hash(desc.vertices, desc.vertex_count * sizeof(pip_vertex), sizeof(pip__gpu_cluster));
        key = pip__hash(desc.indices, desc.index_count * sizeof(uint32_t), key);
        if (skins) key = pip__hash(skins, desc.vertex_count * sizeof(pip__vertex_skin), key);
        pip__blob blob;
        if (pip__load_cached(key, blob) && blob.get(mesh.indices) && blob.get(mesh.joints) && blob.get(mesh.clusters) && blob.get(mesh.extra)) return mesh;
    }
    mesh.clusters = pip__build_clusters(desc, mesh.indices);
    // shortcut: with bones, hair and feathers stay whole; the new vertices would need weights too
    pip__add_lods(desc.vertices, desc.vertex_count, mesh.indices, mesh.clusters, skins ? nullptr : &mesh.extra);
    if (skins) {
        // Bones carry the clusters about, so all of them decide by the same sphere, around the whole mesh in most poses.
        vec3 center = v3scale(v3add(low, high), 0.5f);
        vec4 sphere = { center.x, center.y, center.z, v3len(v3sub(high, center)) * 1.5f };
        for (auto& cluster : mesh.clusters) cluster.lod_sphere = cluster.coarser_sphere = sphere;
        mesh.joints = pip__find_joints(mesh.clusters, mesh.indices, skins);
    }
    if (keep) {
        pip__blob blob;
        blob.put(mesh.indices);
        blob.put(mesh.joints);
        blob.put(mesh.clusters);
        blob.put(mesh.extra);
        pip__save_cached(key, blob);
    }
    return mesh;
}

// Hands it to the GPU. Changes the numbers in `mesh` to count from the start of the pools.
static pip__mesh_range pip__place_mesh(const pip_mesh_desc& desc, const pip__vertex_skin* skins, pip__baked_mesh& mesh) {
    std::vector<uint32_t>& indices = mesh.indices;
    std::vector<pip__gpu_cluster>& clusters = mesh.clusters;
    if (clusters.empty()) return {};        // an empty one
    pip__mesh_range range{ .cluster_count = (uint32_t)clusters.size() };
    range.low = mesh.low;
    range.high = mesh.high;
    const uint64_t given = desc.vertex_count * sizeof(pip_vertex);
    range.vertices.bytes = given + mesh.extra.size() * sizeof(pip_vertex);
    range.indices.bytes = indices.size() * sizeof(uint32_t);
    range.clusters.bytes = clusters.size() * sizeof(pip__gpu_cluster);
    for (auto [pool, span] : { std::pair{ &pip__geo.vertices, &range.vertices }, { &pip__geo.indices, &range.indices }, { &pip__geo.clusters, &range.clusters } })
        span->offset = pool->place(span->bytes);
    uint32_t base_vertex = (uint32_t)(range.vertices.offset / sizeof(pip_vertex)), base_index = (uint32_t)(range.indices.offset / sizeof(uint32_t));
    range.first_cluster = (uint32_t)(range.clusters.offset / sizeof(pip__gpu_cluster));
    if (skins) {
        const std::vector<uint32_t>& joints = mesh.joints;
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
    if (pip__gpu_has_rays() && !skins) {
        // Rays do not need every detail: take the clusters that together make the mesh right up to this error, in metres.
        std::vector<uint32_t> hit;
        const float error = fminf(v3len(v3sub(mesh.high, mesh.low)) * 0.002f, 0.05f);
        for (auto& c : clusters) if (c.lod_error <= error && c.coarser_error > error) hit.insert(hit.end(), indices.begin() + c.first_index, indices.begin() + c.first_index + c.triangle_count * 3);
        range.ray_indices.bytes = hit.size() * sizeof(uint32_t);
        range.ray_indices.offset = pip__geo.ray_indices.place(range.ray_indices.bytes);
        pip__gpu_write(pip__geo.ray_indices.buffer, range.ray_indices.offset, hit.data(), range.ray_indices.bytes);
    }
    for (auto& cluster : clusters) cluster.first_index += base_index;

    pip__gpu_write(pip__geo.vertices.buffer, range.vertices.offset, desc.vertices, given);
    pip__gpu_write(pip__geo.vertices.buffer, range.vertices.offset + given, mesh.extra.data(), mesh.extra.size() * sizeof(pip_vertex));
    pip__gpu_write(pip__geo.indices.buffer, range.indices.offset, indices.data(), range.indices.bytes);
    pip__gpu_write(pip__geo.clusters.buffer, range.clusters.offset, clusters.data(), range.clusters.bytes);
    return range;
}

static pip_mesh pip__upload_mesh(const pip_mesh_desc& desc, const pip__vertex_skin* skins, pip__baked_mesh& mesh) {
    if (mesh.refused) return {};
    uint32_t handle = pip__geo.mesh_slots.take(), number = pip__slots::index(handle);
    if (number == pip__geo.meshes.size()) pip__geo.meshes.emplace_back();
    if (desc.changing) pip__geo.changing[number] = { desc.vertex_count, mesh };
    pip__geo.meshes[number] = pip__place_mesh(desc, skins, mesh);
    return { handle };
}

static bool pip__is_mesh(pip_mesh mesh) { return pip__slots::index(mesh.id) && pip__geo.mesh_slots.holds(mesh.id); }

static void pip__free_range(const pip__mesh_range& range) {
    pip__geo.vertices.free(range.vertices);
    pip__geo.indices.free(range.indices);
    pip__geo.clusters.free(range.clusters);
    pip__geo.skins.free(range.skins);
    pip__geo.joints.free(range.joints);
    pip__geo.ray_indices.free(range.ray_indices);
    pip__gpu_free_ray_shape(range.rays);
}

void pip_free_mesh(pip_mesh mesh) {
    if (!pip__is_mesh(mesh)) { pip__error("pip_free_mesh: that mesh was freed already, or never made"); return; }
    pip__geo.mesh_slots.end(mesh.id);
    pip__geo.changing.erase(pip__slots::index(mesh.id));
    pip__gpu_when_done([mesh] {
        pip__free_range(pip__geo.meshes[pip__slots::index(mesh.id)]);
        pip__geo.mesh_slots.reuse(mesh.id);
    });
}

// The new shape goes to a new place, since the GPU may still be drawing the old one; that is freed when it is done.
static void pip__replace_mesh(uint32_t number, const pip_mesh_desc& desc, pip__baked_mesh& mesh) {
    pip__gpu_when_done([old = pip__geo.meshes[number]] { pip__free_range(old); });
    pip__geo.meshes[number] = pip__place_mesh(desc, nullptr, mesh);
}

void pip_update_mesh(pip_mesh mesh, const pip_mesh_desc& desc) {
    if (!pip__is_mesh(mesh)) { pip__error("pip_update_mesh: that mesh was freed, or never made"); return; }
    pip__baked_mesh baked = pip__bake_mesh(desc, nullptr);
    if (baked.refused) return;
    uint32_t number = pip__slots::index(mesh.id);
    if (desc.changing) pip__geo.changing[number] = { desc.vertex_count, baked };
    else pip__geo.changing.erase(number);
    pip__replace_mesh(number, desc, baked);
}

void pip_move_vertices(pip_mesh mesh, const pip_vertex* vertices, uint32_t vertex_count) {
    if (!pip__is_mesh(mesh)) { pip__error("pip_move_vertices: that mesh was freed, or never made"); return; }
    uint32_t number = pip__slots::index(mesh.id);
    auto found = pip__geo.changing.find(number);
    if (found == pip__geo.changing.end()) { pip__error("pip_move_vertices: make the mesh with .changing = true"); return; }
    if (!vertices || vertex_count != found->second.vertex_count) {
        pip__error("pip_move_vertices needs as many vertices as the mesh has (got %u, it has %u): pip_update_mesh takes any number", vertex_count, found->second.vertex_count);
        return;
    }
    pip__baked_mesh baked = found->second.mesh;
    std::vector<pip__gpu_cluster>& clusters = baked.clusters;
    if (clusters.empty()) return;
    pip__bound_clusters(vertices, baked.indices, clusters, 0);
    baked.low = { 1e30f, 1e30f, 1e30f };
    baked.high = { -1e30f, -1e30f, -1e30f };
    for (auto& c : clusters) {          // a little more than the vertices need
        baked.low  = { fminf(baked.low.x, c.sphere.x - c.sphere.w),  fminf(baked.low.y, c.sphere.y - c.sphere.w),  fminf(baked.low.z, c.sphere.z - c.sphere.w) };
        baked.high = { fmaxf(baked.high.x, c.sphere.x + c.sphere.w), fmaxf(baked.high.y, c.sphere.y + c.sphere.w), fmaxf(baked.high.z, c.sphere.z + c.sphere.w) };
    }
    pip__replace_mesh(number, { .vertices = vertices, .vertex_count = vertex_count }, baked);
}

pip_mesh pip_make_mesh(const pip_mesh_desc& desc) {
    if (!pip__need_init("pip_make_mesh")) return {};
    pip__baked_mesh mesh = pip__bake_mesh(desc, nullptr);
    return pip__upload_mesh(desc, nullptr, mesh);
}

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
                      (desc.see_through || (desc.color.a < 255 && desc.alpha_cutoff <= 0) ? PIP__SEE_THROUGH : 0u) | pip__shader_index("a material", desc.shader) << PIP__SHADER_SHIFT,
             .surface_map = known(desc.surface_map), .emissive_map = known(desc.emissive_map), .occlusion = desc.occlusion,
             .alpha_cutoff = desc.alpha_cutoff / fmaxf(color.w, 1e-3f), .opacity = color.w,
             .reach = desc.reach, .extra_map = known(desc.extra_map), .params = { desc.params[0], desc.params[1] } };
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

// Declared in shader.hpp and texture.hpp, but materials have to let go of them.
void pip_free_shader(pip_shader shader) {
    if (!shader.id || !pip__shader_slots.holds(shader.id)) { pip__error("pip_free_shader: that shader was freed already, or never made"); return; }
    uint32_t index = pip__slots::index(shader.id);
    for (pip__gpu_material& m : pip__geo.materials) if (m.flags >> PIP__SHADER_SHIFT == index) m.flags &= (1u << PIP__SHADER_SHIFT) - 1;
    pip__shader_slots.end(shader.id);
    pip__gpu_when_done([shader, index] {        // something queued this frame may still wear it
        pip__shaders[index].free();
        pip__shader_slots.reuse(shader.id);
    });
}
static void pip__forget_texture(uint32_t handle);
void pip_free_texture(pip_texture texture) {
    if (!texture.id || !pip__texture_slots.holds(texture.id)) { pip__error("pip_free_texture: that texture was freed already, or never made"); return; }
    uint32_t index = pip__slots::index(texture.id);
    for (const pip__window& w : pip__windows) if (w.picture == index) { pip__error("pip_free_texture: that is the picture of a window: close the window instead"); return; }
    pip__forget_texture(texture.id);
    pip__gpu_free_texture(index);
}
static void pip__forget_texture(uint32_t handle) {
    uint32_t index = pip__slots::index(handle);
    for (pip__gpu_material& m : pip__geo.materials)
        for (uint32_t* used : { &m.texture_id, &m.normal_map, &m.surface_map, &m.emissive_map, &m.extra_map }) if (*used == index) *used = 0;
    pip__texture_slots.end(handle);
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
