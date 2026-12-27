// piplup - looks of your own: toon shading, dissolving, stylised water, wind. In GLSL, for any material.
//
//   // toon.glsl
//   vec3 lighting(Surface s, vec3 to_light, vec3 arrives) {
//       return s.color * arrives * step(0.2, dot(s.normal, to_light)) / 3.14;
//   }
//
//   pip_shader toon = pip_load_shader("shaders/toon.glsl");
//   pip_material skin = pip_make_material({ .color = ..., .shader = toon });
//
// Write any of these three functions, and leave out the others. The engine still does all the rest: textures, shadows,
// fog, reflections, bones, culling.
//   void vertex(inout Point p)                                   moves vertices; the material needs .reach
//   void surface(inout Surface s)                                changes colour, normal, roughness, alpha...
//   vec3 lighting(Surface s, vec3 to_light, vec3 arrives)        what comes back of the light from one lamp or the sun; its
//                                                                shadow is already in `arrives`
// Surface and Point are in shaders/surface.glsl. float behind() is how many metres of water there are below a
// see-through surface. For holes give the material an .alpha_cutoff and lower s.alpha; do not use discard.
// In a file with a vertex function, put what only exists per pixel (dFdx, fwidth, gl_FragCoord, behind) between
// #ifdef PIXEL and #endif.
//
// Compiling needs glslc, from the Vulkan SDK. The result is saved beside the file, as toon.glsl.compiled, and used until
// toon.glsl or piplup changes: run your game once and ship that. Files that yours includes are not watched.
#ifndef PIP_SHADER_HPP
#define PIP_SHADER_HPP
#include "texture.hpp"

struct pip_shader { uint32_t id; };

pip_shader pip_load_shader(const char* glsl_path);      // {} and says why on failure; at most 15 at a time
void       pip_free_shader(pip_shader shader);          // materials that use it go back to the usual look

#endif // PIP_SHADER_HPP

// ============================================================================
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_SHADER_IMPL)
#define PIP_SHADER_IMPL

#include "../shaders/shaders.hpp"

#define PIP__MAX_SHADERS 16         // with the usual one, which is number 0

// All the pipelines that draw meshes in one look.
struct pip__shader {
    std::vector<uint32_t> vertex, pixel, shadow_pixel;      // SPIR-V; empty = the usual one
    struct set {
        pip__pipeline solid, cutout, see_through, shadow, shadow_cutout;
        pip__pipeline mirror, mirror_cutout, mirror_see_through;        // made when there is a reflection to draw
    } sets[2];                                              // for frames without and with extras (lamps, ambient occlusion, global illumination); both have the same for shadows

    pip__pipeline pipeline(pip__pass pass, pip__look look, bool extras, bool with_pixel = true) const {
        const uint32_t *v = pip__mesh_vert, *p = pip__mesh_frag;
        size_t v_bytes = sizeof pip__mesh_vert, p_bytes = sizeof pip__mesh_frag;
        if (pass == PIP__PASS_SHADOW) { p = pip__shadow_cutout_frag; p_bytes = sizeof pip__shadow_cutout_frag; }
        const std::vector<uint32_t>& own = pass == PIP__PASS_SHADOW ? shadow_pixel : pixel;
        if (!vertex.empty()) { v = vertex.data(); v_bytes = vertex.size() * 4; }
        if (!own.empty()) { p = own.data(); p_bytes = own.size() * 4; }
        return pip__gpu_graphics_pipeline(v, v_bytes, with_pixel ? p : nullptr, p_bytes, pass, look, extras);
    }
    void make() {
        pip__pipeline shadow = pipeline(PIP__PASS_SHADOW, PIP__LOOK_SOLID, false, false), shadow_cutout = pipeline(PIP__PASS_SHADOW, PIP__LOOK_SOLID, false);
        for (bool extras : { false, true })
            sets[extras] = { .solid = pipeline(PIP__PASS_SCENE, PIP__LOOK_SOLID, extras), .cutout = pipeline(PIP__PASS_SCENE, PIP__LOOK_CUTOUT, extras),
                            .see_through = pipeline(PIP__PASS_SCENE, PIP__LOOK_SEE_THROUGH, extras), .shadow = shadow, .shadow_cutout = shadow_cutout };
    }
    void make_mirrored() {
        if (!sets[0].solid.handle || sets[0].mirror.handle) return;
        for (bool extras : { false, true }) {
            sets[extras].mirror             = pipeline(PIP__PASS_REFLECTION, PIP__LOOK_SOLID, extras);
            sets[extras].mirror_cutout      = pipeline(PIP__PASS_REFLECTION, PIP__LOOK_CUTOUT, extras);
            sets[extras].mirror_see_through = pipeline(PIP__PASS_REFLECTION, PIP__LOOK_SEE_THROUGH, extras);
        }
    }
    void free() {
        for (set& s : sets) for (auto* p : { &s.solid, &s.cutout, &s.see_through, &s.mirror, &s.mirror_cutout, &s.mirror_see_through }) pip__gpu_destroy_pipeline(*p);
        for (auto* p : { &sets[0].shadow, &sets[0].shadow_cutout }) pip__gpu_destroy_pipeline(*p);
        *this = {};
    }
};
static pip__shader pip__shaders[PIP__MAX_SHADERS];
static pip__slots pip__shader_slots = { .uses = { 0 } };

