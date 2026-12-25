// piplup - models from glTF files, with their materials, bones and animation clips.
//
//   pip_model fox  = pip_load_model("assets/fox.glb");          // before the loop
//   int       walk = pip_find_clip(fox, "Walk"), idle = pip_find_clip(fox, "Survey");
//   pip_draw_model({ .model = fox, .transform = where, .now = { walk, time } });         // every frame
//
// Nothing plays by itself: each draw says which moment of which clip to show, so a thousand foxes are a thousand
// numbers of your own. To change clips smoothly, keep the old one in .before and take .fade from 0 to 1.
//
// Inverse kinematics bends a limb so that its end arrives at a point: a hand at a door handle, a foot on a stair.
//   pip_limb arm = { .hinge = pip_find_joint(m, "elbow"), .tip = pip_find_joint(m, "hand"), .target = handle };
//   pip_draw_model({ .model = m, .transform = where, .now = now, .limbs = &arm, .limb_count = 1 });
// For walking on uneven ground, pip_plant_feet works out the targets.
#ifndef PIP_MODEL_HPP
#define PIP_MODEL_HPP
#include "renderer.hpp"

struct pip_model { uint32_t id; };

struct pip_moment {
    int   clip = -1;                        // from pip_find_clip; -1 = the pose the model was made in
    float time = 0;                         // seconds; starts over after the end...
    bool  loop = true;                      // ...or with false stays there
};

struct pip_limb {
    int   hinge  = -1;                      // the elbow or knee; this joint and the one above it bend
    int   tip    = -1;                      // the hand or foot, right below the hinge or further down. What is between
                                            // the two keeps the angle it is animated with, like the long foot of a horse
    vec3  target = {};                      // where in the world the tip goes, or as near as the limb is long
    float weight = 1;                       // 0 = as animated
    // Memory of pip_plant_feet. Leave alone; {} again after moving the model to a new place at once.
    vec3  spot = {}, last = {};
    float grip = 0;
    bool  planted = false, started = false;
};

struct pip_draw_model_desc {
    pip_model  model     = {};
    mat4       transform = mat4_identity();
    pip_color  tint      = PIP_WHITE;
    pip_moment now       = {};
    pip_moment before    = {};              // only shows while fade is below 1
    float      fade      = 1;               // 0 = all of `before`, 1 = all of `now`
    const pip_limb* limbs = nullptr;        // bent in this order, after the animation
    int        limb_count = 0;
};

pip_model pip_load_model(const char* glb_path);             // .glb, or .gltf with its .bin; {} and says why on failure
void      pip_free_model(pip_model model);                   // and all its meshes, materials and textures
void      pip_draw_model(const pip_draw_model_desc& draw);
int       pip_find_clip(pip_model model, const char* name); // -1 and lists the names there are when there is no such clip
float     pip_clip_length(pip_model model, int clip);       // seconds
int       pip_find_joint(pip_model model, const char* name);    // likewise, for a bone or any other node
mat4      pip_joint_transform(const pip_draw_model_desc& draw, int joint);  // where it is in the world: for a sword in a hand

// Makes a walking model stand on uneven ground. Call every frame before pip_draw_model, with one pip_limb per foot
// that you keep between frames. The model must be made with the ground at y = 0, and draw.transform should already
// lean with the slope. Feet follow the ground below them; one that the animation puts down stays where it is until
// the animation lifts it, even while the body turns; and the body sinks as far as the lowest foot needs.
// Fills in draw.limbs, and changes the height in draw.transform. `ground` returns the height at x, z.
void      pip_plant_feet(pip_draw_model_desc& draw, pip_limb* feet, int count, float dt, float (*ground)(float x, float z, void* user), void* user = nullptr);

#endif // PIP_MODEL_HPP

// ============================================================================
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_MODEL_IMPL)
#define PIP_MODEL_IMPL

struct pip__model {
    pip__gltf file;                         // without what went to the GPU
    std::vector<pip_mesh> meshes;           // one per primitive
    std::vector<pip_material> materials;
    std::vector<pip_texture> textures;
};
static std::vector<pip__model> pip__models = { {} };        // by number; none has number 0
static pip__slots pip__model_slots = { .uses = { 0 } };

static pip__model* pip__get_model(const char* function, pip_model model) {
    if (pip__slots::index(model.id) && pip__model_slots.holds(model.id)) return &pip__models[pip__slots::index(model.id)];
    pip__error("%s: invalid model: did loading it fail, was it freed, or was .model left out?", function);
    return nullptr;
}

