// piplup - windows, keyboard and mouse, and the interface each operating system implements.
//
// To port piplup, write one file like win32.hpp that defines the pip__platform_ functions below,
// add it to the list in piplup.h, and add its surface type to pip__create_surface in
// backend/vulkan.hpp. Nothing else in piplup may include an operating system header.
#ifndef PIP_PLATFORM_HPP
#define PIP_PLATFORM_HPP
#include "../core/base.hpp"
#include "../core/math.hpp"

struct pip_window { uint32_t id; };     // {} is the main window, the one pip_init opens

struct pip_config {
    const char* title = "piplup";
    int  width  = 1280;                 // drawing area in pixels
    int  height = 720;
    bool vsync  = true;
};

// Keys are upper-case characters ('W', '1') or a PIP_KEY_ / PIP_MOUSE_ constant.
enum {
    PIP_MOUSE_LEFT = 0x01, PIP_MOUSE_RIGHT = 0x02, PIP_MOUSE_MIDDLE = 0x04,
    PIP_KEY_BACKSPACE = 0x08, PIP_KEY_TAB = 0x09, PIP_KEY_ENTER = 0x0D, PIP_KEY_SHIFT = 0x10,
    PIP_KEY_CTRL = 0x11, PIP_KEY_ALT = 0x12, PIP_KEY_ESC = 0x1B, PIP_KEY_SPACE = 0x20,
    PIP_KEY_LEFT = 0x25, PIP_KEY_UP = 0x26, PIP_KEY_RIGHT = 0x27, PIP_KEY_DOWN = 0x28,
    PIP_KEY_F1 = 0x70,      // F2 is PIP_KEY_F1 + 1, and so on
};
// Input of the window in use (see pip_use_window).
bool  pip_key_down(int key);        // held
bool  pip_key_pressed(int key);     // went down this frame
bool  pip_key_released(int key);    // went up this frame
vec2  pip_mouse_position();         // pixels from the top-left
vec2  pip_mouse_delta();            // movement since the last frame
float pip_mouse_wheel();            // notches this frame, positive = away from you

#endif // PIP_PLATFORM_HPP

// ============================================================================
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_PLATFORM_IMPL)
#define PIP_PLATFORM_IMPL

struct pip__window {
    void* native;               // the system's own handle
    bool  open;
    bool  close_requested;      // honoured at the next pip_frame
    bool  shown;
    bool  key_held[256], key_pressed[256], key_released[256];
    vec2  mouse, mouse_previous;
    float wheel;
};
static std::vector<pip__window> pip__windows;       // index = pip_window id; closed ones stay, marked
static uint32_t pip__current;                       // the window in use

// ---- what each platform implements ----
static bool pip__platform_create_window(uint32_t id, const pip_config& config);     // stays hidden; fills .native
static void pip__platform_destroy_window(uint32_t id);
static void pip__platform_show_window(uint32_t id);
static void pip__platform_set_title(uint32_t id, const char* utf8);
static void pip__platform_window_size(uint32_t id, int* width, int* height);        // 0 x 0 while minimised
static void pip__platform_pump();       // hands waiting events to the pip__on_ functions below
static void pip__platform_wait();       // sleeps until there is an event
static bool pip__platform_read_file(const char* utf8_path, std::vector<uint8_t>& data);
static bool pip__platform_write_file(const char* utf8_path, const void* data, size_t size);
static std::vector<std::string> pip__platform_default_fonts();      // .ttf paths, best first

// ---- what a platform calls when things happen ----
static void pip__on_key(uint32_t id, int key, bool down) {
    pip__window& w = pip__windows[id];
    if (key < 0 || key > 255 || w.key_held[key] == down) return;
    w.key_held[key] = down;
    (down ? w.key_pressed : w.key_released)[key] = true;
}
static void pip__on_mouse_move(uint32_t id, float x, float y) { pip__windows[id].mouse = { x, y }; }
static void pip__on_wheel(uint32_t id, float notches) { pip__windows[id].wheel += notches; }
static void pip__on_close(uint32_t id) { pip__windows[id].close_requested = true; }
// The key-ups go to whichever window has focus now, so let go of everything.
static void pip__on_focus_lost(uint32_t id) { for (int key = 0; key < 256; key++) pip__on_key(id, key, false); }

static void pip__start_input_frame() {
    for (pip__window& w : pip__windows) {
        memset(w.key_pressed, 0, sizeof w.key_pressed);
        memset(w.key_released, 0, sizeof w.key_released);
        w.wheel = 0;
        w.mouse_previous = w.mouse;
    }
    pip__platform_pump();
}

static const pip__window& pip__input() {
    static const pip__window nothing = {};
    return pip__current < pip__windows.size() ? pip__windows[pip__current] : nothing;
}
bool  pip_key_down(int key)     { return key >= 0 && key < 256 && pip__input().key_held[key]; }
bool  pip_key_pressed(int key)  { return key >= 0 && key < 256 && pip__input().key_pressed[key]; }
bool  pip_key_released(int key) { return key >= 0 && key < 256 && pip__input().key_released[key]; }
vec2  pip_mouse_position()      { return pip__input().mouse; }
float pip_mouse_wheel()         { return pip__input().wheel; }
vec2  pip_mouse_delta() {
    const pip__window& w = pip__input();
    return { w.mouse.x - w.mouse_previous.x, w.mouse.y - w.mouse_previous.y };
}

#endif // PIP_PLATFORM_IMPL
