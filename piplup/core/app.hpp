// piplup - start-up, the frame loop, time, windows and screenshots.
#ifndef PIP_APP_HPP
#define PIP_APP_HPP
#include "renderer.hpp"
#include "draw2d.hpp"
#include "../loader/png_writer.hpp"
#include "../audio/audio.hpp"

void   pip_init(const pip_config& config = {});
bool   pip_frame();                 // shows the last frame, starts the next; false when it's time to quit
int    pip_shutdown();              // call last. 0, or 1 if any error was reported: use it as the exit code
void   pip_quit();                  // makes the next pip_frame return false
float  pip_dt();                    // seconds since the previous frame, at most 0.1
double pip_time();                  // seconds since the first frame

// ---- windows ----
// Everything below, all input and all drawing apply to the window in use. pip_frame goes back to
// the main window, so single-window programs can ignore this. Meshes, materials, textures, fonts
// and the environment are shared by all windows. Closing the main window ends the program.
pip_window pip_open_window(const pip_config& config);
void   pip_use_window(pip_window window);
// A window that is not on the screen but a texture: for minimaps, security cameras, portals, pictures of items. Draw to it
// like to any other, before the window that shows it, and close it when done. Its texture is one for materials (give a
// screen black colour and use .emissive with .emissive_map) and pip_draw_image. Frames that draw nothing to it leave it as it was,
// so a slow minimap can be drawn every tenth frame. transparent: no sky, and only what is drawn covers what is behind, in
// pip_draw_image. Each costs as much to draw as a window that large; turn off pip_env() shadows for it if they do not matter.
pip_window  pip_open_offscreen(int width, int height, bool transparent = false);
pip_texture pip_window_texture(pip_window window);
bool   pip_window_open(pip_window window);      // false once the user has closed it
void   pip_close_window(pip_window window);     // at the next pip_frame

int    pip_width();                 // of the drawing area, in pixels
int    pip_height();
void   pip_set_title(const char* title);
void   pip_screenshot(const char* png_path);    // saves this frame when it is shown

#endif // PIP_APP_HPP

// ============================================================================
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_APP_IMPL)
#define PIP_APP_IMPL

static struct {
    double time;
    float  dt;
    bool   started;
    std::chrono::steady_clock::time_point last_tick;
    std::string capture;            // PIP_CAPTURE: empty = an ordinary run
    uint64_t capture_frame;
    std::vector<std::pair<uint32_t, std::string>> screenshots;      // window, path
} pip__app;

static uint32_t pip__add_window(const pip_config& config) {
    uint32_t id = (uint32_t)pip__windows.size();
    pip__windows.push_back({ .open = true });
    if (!pip__platform_create_window(id, config)) pip__fatal("could not create a window", 0);
    pip__r3d.scenes.emplace_back();
    pip__2d.layers.emplace_back();
    return id;
}

void pip_init(const pip_config& config) {
    if (pip__gpu_ready()) { pip__error("pip_init was called twice"); return; }
    if (const char* path = pip__getenv("PIP_CAPTURE")) {
        pip__app.capture = path;
        const char* frame = pip__getenv("PIP_CAPTURE_FRAME");
        pip__app.capture_frame = frame ? strtoull(frame, nullptr, 10) : 60;
    }
    bool capturing = !pip__app.capture.empty();
    pip__start_cache(config.cache);
    pip__start_audio(capturing);
    pip__add_window(config);
    pip__gpu_start(capturing, config.vsync && !capturing);
    pip__create_renderer();
    pip__create_2d();
    pip__gpu_create_texture(&PIP_WHITE, 1, 1, {});      // id 0: no texture
    pip_make_material();                                // id 0: what a draw without a material gets
}

int pip_shutdown() {
    // The process is ending: the OS and the driver free every handle, we only wait for the GPU.
    pip__stop_loading();
    pip__stop_audio();
    pip__gpu_wait_idle();
    if (!pip__app.capture.empty() && pip__gpu_frame_number() <= pip__app.capture_frame)
        pip__error("quit at frame %llu, before PIP_CAPTURE_FRAME=%llu was saved",
                   (unsigned long long)pip__gpu_frame_number(), (unsigned long long)pip__app.capture_frame);
    return pip__report.errors ? 1 : 0;
}