pip_model pip_load_model(const char* path) {
    if (!pip__need_init("pip_load_model")) return {};
    pip__model model;
    std::string why;
    if (!pip__load_gltf(path, model.file, why)) { pip__error("could not load the model %s: %s", path, why.c_str()); return {}; }

    // Many programs mark leaves as see-through though every pixel is all there or not there at all. Sorting cannot get
    // the leaves of one tree in order, so such pictures are better cut out.
    auto is_cutout = [&](int index) {
        if (index < 0 || index >= (int)model.file.images.size()) return false;
        pip_image image = pip_load_image_memory(model.file.images[index].data(), model.file.images[index].size());
        size_t count = (size_t)image.width * image.height, half = 0, gone = 0;
        for (size_t i = 0; image.pixels && i < count; i++) { uint8_t a = image.pixels[i * 4 + 3]; half += a > 25 && a < 230; gone += a <= 25; }
        bool cutout = image.pixels && gone && half * 10 < count - gone;
        pip_free_image(image);
        return cutout;
    };
    auto texture = [&](int index, bool linear) -> pip_texture {
        if (index < 0 || index >= (int)model.file.images.size()) return {};
        pip_image image = pip_load_image_memory(model.file.images[index].data(), model.file.images[index].size());
        if (!image.pixels) { pip__error("%s: texture %d is not a PNG, so it is left out: export with PNG textures", path, index); return {}; }
        pip_texture made = pip_make_texture(image.pixels, image.width, image.height, { .linear = linear });
        pip_free_image(image);
        if (made.id) model.textures.push_back(made);
        return made;
    };
    // shortcut: materials that share an image each upload their own copy; share them when a model with many comes along
    for (pip__gltf_material& material : model.file.materials) {
        if (material.desc.see_through && material.desc.color.a == 255 && is_cutout(material.image)) { material.desc.see_through = false; material.desc.alpha_cutoff = 0.5f; }
        material.desc.texture = texture(material.image, false);
        material.desc.normal_map = texture(material.normal_image, true);
        material.desc.surface_map = texture(material.surface_image, true);
        material.desc.emissive_map = texture(material.emissive_image, false);
        model.materials.push_back(pip_make_material(material.desc));
    }
    for (pip__gltf_primitive& p : model.file.primitives)
        model.meshes.push_back(pip__make_mesh({ p.vertices.data(), (uint32_t)p.vertices.size(), p.indices.data(), (uint32_t)p.indices.size() },
                                              p.skins.empty() ? nullptr : p.skins.data()));
    for (pip__gltf_primitive& p : model.file.primitives) p = { .material = p.material };
    model.file.images.clear();
    uint32_t handle = pip__model_slots.take(), number = pip__slots::index(handle);
    if (number == pip__models.size()) pip__models.emplace_back();
    pip__models[number] = std::move(model);
    return { handle };
}

void pip_free_model(pip_model handle) {
    pip__model* model = pip__get_model("pip_free_model", handle);
    if (!model) return;
    for (pip_mesh mesh : model->meshes) if (mesh.id) pip_free_mesh(mesh);
    for (pip_material material : model->materials) pip_free_material(material);
    for (pip_texture texture : model->textures) pip_free_texture(texture);
    *model = {};
    pip__model_slots.end(handle.id);
    pip__model_slots.reuse(handle.id);
}

int pip_find_clip(pip_model handle, const char* name) {
    pip__model* model = pip__get_model("pip_find_clip", handle);
    if (!model) return -1;
    std::string names;
    for (size_t i = 0; i < model->file.clips.size(); i++) {
        if (model->file.clips[i].name == name) return (int)i;
        names += (i ? ", " : "") + model->file.clips[i].name;
    }
    pip__error("pip_find_clip: there is no clip \"%s\", only: %s", name, names.empty() ? "none at all" : names.c_str());
    return -1;
}

float pip_clip_length(pip_model handle, int clip) {
    pip__model* model = pip__get_model("pip_clip_length", handle);
    return model && clip >= 0 && clip < (int)model->file.clips.size() ? model->file.clips[clip].length : 0;
}