static uint32_t pip__shader_index(const char* function, pip_shader shader) {
    if (shader.id && pip__shader_slots.holds(shader.id)) return pip__slots::index(shader.id);
    if (shader.id) pip__error("%s: that shader was freed, or never made", function);
    return 0;
}

// Does the source define this function? Comments are skipped.
static bool pip__defines(const std::string& source, const char* type, const char* name) {
    auto in_name = [](char c) { return isalnum((uint8_t)c) || c == '_'; };
    std::vector<std::string> words;
    for (size_t i = 0; i < source.size();) {
        if (!source.compare(i, 2, "//")) i = std::min(source.find('\n', i), source.size());
        else if (!source.compare(i, 2, "/*")) i = std::min(source.find("*/", i), source.size() - 2) + 2;
        else if (in_name(source[i])) { size_t start = i; while (i < source.size() && in_name(source[i])) i++; words.push_back(source.substr(start, i - start)); }
        else { if (!isspace((uint8_t)source[i])) words.push_back(source.substr(i, 1)); i++; }
    }
    for (size_t i = 2; i < words.size(); i++) if (words[i] == "(" && words[i - 1] == name && words[i - 2] == type) return true;
    return false;
}

// Runs glslc on the engine's own shaders with this file included in them.
static bool pip__compile_shader(const char* path, const std::string& source, pip__shader& out) {
    namespace fs = std::filesystem;
    std::error_code failed;
    bool vertex = pip__defines(source, "void", "vertex"), surface = pip__defines(source, "void", "surface"), lighting = pip__defines(source, "vec3", "lighting");
    if (!vertex && !surface && !lighting) { pip__error("%s has none of the functions vertex, surface and lighting: see core/shader.hpp", path); return false; }
    std::string engine = fs::absolute(fs::path(__FILE__).parent_path().parent_path() / "shaders", failed).string();
    if (!fs::exists(engine + "/mesh.frag", failed)) {
        pip__error("%s has to be compiled, but the engine's shaders are not in %s: run the game once from the folder it was built in", path, engine.c_str());
        return false;
    }
    // A folder of our own, so that two games starting at once do not mix up their files.
    fs::path folder = fs::temp_directory_path(failed) / ("piplup_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(folder, failed);
    std::string copy = (folder / "custom.glsl").string(), result = (folder / "out.spv").string(), beside = fs::absolute(fs::u8path(path), failed).parent_path().string();
    const char* sdk = pip__getenv("VULKAN_SDK");
    std::string glslc = sdk ? std::string(sdk) + "/bin/glslc" : "glslc";
    bool good = pip__platform_write_file(copy.c_str(), source.data(), source.size());
    auto compile = [&](const char* shader, std::vector<uint32_t>& spirv) {
        std::vector<std::string> command = { glslc, "--target-env=vulkan1.3", "-O", "-I", folder.string(), "-I", beside, engine + "/" + shader, "-o", result };
        if (vertex) command.push_back("-DCUSTOM_VERTEX");
        if (surface) command.push_back("-DCUSTOM_SURFACE");
        if (lighting) command.push_back("-DCUSTOM_LIGHTING");
        std::string said;
        std::vector<uint8_t> bytes;
        int code = pip__platform_run(command, said);
        if (code == -1) pip__error("%s has to be compiled, but glslc was not found: install the Vulkan SDK", path);
        else if (code) {
            const std::string named = folder.string() + "/custom.glsl";         // as glslc puts it
            for (size_t at; (at = said.find(named)) != std::string::npos;) said.replace(at, named.size(), path);
            pip__error("could not compile %s:\n%s", path, said.c_str());
        } else if (pip__platform_read_file(result.c_str(), bytes) && bytes.size() >= 4) {
            spirv.resize(bytes.size() / 4);
            memcpy(spirv.data(), bytes.data(), spirv.size() * 4);
            return true;
        }
        return false;
    };
    if (!good) pip__error("%s has to be compiled, but %s cannot be written", path, copy.c_str());
    good = good && (!(surface || lighting) || compile("mesh.frag", out.pixel)) && (!surface || compile("shadow_cutout.frag", out.shadow_pixel)) && (!vertex || compile("mesh.vert", out.vertex));
    for (auto& file : { copy, result }) fs::remove(file, failed);
    fs::remove(folder, failed);
    return good;
}

pip_shader pip_load_shader(const char* path) {
    if (!pip__need_init("pip_load_shader")) return {};
    // What it was compiled for: other engine shaders expect the data elsewhere, and reading the wrong place can crash the GPU.
    uint64_t engine = pip__hash(pip__mesh_frag, sizeof pip__mesh_frag, pip__hash(pip__mesh_vert, sizeof pip__mesh_vert, pip__hash(pip__shadow_cutout_frag, sizeof pip__shadow_cutout_frag)));
    std::string compiled = std::string(path) + ".compiled";
    std::vector<uint8_t> file;
    bool has_source = pip__platform_read_file(path, file);
    std::string source(file.begin(), file.end());
    uint64_t made_from = pip__hash(source.data(), source.size());

    pip__shader shader = {};
    pip__blob blob;
    std::vector<uint64_t> head;
    bool found = pip__platform_read_file(compiled.c_str(), blob.bytes) && blob.get(head) && head.size() == 2 && blob.get(shader.vertex) && blob.get(shader.pixel) && blob.get(shader.shadow_pixel);
    if (!found || head[0] != engine || (has_source && head[1] != made_from)) {
        if (!has_source) {
            if (found) pip__error("%s was compiled for another version of piplup, and %s is not there to do it again", compiled.c_str(), path);
            else pip__error("could not open the shader %s", path);
            return {};
        }
        shader = {};
        if (!pip__compile_shader(path, source, shader)) return {};
        blob = {};
        blob.put(std::vector<uint64_t>{ engine, made_from });
        blob.put(shader.vertex);
        blob.put(shader.pixel);
        blob.put(shader.shadow_pixel);
        if (!pip__platform_write_file(compiled.c_str(), blob.bytes.data(), blob.bytes.size())) pip_log("piplup: could not save %s, so it will be compiled at every start", compiled.c_str());
    }
    uint32_t handle = pip__shader_slots.take(), number = pip__slots::index(handle);
    if (number >= PIP__MAX_SHADERS) {
        pip__shader_slots.end(handle);
        pip__shader_slots.reuse(handle);
        pip__error("pip_load_shader: %s is one too many, there can be %d at a time", path, PIP__MAX_SHADERS - 1);
        return {};
    }
    shader.make();
    pip__shaders[number] = std::move(shader);
    return { handle };
}

#endif // PIP_SHADER_IMPL