// ---- windows ----
pip_window pip_open_window(const pip_config& config) {
    if (!pip__need_init("pip_open_window")) return {};
    uint32_t id = pip__add_window(config);
    pip__gpu_add_window(id, config.vsync && pip__app.capture.empty());
    return { id };
}

pip_window pip_open_offscreen(int width, int height, bool transparent) {
    if (!pip__need_init("pip_open_offscreen")) return {};
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384) { pip__error("pip_open_offscreen needs a size from 1 to 16384 (got %dx%d)", width, height); return { UINT32_MAX }; }
    // shortcut: the numbers of closed windows are not used again; do that when games open thousands
    uint32_t id = (uint32_t)pip__windows.size(), picture = pip__gpu_add_offscreen(id, width, height);
    if (!picture) return { UINT32_MAX };
    pip__windows.push_back({ .open = true, .shown = true, .offscreen = true, .transparent = transparent, .picture = picture });
    pip__r3d.scenes.emplace_back();
    pip__2d.layers.emplace_back();
    return { id };
}

pip_texture pip_window_texture(pip_window window) {
    if (!pip_window_open(window) || !pip__windows[window.id].picture) { pip__error("pip_window_texture: that window is not from pip_open_offscreen, or closed"); return {}; }
    pip_texture texture = { pip__texture_slots.handle(pip__windows[window.id].picture) };
    pip__gpu_window_size(window.id, &texture.width, &texture.height);
    return texture;
}

// Everything drawn to it so far can be seen by what is drawn from now on.
static void pip__finish_offscreen(uint32_t id) {
    if (!pip__gpu_recording() || id >= pip__windows.size() || !pip__windows[id].offscreen) return;
    pip__flush_2d(id);
    pip__gpu_finish_offscreen(id);
}

bool pip_window_open(pip_window window) { return window.id < pip__windows.size() && pip__windows[window.id].open; }

void pip_use_window(pip_window window) {
    if (window.id >= pip__windows.size()) { pip__error("pip_use_window: that window was never opened"); return; }
    if (!pip_window_open(window)) pip__error("pip_use_window: that window is closed, check pip_window_open first; drawing to it is ignored");
    if (window.id != pip__current) pip__finish_offscreen(pip__current);
    pip__current = window.id;
}

void pip_close_window(pip_window window) { if (pip_window_open(window)) pip__on_close(window.id); }
void pip_quit() { pip_close_window({}); }

static void pip__remove_closed_windows() {
    for (uint32_t id = 1; id < pip__windows.size(); id++) {
        if (!pip__windows[id].open || !pip__windows[id].close_requested) continue;
        if (pip__windows[id].picture) pip__forget_texture(pip__texture_slots.handle(pip__windows[id].picture));
        pip__gpu_remove_window(id);     // waits until the GPU is done with it
        pip__free_scene(pip__r3d.scenes[id]);
        pip__free_layer(pip__2d.layers[id]);
        if (!pip__windows[id].offscreen) pip__platform_destroy_window(id);
        pip__windows[id] = {};
    }
}