// The value of a channel at a time, into out[3] or, for a rotation, out[4].
static void pip__sample_channel(const pip__gltf_channel& c, float time, float* out) {
    int width = c.target == pip__gltf_channel::TURN ? 4 : 3, stride = c.curve == pip__gltf_channel::CUBIC ? width * 3 : width;
    size_t next = std::upper_bound(c.times.begin(), c.times.end(), time) - c.times.begin();
    size_t key = next ? next - 1 : 0;
    next = std::min(next, c.times.size() - 1);
    const float *a = &c.values[key * stride], *b = &c.values[next * stride];
    float span = c.times[next] - c.times[key], t = span > 0 ? (time - c.times[key]) / span : 0;
    if (c.curve == pip__gltf_channel::CUBIC) {
        float t2 = t * t, t3 = t2 * t;
        for (int i = 0; i < width; i++)     // Hermite: through both values, with the given slopes
            out[i] = (2 * t3 - 3 * t2 + 1) * a[width + i] + (t3 - 2 * t2 + t) * span * a[width * 2 + i] +
                     (3 * t2 - 2 * t3) * b[width + i] + (t3 - t2) * span * b[i];
    } else if (c.curve == pip__gltf_channel::STEP) {
        memcpy(out, a, width * sizeof(float));
    } else if (width == 4) {
        quat q = quat_slerp({ a[0], a[1], a[2], a[3] }, { b[0], b[1], b[2], b[3] }, t);
        memcpy(out, &q, sizeof q);
    } else {
        for (int i = 0; i < 3; i++) out[i] = a[i] + (b[i] - a[i]) * t;
    }
}

// Where each node is, relative to its parent.
static void pip__sample_clip(const pip__gltf& file, const pip_moment& moment, std::vector<pip__trs>& pose) {
    pose.clear();
    for (const pip__gltf_node& node : file.nodes) pose.push_back(node.rest);
    if (moment.clip < 0) return;
    const pip__gltf_clip& clip = file.clips[moment.clip];
    float time = moment.time;
    if (moment.loop && clip.length > 0) time -= floorf(time / clip.length) * clip.length;
    for (const pip__gltf_channel& c : clip.channels) {
        float v[4];
        pip__sample_channel(c, time, v);
        pip__trs& node = pose[c.node];
        if (c.target == pip__gltf_channel::TURN) node.turn = quat_norm({ v[0], v[1], v[2], v[3] });
        else (c.target == pip__gltf_channel::MOVE ? node.move : node.scale) = { v[0], v[1], v[2] };
    }
}

// Where each node is in the model. Blending happens before this, on each joint's own turn: blending finished
// matrices would shrink the limbs.
static void pip__pose_nodes(const pip__gltf& file, const pip_moment& now, const pip_moment& before, float fade, std::vector<mat4>& out) {
    static std::vector<pip__trs> pose, old;
    pip__sample_clip(file, now, pose);
    if (fade < 1) {
        pip__sample_clip(file, before, old);
        fade = fmaxf(fade, 0);
        for (size_t i = 0; i < pose.size(); i++)
            pose[i] = { v3lerp(old[i].move, pose[i].move, fade), quat_slerp(old[i].turn, pose[i].turn, fade), v3lerp(old[i].scale, pose[i].scale, fade) };
    }
    out.resize(file.nodes.size());
    for (int i : file.order) {
        const pip__gltf_node& node = file.nodes[i];
        mat4 local = node.has_matrix ? node.matrix : mat4_from_trs(pose[i].move, pose[i].turn, pose[i].scale);
        out[i] = node.parent < 0 ? local : mat4_mul(out[node.parent], local);
    }
}

static vec3 pip__place(const mat4& m) { return { m.data[12], m.data[13], m.data[14] }; }

