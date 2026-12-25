// piplup - glTF 2.0 files, .glb or .gltf with its .bin beside it. From pix, reworked: every node, skin and
// material is kept instead of being merged, and damaged files are refused. No public API: see core/model.hpp.
//
// Not read: morph targets, sparse accessors, base64 data inside .gltf, textures other than PNG, vertex colours, and
// occlusion maps that are not packed with roughness and metal.
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_GLTF_LOADER_IMPL)
#define PIP_GLTF_LOADER_IMPL

struct pip__trs { vec3 move; quat turn; vec3 scale; };

struct pip__gltf_node {
    std::string name;
    int parent = -1;
    pip__trs rest = { {}, { 0, 0, 0, 1 }, { 1, 1, 1 } };
    bool has_matrix = false;            // then `matrix` is used and `rest` is not; such nodes are never animated
    mat4 matrix;
};
struct pip__gltf_skin { std::vector<int> joints; std::vector<mat4> inverse_bind; };     // joints are nodes
struct pip__gltf_primitive {
    std::vector<pip_vertex> vertices;
    std::vector<pip__vertex_skin> skins;        // empty, or one per vertex
    std::vector<uint32_t> indices;
    int material, joints_used;                  // highest joint + 1
};
struct pip__gltf_part { int primitive, node, skin; };       // skin -1 = stands where the node is
struct pip__gltf_material { pip_material_desc desc; int image = -1, normal_image = -1, surface_image = -1, emissive_image = -1; };
struct pip__gltf_channel {
    int node;
    enum { MOVE, TURN, SCALE } target;
    enum { LINEAR, STEP, CUBIC } curve;
    std::vector<float> times, values;           // 3 or 4 values a key; CUBIC has slope in, value, slope out
};
struct pip__gltf_clip { std::string name; float length = 0; std::vector<pip__gltf_channel> channels; };

struct pip__gltf {
    std::vector<pip__gltf_node> nodes;
    std::vector<int> order;                     // nodes, parents before their children
    std::vector<pip__gltf_skin> skins;
    std::vector<pip__gltf_primitive> primitives;
    std::vector<pip__gltf_part> parts;
    std::vector<pip__gltf_material> materials;
    std::vector<std::vector<uint8_t>> images;   // as in the file: PNG
    std::vector<pip__gltf_clip> clips;
};

struct pip__gltf_reader {
    pip__json json;
    std::vector<std::vector<uint8_t>> buffers;

    // The bytes of a buffer view from `offset` on. Null when they are not all there.
    const uint8_t* view(int index, uint64_t offset, uint64_t bytes) const {
        const pip__json& v = json["bufferViews"].at(index);
        int buffer = v["buffer"].integer(-1), start = v["byteOffset"].integer(0);
        if (!v || buffer < 0 || buffer >= (int)buffers.size() || start < 0) return nullptr;
        if (start + offset + bytes > buffers[buffer].size()) return nullptr;
        return buffers[buffer].data() + start + offset;
    }

    // All values of an accessor, `width` per element, as floats or whole numbers. Empty when anything is wrong with it.
    template <typename T> std::vector<T> read(const pip__json& index, int width) const {
        const pip__json& a = json["accessors"].at(index.integer(-1));
        static const struct { const char* name; int width; } SHAPES[] = { { "SCALAR", 1 }, { "VEC2", 2 }, { "VEC3", 3 }, { "VEC4", 4 }, { "MAT4", 16 } };
        int has = 0, type = a["componentType"].integer(0), count = a["count"].integer(0), offset = a["byteOffset"].integer(0);
        for (auto& shape : SHAPES) if (a["type"].text == shape.name) has = shape.width;
        int size = type == 5120 || type == 5121 ? 1 : type == 5122 || type == 5123 ? 2 : type == 5125 || type == 5126 ? 4 : 0;
        int stride = json["bufferViews"].at(a["bufferView"].integer(-1))["byteStride"].integer(0);
        if (has != width || !size || count <= 0 || offset < 0 || stride < 0 || a["sparse"]) return {};
        if (!stride) stride = size * width;
        const uint8_t* from = view(a["bufferView"].integer(-1), offset, (count - 1ull) * stride + size * width);
        if (!from) return {};

        bool normalized = a["normalized"].number != 0;
        std::vector<T> out((size_t)count * width);
        for (size_t i = 0; i < out.size(); i++) {
            const uint8_t* p = from + i / width * stride + i % width * size;
            auto get = [&]<typename S>(S value, float most) {
                memcpy(&value, p, sizeof value);
                out[i] = normalized ? (T)fmaxf(value / most, -1) : (T)value;
            };
            switch (type) {
                case 5120: get(int8_t(), 127); break;
                case 5121: get(uint8_t(), 255); break;
                case 5122: get(int16_t(), 32767); break;
                case 5123: get(uint16_t(), 65535); break;
                case 5125: get(uint32_t(), 4294967295.0f); break;
                case 5126: { float f; memcpy(&f, p, 4); out[i] = std::is_same_v<T, float> || (f >= 0 && f < 65536) ? (T)f : T(); break; }
            }
        }
        return out;
    }
};