// ---- frame ----
static void pip__end_frame() {
    if (!pip__app.capture.empty() && pip__gpu_frame_number() == pip__app.capture_frame) pip__app.screenshots.push_back({ 0, pip__app.capture });
    for (uint32_t id = 0; id < pip__windows.size(); id++) {
        pip__scene& scene = pip__r3d.scenes[id];
        if (pip__gpu_window_active(id) && (!scene.instances.empty() || !scene.see_through.empty() || !scene.lights.empty()))
            pip__error("draws or lights were queued but not rendered: call pip_render(camera) once per frame and window, after queueing them");
        scene.clear();
        pip__flush_2d(id);
        pip__finish_offscreen(id);
    }

    struct Shot { std::string path; int width, height; std::vector<uint8_t> rgb; };
    std::vector<Shot> shots(pip__app.screenshots.size());
    for (size_t i = 0; i < shots.size(); i++) {
        auto& [window, path] = pip__app.screenshots[i];
        shots[i].path = path;
        pip__gpu_window_size(window, &shots[i].width, &shots[i].height);
        if (pip__gpu_window_active(window)) pip__gpu_capture(window, &shots[i].rgb);
    }
    pip__app.screenshots.clear();
    std::vector<uint32_t> to_show;
    for (uint32_t id = 0; id < pip__windows.size(); id++)
        if (pip__gpu_window_active(id) && !pip__windows[id].shown && pip__app.capture.empty()) to_show.push_back(id);

    pip__gpu_end_frame();

    for (Shot& shot : shots)
        if (shot.rgb.empty()) pip__error("could not save %s: the window is minimised", shot.path.c_str());
        else if (pip_save_image(shot.path.c_str(), shot.rgb.data(), shot.width, shot.height, 3))
            pip_log("piplup: saved %s (%dx%d)", shot.path.c_str(), shot.width, shot.height);
    // Only now does a new window hold a picture; showing it earlier would flash an empty one.
    for (uint32_t id : to_show) { pip__platform_show_window(id); pip__windows[id].shown = true; }
}

static void pip__tick() {
    auto now = std::chrono::steady_clock::now();
    if (!pip__app.capture.empty()) pip__app.dt = 1.0f / 60;     // the same picture on every machine
    else pip__app.dt = std::min(std::chrono::duration<float>(now - pip__app.last_tick).count(), 0.1f);
    if (!pip__app.started) pip__app.dt = 0;
    pip__app.started = true;
    pip__app.last_tick = now;
    pip__app.time += pip__app.dt;
    pip__r3d.time = (float)pip__app.time;
}

bool pip_frame() {
    if (!pip__need_init("pip_frame")) return false;
    if (pip__gpu_recording()) pip__end_frame();
    pip__current = 0;
    pip__update_audio();            // before waiting for the screen, so that it is heard as soon as can be
    pip__start_input_frame();
    for (;;) {
        if (pip__windows[0].close_requested) return false;
        pip__remove_closed_windows();
        if (pip__gpu_begin_frame()) break;
        pip__update_audio(true);
        pip__platform_wait();       // everything is minimised: sleep until something happens
        pip__platform_pump();
    }
    for (pip__scene& scene : pip__r3d.scenes) pip__start_scene_frame(scene);
    pip__tick();
    pip__stream_models(!pip__app.capture.empty());      // when capturing, the same picture every time

    // The captured frame's stats arrive once the GPU has finished it and its slot comes round again.
    if (!pip__app.capture.empty() && pip__gpu_frame_number() == pip__app.capture_frame + PIP__FRAMES) {
        pip_stats s = pip_get_stats();
        pip_log("piplup: frame %llu: %u instances, %u of %u clusters drawn, %u triangles, gpu %.2f ms, cpu %.2f ms, %d errors",
                (unsigned long long)pip__app.capture_frame, s.instances, s.clusters_drawn, s.clusters, s.triangles_drawn,
                s.gpu_ms, s.cpu_ms, pip__report.errors);
        return false;
    }
    return true;
}

float  pip_dt()     { return pip__app.dt; }
double pip_time()   { return pip__app.time; }
int    pip_width()  { int width = 0, height = 0; pip__gpu_window_size(pip__current, &width, &height); return width; }
int    pip_height() { int width = 0, height = 0; pip__gpu_window_size(pip__current, &width, &height); return height; }
void   pip_set_title(const char* title) {
    if (pip__need_init("pip_set_title") && pip__window_in_use("pip_set_title")) pip__platform_set_title(pip__current, title);
}
void   pip_screenshot(const char* path) { if (pip__need_frame("pip_screenshot")) pip__app.screenshots.push_back({ pip__current, path }); }

#endif // PIP_APP_IMPL