// Two-bone inverse kinematics. Shoulder, hinge and end form a triangle: two sides are the bones, and the third is the
// distance to where the end has to go, which gives the angles. It stays in the plane the animation bends it in.
// `target` is in the model's space.
static void pip__bend_limb(const pip__gltf& file, const pip_limb& limb, vec3 target, std::vector<mat4>& nodes) {
    int shoulder = file.nodes[limb.hinge].parent, end = limb.tip;
    while (file.nodes[end].parent != limb.hinge) end = file.nodes[end].parent;
    vec3 a = pip__place(nodes[shoulder]), b = pip__place(nodes[limb.hinge]), c = pip__place(nodes[end]);
    float upper = v3len(v3sub(b, a)), lower = v3len(v3sub(c, b)), before = v3len(v3sub(c, a));
    // the end moves as far as the tip has to
    vec3 to = v3sub(v3add(c, v3scale(v3sub(target, pip__place(nodes[limb.tip])), fminf(fmaxf(limb.weight, 0), 1))), a);
    float reach = v3len(to);
    if (upper <= 0 || lower <= 0 || before <= 0 || reach <= 0) return;
    vec3 old_way = v3scale(v3sub(c, a), 1 / before), way = v3scale(to, 1 / reach);
    // Never quite straight: a straight limb no longer shows which way it bends. One that already is stays so.
    reach = fmaxf(fminf(reach, fmaxf((upper + lower) * 0.998f, before)), fabsf(upper - lower) * 1.002f);

    vec3 bend = v3sub(v3sub(b, a), v3scale(old_way, v3dot(v3sub(b, a), old_way)));     // from the straight line to the hinge
    if (v3len(bend) < upper * 1e-4f) bend = v3cross(old_way, fabsf(old_way.x) < 0.9f ? v3(1, 0, 0) : v3(0, 0, 1));
    bend = v3norm(quat_rotate(quat_between(old_way, way), bend));
    float along = (upper * upper - lower * lower + reach * reach) / (2 * reach);       // the law of cosines
    vec3 new_b = v3add(a, v3add(v3scale(way, along), v3scale(bend, sqrtf(fmaxf(upper * upper - along * along, 0)))));
    vec3 new_c = v3add(a, v3scale(way, reach));

    // Each bone takes along everything that hangs from it.
    auto swing = [](vec3 from, vec3 to_there, quat turn) {      // turns around `from`, and brings that to `to_there`
        mat4 m = mat4_from_trs({}, turn, { 1, 1, 1 });
        vec3 moved = v3sub(to_there, mat4_point(m, from));
        m.data[12] = moved.x; m.data[13] = moved.y; m.data[14] = moved.z;
        return m;
    };
    const mat4 moves[] = { mat4_identity(), swing(a, a, quat_between(v3norm(v3sub(b, a)), v3norm(v3sub(new_b, a)))),
                           swing(b, new_b, quat_between(v3norm(v3sub(c, b)), v3norm(v3sub(new_c, new_b)))), swing(c, new_c, { 0, 0, 0, 1 }) };
    static std::vector<uint8_t> part;       // which of the moves a node makes
    part.assign(nodes.size(), 0);
    for (int i : file.order) {
        part[i] = i == shoulder ? 1 : i == limb.hinge ? 2 : i == end ? 3 : file.nodes[i].parent < 0 ? 0 : part[file.nodes[i].parent];
        if (part[i]) nodes[i] = mat4_mul(moves[part[i]], nodes[i]);
    }
}

// Is the tip below the hinge, and is there something above the hinge?
static bool pip__good_limb(const pip__gltf& file, const pip_limb& limb) {
    int count = (int)file.nodes.size(), above = limb.tip;
    if (limb.hinge < 0 || limb.hinge >= count || limb.tip < 0 || limb.tip >= count || limb.tip == limb.hinge || file.nodes[limb.hinge].parent < 0) return false;
    while (above >= 0 && above != limb.hinge) above = file.nodes[above].parent;
    return above >= 0;
}

// Checks a draw and works out where all its nodes are, in the model's space.
static pip__model* pip__pose_model(const char* function, const pip_draw_model_desc& draw, std::vector<mat4>& nodes) {
    pip__model* model = pip__get_model(function, draw.model);
    if (!model) return nullptr;
    const pip__gltf& file = model->file;
    for (int clip : { draw.now.clip, draw.before.clip })
        if (clip >= (int)file.clips.size()) { pip__error("%s: clip %d, but the model has %zu", function, clip, file.clips.size()); return nullptr; }
    pip__pose_nodes(file, draw.now, draw.before, draw.fade, nodes);
    for (int i = 0; i < draw.limb_count; i++) {
        if (!pip__good_limb(file, draw.limbs[i])) { pip__error("%s: limb %d needs a .hinge with a joint above it, and a .tip below the hinge", function, i); continue; }
        pip__bend_limb(file, draw.limbs[i], mat4_unpoint(draw.transform, draw.limbs[i].target), nodes);
    }
    return model;
}

int pip_find_joint(pip_model handle, const char* name) {
    pip__model* model = pip__get_model("pip_find_joint", handle);
    if (!model) return -1;
    std::string names;
    for (size_t i = 0; i < model->file.nodes.size(); i++) {
        if (model->file.nodes[i].name == name) return (int)i;
        names += (i ? ", " : "") + model->file.nodes[i].name;
    }
    pip__error("pip_find_joint: there is no joint \"%s\", only: %s", name, names.c_str());
    return -1;
}

mat4 pip_joint_transform(const pip_draw_model_desc& draw, int joint) {
    static std::vector<mat4> nodes;
    if (!pip__pose_model("pip_joint_transform", draw, nodes)) return draw.transform;
    if (joint < 0 || joint >= (int)nodes.size()) { pip__error("pip_joint_transform: there is no joint %d", joint); return draw.transform; }
    return mat4_mul(draw.transform, nodes[joint]);
}