// The path of a file that `path` refers to by a relative name.
static std::string pip__beside(const char* path, const std::string& name) {
    std::string folder = path;
    size_t slash = folder.find_last_of("/\\");
    return slash == std::string::npos ? name : folder.substr(0, slash + 1) + name;
}

static bool pip__open_gltf(const char* path, pip__gltf_reader& in, std::string& why) {
    std::vector<uint8_t> file;
    if (!pip__platform_read_file(path, file)) { why = "the file cannot be read"; return false; }
    std::vector<uint8_t> built_in;
    size_t text = 0, text_size = file.size();
    if (file.size() >= 20 && !memcmp(file.data(), "glTF", 4)) {
        text_size = 0;
        for (size_t at = 12; at + 8 <= file.size();) {
            uint32_t size, type;
            memcpy(&size, &file[at], 4);
            memcpy(&type, &file[at + 4], 4);
            at += 8;
            if (size > file.size() - at) { why = "the file is cut short"; return false; }
            if (type == 0x4E4F534A) { text = at; text_size = size; }        // "JSON"
            if (type == 0x004E4942) built_in.assign(file.begin() + at, file.begin() + at + size);    // "BIN"
            at += size;
        }
    }
    if (!pip__parse_json(file.data() + text, text_size, in.json)) { why = "it is not glTF, or damaged"; return false; }
    for (const pip__json& buffer : in.json["buffers"].items) {
        std::vector<uint8_t>& data = in.buffers.emplace_back();
        const std::string& uri = buffer["uri"].text;
        if (uri.empty()) data = built_in;
        else if (!uri.compare(0, 5, "data:")) { why = "its data is stored as text inside the .gltf: export it as .glb"; return false; }
        else if (!pip__platform_read_file(pip__beside(path, uri).c_str(), data)) {
            why = "it needs " + uri + ", which cannot be read";
            return false;
        }
    }
    return true;
}

static bool pip__read_primitive(const pip__gltf_reader& in, const pip__json& json, pip__gltf_primitive& out, std::string& why) {
    const pip__json& attributes = json["attributes"];
    auto positions = in.read<float>(attributes["POSITION"], 3), normals = in.read<float>(attributes["NORMAL"], 3);
    auto uvs = in.read<float>(attributes["TEXCOORD_0"], 2), weights = in.read<float>(attributes["WEIGHTS_0"], 4);
    auto joints = in.read<uint32_t>(attributes["JOINTS_0"], 4);
    size_t count = positions.size() / 3;
    if (!count) { why = "a mesh has no readable positions"; return false; }
    out.material = json["material"].integer(-1);

    out.vertices.resize(count);
    for (size_t i = 0; i < count; i++) {
        out.vertices[i].position = { positions[i * 3], positions[i * 3 + 1], positions[i * 3 + 2] };
        if (normals.size() == count * 3) out.vertices[i].normal = { normals[i * 3], normals[i * 3 + 1], normals[i * 3 + 2] };
        if (uvs.size() == count * 2) out.vertices[i].uv = { uvs[i * 2], uvs[i * 2 + 1] };
    }
    out.joints_used = 0;
    if (weights.size() == count * 4 && joints.size() == count * 4) {
        out.skins.resize(count);
        for (size_t i = 0; i < count; i++) {
            const float* w = &weights[i * 4];
            float sum = w[0] + w[1] + w[2] + w[3];
            for (int k = 0; k < 4; k++) {
                float share = sum > 1e-6f ? w[k] / sum : k == 0;
                uint32_t joint = joints[i * 4 + k];
                if (!(share > 0)) continue;             // what an unused slot points at means nothing
                if (joint > 65535 || share > 1.001f) { why = "a mesh has damaged bone weights"; return false; }
                out.skins[i].joints[k] = (uint16_t)joint;
                out.skins[i].weights[k] = (uint16_t)(fminf(share, 1) * 65535 + 0.5f);
                out.joints_used = std::max(out.joints_used, (int)joint + 1);
            }
        }
    }
    if (json["indices"]) out.indices = in.read<uint32_t>(json["indices"], 1);
    else for (uint32_t i = 0; i < count; i++) out.indices.push_back(i);
    if (out.indices.empty() || out.indices.size() % 3) { why = "a mesh has no readable triangles"; return false; }
    for (uint32_t i : out.indices) if (i >= count) { why = "a mesh has damaged indices"; return false; }

    if (normals.size() != count * 3) {      // the format says: flat triangles, so none may share a vertex
        pip__gltf_primitive flat = { .material = out.material, .joints_used = out.joints_used };
        for (size_t i = 0; i < out.indices.size(); i++) {
            const uint32_t* t = &out.indices[i / 3 * 3];
            vec3 a = out.vertices[t[0]].position, b = out.vertices[t[1]].position, c = out.vertices[t[2]].position;
            flat.vertices.push_back(out.vertices[out.indices[i]]);
            flat.vertices.back().normal = v3norm(v3cross(v3sub(b, a), v3sub(c, a)));
            if (!out.skins.empty()) flat.skins.push_back(out.skins[out.indices[i]]);
            flat.indices.push_back((uint32_t)i);
        }
        out = std::move(flat);
    }
    return true;
}