void pip_plant_feet(pip_draw_model_desc& draw, pip_limb* feet, int count, float dt, float (*ground)(float x, float z, void* user), void* user) {
    draw.limbs = nullptr;
    draw.limb_count = 0;
    static std::vector<mat4> nodes, rest;
    pip__model* model = pip__pose_model("pip_plant_feet", draw, nodes);
    if (!model) return;
    pip__pose_nodes(model->file, {}, {}, 1, rest);
    const float* m = draw.transform.data;
    vec3 up = v3norm(v3cross({ m[8], m[9], m[10] }, { m[0], m[1], m[2] }));
    float size = v3len({ m[4], m[5], m[6] }), sink = 1e9f;
    if (!(up.y > 0.1f)) return;             // lying on its side or upside down: no feet to plant

    for (int i = 0; i < count; i++) {
        pip_limb& foot = feet[i];
        if (!pip__good_limb(model->file, foot)) { pip__error("pip_plant_feet: foot %d needs a .hinge with a joint above it, and a .tip below the hinge", i); return; }
        vec3 animated = pip__place(nodes[foot.tip]), standing = pip__place(rest[foot.tip]);
        vec3 at = mat4_point(draw.transform, animated);
        float leg = v3len(v3sub(pip__place(rest[model->file.nodes[foot.hinge].parent]), standing)) * size;
        float lift = (animated.y - standing.y) * size;              // how far the animation holds it up
        vec3 moved = v3sub(at, foot.last);
        float speed = foot.started && dt > 0 ? hypotf(moved.x, moved.z) / dt : 0;

        // Down is: near the ground and hardly moving. It is up again when lifted, or when the body has left it behind.
        float behind = hypotf(at.x - foot.spot.x, at.z - foot.spot.z);
        if (foot.started && v3len(moved) > leg) foot.planted = false, foot.grip = 0;       // it was put somewhere else
        if (foot.planted) foot.planted = lift < leg * 0.12f && behind < leg * 0.25f;
        else if (lift < leg * 0.08f && speed < leg * 0.5f) { foot.planted = true; foot.spot = at; if (!foot.started) foot.grip = 1; }
        foot.grip = fminf(fmaxf(foot.grip + (foot.planted ? dt : -dt) / 0.12f, 0), 1);
        foot.last = at;
        foot.started = true;

        // where it is seen from above, and there as high over the ground as it is over the plane the model stands on
        float x = at.x + (foot.spot.x - at.x) * foot.grip, z = at.z + (foot.spot.z - at.z) * foot.grip;
        float plane = m[13] - (up.x * (at.x - m[12]) + up.z * (at.z - m[14])) / up.y;
        float offset = ground(x, z, user) - plane;
        offset = fminf(fmaxf(offset, -leg * 0.35f), leg * 0.35f);   // over a cliff's edge it hangs
        foot.target = { x, at.y + offset, z };
        sink = fminf(sink, offset);
    }
    if (!count) return;
    draw.transform.data[13] += sink;        // now no leg has to be longer than it is, only bend
    draw.limbs = feet;
    draw.limb_count = count;
}

void pip_draw_model(const pip_draw_model_desc& draw) {
    if (!pip__need_frame("pip_draw_model")) return;
    static std::vector<mat4> nodes;
    static std::vector<uint32_t> first_bones;       // of each skin
    pip__model* model = pip__pose_model("pip_draw_model", draw, nodes);
    if (!model) return;
    const pip__gltf& file = model->file;
    std::vector<mat4>& bones = pip__current_scene().bones;
    if (bones.empty()) bones.push_back(mat4_identity());
    first_bones.clear();
    for (const pip__gltf_skin& skin : file.skins) {
        first_bones.push_back((uint32_t)bones.size());
        for (size_t i = 0; i < skin.joints.size(); i++) bones.push_back(mat4_mul(nodes[skin.joints[i]], skin.inverse_bind[i]));
    }
    for (const pip__gltf_part& part : file.parts) {
        int material = file.primitives[part.primitive].material;
        mat4 transform = part.skin < 0 ? mat4_mul(draw.transform, nodes[part.node]) : draw.transform;     // bones already hold all the rest
        pip__queue("pip_draw_model", model->meshes[part.primitive], material >= 0 && material < (int)model->materials.size() ? model->materials[material] : pip_material{},
                   &transform, 1, draw.tint, part.skin < 0 ? 0 : first_bones[part.skin]);
    }
}

#endif // PIP_MODEL_IMPL