static void pip__read_gltf_material(const pip__gltf_reader& in, const pip__json& json, pip__gltf_material& out) {
    const pip__json& surface = json["pbrMetallicRoughness"];
    auto image = [&](const pip__json& use) { return in.json["textures"].at(use["index"].integer(-1))["source"].integer(-1); };
    auto channel = [](const pip__json& v, int i) {      // linear light to sRGB, which pip_material_desc takes
        float x = fminf(fmaxf(v.at(i).real(1), 0), 1);
        return (int)((x <= 0.0031308f ? x * 12.92f : 1.055f * powf(x, 1 / 2.4f) - 0.055f) * 255 + 0.5f);
    };
    const pip__json &color = surface["baseColorFactor"], &glow = json["emissiveFactor"];
    out.desc.color = pip_rgba(channel(color, 0), channel(color, 1), channel(color, 2), (int)(fminf(fmaxf(color.at(3).real(1), 0), 1) * 255 + 0.5f));
    out.desc.metallic = surface["metallicFactor"].real(1);
    out.desc.roughness = surface["roughnessFactor"].real(1);
    out.desc.emissive = { glow.at(0).real(0), glow.at(1).real(0), glow.at(2).real(0) };
    out.desc.normal_strength = json["normalTexture"]["scale"].real(1);
    out.desc.two_sided = json["doubleSided"].number != 0;
    out.image = image(surface["baseColorTexture"]);
    out.normal_image = image(json["normalTexture"]);
    out.surface_image = image(surface["metallicRoughnessTexture"]);
    out.emissive_image = image(json["emissiveTexture"]);
    if (out.surface_image >= 0 && image(json["occlusionTexture"]) == out.surface_image) out.desc.occlusion = json["occlusionTexture"]["strength"].real(1);
    if (json["alphaMode"].text == "BLEND") out.desc.see_through = true;
    else if (json["alphaMode"].text != "MASK") out.desc.color.a = 255;      // then the format says to ignore it
    if (json["alphaMode"].text == "MASK") out.desc.alpha_cutoff = json["alphaCutoff"].real(0.5f);
}

static bool pip__read_clip(const pip__gltf_reader& in, const pip__json& json, int node_count, pip__gltf_clip& out) {
    out.name = json["name"].text;
    for (const pip__json& c : json["channels"].items) {
        const pip__json& sampler = json["samplers"].at(c["sampler"].integer(-1));
        const std::string &path = c["target"]["path"].text, &curve = sampler["interpolation"].text;
        int node = c["target"]["node"].integer(-1);
        if (node < 0 || path == "weights") continue;
        pip__gltf_channel channel = { node, path == "rotation" ? pip__gltf_channel::TURN : path == "scale" ? pip__gltf_channel::SCALE : pip__gltf_channel::MOVE,
                                      curve == "STEP" ? pip__gltf_channel::STEP : curve == "CUBICSPLINE" ? pip__gltf_channel::CUBIC : pip__gltf_channel::LINEAR };
        size_t width = channel.target == pip__gltf_channel::TURN ? 4 : 3;
        channel.times = in.read<float>(sampler["input"], 1);
        channel.values = in.read<float>(sampler["output"], (int)width);
        size_t needed = channel.times.size() * width * (channel.curve == pip__gltf_channel::CUBIC ? 3 : 1);
        if (node >= node_count || channel.times.empty() || channel.values.size() != needed) return false;
        out.length = fmaxf(out.length, channel.times.back());
        out.channels.push_back(std::move(channel));
    }
    return true;
}

static bool pip__load_gltf(const char* path, pip__gltf& out, std::string& why) {
    pip__gltf_reader in;
    if (!pip__open_gltf(path, in, why)) return false;
    const pip__json &json = in.json, &nodes = json["nodes"];

    out.nodes.resize(nodes.size());
    for (int i = 0; i < nodes.size(); i++) {
        const pip__json &n = nodes.at(i), &move = n["translation"], &turn = n["rotation"], &scale = n["scale"];
        out.nodes[i].rest = { { move.at(0).real(0), move.at(1).real(0), move.at(2).real(0) },
                              { turn.at(0).real(0), turn.at(1).real(0), turn.at(2).real(0), turn.at(3).real(1) },
                              { scale.at(0).real(1), scale.at(1).real(1), scale.at(2).real(1) } };
        out.nodes[i].name = n["name"].text;
        out.nodes[i].has_matrix = n["matrix"].size() == 16;
        for (int k = 0; k < 16; k++) out.nodes[i].matrix.data[k] = n["matrix"].at(k).real(0);
        for (const pip__json& child : n["children"].items) {
            int c = child.integer(-1);
            if (c < 0 || c >= nodes.size() || c == i || out.nodes[c].parent >= 0) { why = "its nodes do not form a tree"; return false; }
            out.nodes[c].parent = i;
        }
    }
    for (int i = 0; i < nodes.size(); i++) if (out.nodes[i].parent < 0) out.order.push_back(i);
    for (size_t i = 0; i < out.order.size(); i++)
        for (const pip__json& child : nodes.at(out.order[i])["children"].items) out.order.push_back(child.integer(-1));
    if (out.order.size() != out.nodes.size()) { why = "its nodes do not form a tree"; return false; }     // a loop

    for (const pip__json& s : json["skins"].items) {
        pip__gltf_skin& skin = out.skins.emplace_back();
        for (const pip__json& joint : s["joints"].items) {
            skin.joints.push_back(joint.integer(-1));
            if (skin.joints.back() < 0 || skin.joints.back() >= nodes.size()) { why = "a skeleton names a bone that is not there"; return false; }
        }
        skin.inverse_bind.assign(skin.joints.size(), mat4_identity());
        if (!s["inverseBindMatrices"]) continue;
        auto matrices = in.read<float>(s["inverseBindMatrices"], 16);
        if (matrices.size() < skin.joints.size() * 16) { why = "a skeleton is incomplete"; return false; }
        for (size_t i = 0; i < skin.joints.size(); i++) memcpy(skin.inverse_bind[i].data, &matrices[i * 16], 64);
    }

    std::vector<std::vector<int>> meshes;       // the primitives of each
    for (const pip__json& mesh : json["meshes"].items) {
        meshes.emplace_back();
        for (const pip__json& primitive : mesh["primitives"].items) {
            if (primitive["mode"].integer(4) != 4) continue;        // lines, points and strips
            meshes.back().push_back((int)out.primitives.size());
            if (!pip__read_primitive(in, primitive, out.primitives.emplace_back(), why)) return false;
        }
    }
    for (int i = 0; i < nodes.size(); i++) {
        int mesh = nodes.at(i)["mesh"].integer(-1), skin = nodes.at(i)["skin"].integer(-1);
        if (mesh < 0 || mesh >= (int)meshes.size()) continue;
        for (int p : meshes[mesh]) {
            bool skinned = skin >= 0 && skin < (int)out.skins.size() && !out.primitives[p].skins.empty();
            if (skinned && out.primitives[p].joints_used > (int)out.skins[skin].joints.size()) { why = "a mesh uses a bone its skeleton does not have"; return false; }
            out.parts.push_back({ p, i, skinned ? skin : -1 });
        }
    }
    if (out.parts.empty()) { why = "there are no triangles in it"; return false; }

    for (const pip__json& material : json["materials"].items) pip__read_gltf_material(in, material, out.materials.emplace_back());
    for (const pip__json& image : json["images"].items) {
        std::vector<uint8_t>& data = out.images.emplace_back();
        int view = image["bufferView"].integer(-1), size = json["bufferViews"].at(view)["byteLength"].integer(0);
        if (const uint8_t* bytes = size > 0 ? in.view(view, 0, size) : nullptr) data.assign(bytes, bytes + size);
        else if (!image["uri"].text.empty()) pip__platform_read_file(pip__beside(path, image["uri"].text).c_str(), data);
    }
    for (const pip__json& clip : json["animations"].items)
        if (!pip__read_clip(in, clip, nodes.size(), out.clips.emplace_back())) { why = "the animation \"" + out.clips.back().name + "\" is damaged"; return false; }
    return true;
}

#endif // PIP_GLTF_LOADER_IMPL
