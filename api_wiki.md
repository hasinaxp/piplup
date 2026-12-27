# piplup API

Everything a game can call, by task. The headers say the same with more of the why: each module in `piplup/` starts with
its API. `piplup/piplup.h` has the rules, the error behaviour and how drawing works.

- [Start](#start) · [Rules](#rules) · [Windows and time](#windows-and-time) · [Input](#input) · [Maths](#maths)
- [Meshes](#meshes) · [Materials](#materials) · [Textures and images](#textures-and-images) · [Models](#models) · [Your own shaders](#your-own-shaders)
- [Drawing 3D](#drawing-3d) · [Camera](#camera) · [Lights](#lights) · [Environment](#environment) · [Colour grading](#colour-grading) · [Particles](#particles)
- [2D and text](#2d-and-text) · [Drawing into a texture](#drawing-into-a-texture) · [Sound](#sound)
- [Measuring and debugging](#measuring-and-debugging) · [Environment variables](#environment-variables) · [Limits](#limits)

## Start

```cpp
#define PIP_IMPLEMENTATION          // in exactly ONE .cpp; other files just include it
#include "piplup/piplup.h"

int main() {
    pip_init({ .title = "my game" });
    pip_mesh     cube = pip_gen_cube(v3(1, 1, 1));
    pip_material red  = pip_make_material({ .color = pip_rgba(220, 50, 40), .roughness = 0.3f });
    while (pip_frame()) {
        pip_draw({ .mesh = cube, .material = red, .transform = mat4_rotate(v3(0, 1, 0), (float)pip_time()) });
        pip_render(pip_look_at(v3(2, 2, 4), v3(0, 0, 0)));
        pip_draw_text("hello", 20, 20, 32, PIP_WHITE);
    }
    return pip_shutdown();
}
```

Copy the `piplup/` folder into your project and build with Visual Studio 2022 and the Vulkan SDK:

```
cl /std:c++20 /O2 /EHsc /I"%VULKAN_SDK%\Include" game.cpp /link /LIBPATH:"%VULKAN_SDK%\Lib"
```

`build.bat` builds the shaders, the examples and the checks. The examples: `cubes` (the smallest), `showcase`, `nature` (a
large landscape), `stress` (speed), `sounds`.

## Rules

- **Space:** Y is up, right-handed, 1 unit = 1 metre, angles are radians, matrices are column-major.
- **Triangles** are counter-clockwise seen from outside.
- **Frame:** queue draws and lights, then call `pip_render` once. It draws the queue and empties it. 2D always lands on top.
- **Loading:** make meshes, materials, textures and sounds before the loop, and `pip_free_*` what a level no longer needs. You
  can free at any time, even something queued this frame.
- **Structs as arguments:** name the fields you want, in the order they are declared. The rest have defaults.
- **Handles** (`pip_mesh`, `pip_sound`...) are small numbers with a type; copy them freely. `{}` is invalid, except for three
  that mean something: the main window, the default font, no texture. Using something freed is an error, never something else.
- **Thread:** call everything from the main thread.
- **Mistakes never crash.** They print `piplup error: <what, and how to fix it>` once, skip the call, and make `pip_shutdown`
  return 1. Only when Vulkan itself fails does the program end by itself.

Names: `pip_load_x` reads a file, `pip_make_x` takes a description or data, `pip_gen_x` computes a shape, `pip_set_x`
changes, `pip_free_x` frees. `pip_env()` and `pip_audio()` give settings to edit in place.

## Windows and time

```c
void   pip_init(const pip_config& config = {});
bool   pip_frame();                 // shows the last frame, starts the next; false when it's time to quit
int    pip_shutdown();              // call last; use what it returns as the exit code
void   pip_quit();                  // makes the next pip_frame return false
float  pip_dt();                    // seconds since the previous frame, at most 0.1
double pip_time();                  // seconds since the first frame
int    pip_width();                 // of the window in use, in pixels
int    pip_height();
void   pip_set_title(const char* title);
void   pip_set_fullscreen(bool on);
bool   pip_fullscreen();
void   pip_screenshot(const char* png_path);        // saves this frame when it is shown
```

| `pip_config` | default | |
|---|---|---|
| `title` | `"piplup"` | |
| `width`, `height` | 1280, 720 | of the drawing area |
| `vsync` | true | |
| `fullscreen` | false | |
| `cache` | a folder of the user's own | where levels of detail and compressed textures are kept; `""` = nowhere |

More windows share all meshes, materials, textures, fonts and the environment. Input and drawing go to the window in use, and
`pip_frame` goes back to the main one. Closing the main window ends the program.

```c
pip_window pip_open_window(const pip_config& config);
void       pip_use_window(pip_window window);
bool       pip_window_open(pip_window window);      // false once the user has closed it
void       pip_close_window(pip_window window);     // at the next pip_frame
```

```cpp
pip_window map = pip_open_window({ .title = "map", .width = 400, .height = 400 });
while (pip_frame()) {
    pip_draw({ .mesh = mesh });
    pip_render(camera);
    if (pip_window_open(map)) {
        pip_use_window(map);
        pip_draw({ .mesh = mesh });
        pip_render(camera);
    }
}
```

## Input

```c
bool  pip_key_down(int key);        // held
bool  pip_key_pressed(int key);     // went down this frame
bool  pip_key_released(int key);    // went up this frame
vec2  pip_mouse_position();         // pixels from the top-left
vec2  pip_mouse_delta();            // movement since the last frame
float pip_mouse_wheel();            // notches this frame, positive = away from you
void  pip_capture_mouse(bool on);   // for looking around: hides the pointer and keeps it in the window
bool  pip_mouse_captured();
```

Keys are upper-case characters (`'W'`, `'1'`) or `PIP_KEY_` followed by `BACKSPACE TAB ENTER SHIFT CTRL ALT ESC SPACE LEFT UP
RIGHT DOWN F1` (F2 is `PIP_KEY_F1 + 1`). Mouse buttons work like keys: `PIP_MOUSE_LEFT`, `PIP_MOUSE_RIGHT`,
`PIP_MOUSE_MIDDLE`. There are no gamepads yet.

## Maths

Types: `vec2`, `vec3`, `vec4`, `quat` (a rotation), `mat4`. Constant: `PIP_PI`.

| | |
|---|---|
| Make vectors | `v3(x, y, z)`, `v4(x, y, z, w)`; a `vec2` is `{ x, y }` |
| Vectors | `v3add`, `v3sub`, `v3scale(a, s)`, `v3dot`, `v3cross`, `v3len`, `v3norm`, `v3lerp(a, b, t)` |
| Make matrices | `mat4_identity()`, `mat4_translate(x, y, z)`, `mat4_scale(x, y, z)`, `mat4_rotate(axis, radians)`, `mat4_from_trs(move, turn, scale)` |
| Use matrices | `mat4_mul(a, b)` applies b first; `mat4_point(m, p)`; `mat4_unpoint(m, p)` goes back |
| Rotations | `quat_norm`, `quat_slerp(a, b, t)`, `quat_rotate(q, v)`, `quat_between(a, b)` turns direction a into b |

## Meshes

```c
pip_mesh pip_gen_cube(vec3 size);
pip_mesh pip_gen_sphere(float radius, int rings = 32, int segments = 64);
pip_mesh pip_gen_plane(float width, float depth);               // flat on the ground, facing up
pip_mesh pip_make_mesh(const pip_mesh_desc& desc);              // {} and says why on bad input
void     pip_update_mesh(pip_mesh mesh, const pip_mesh_desc& desc);                                  // a new shape
void     pip_move_vertices(pip_mesh mesh, const pip_vertex* vertices, uint32_t vertex_count);        // same triangles
void     pip_free_mesh(pip_mesh mesh);
```

A `pip_vertex` is `{ position, normal, uv }`. `pip_mesh_desc` has `vertices, vertex_count, indices, index_count` (copied; three
indices per triangle) and `changing`.

Levels of detail are made by themselves, about 2 seconds per million triangles the first time and then from the cache. A
mesh with `.changing = true` skips them and is quick to make: for digging, cloth, water. Updating costs about 0.35 ms per
1000 triangles and moving 0.15 ms per 1000 vertices, so cut large changing things into pieces.

```cpp
pip_vertex corners[] = { { v3(0, 0, 0), v3(0, 0, 1), { 0, 0 } }, { v3(1, 0, 0), v3(0, 0, 1), { 1, 0 } }, { v3(0, 1, 0), v3(0, 0, 1), { 0, 1 } } };
uint32_t   order[]   = { 0, 1, 2 };
pip_mesh   flag      = pip_make_mesh({ .vertices = corners, .vertex_count = 3, .indices = order, .index_count = 3, .changing = true });
corners[2].position.z = sinf((float)pip_time());        // every frame
pip_move_vertices(flag, corners, 3);
```

## Materials

```c
pip_material pip_make_material(const pip_material_desc& desc = {});
void         pip_set_material(pip_material material, const pip_material_desc& desc);     // change it, any frame
void         pip_free_material(pip_material material);                                   // its textures stay
```

| `pip_material_desc`, in order | default | |
|---|---|---|
| `color` | white | alpha below 255 = see-through, like glass |
| `see_through` | false | set it when the texture has the alpha |
| `metallic` | 0 | 1 = bare metal |
| `roughness` | 0.6 | 0 = mirror, 1 = chalk |
| `specular` | 1 | how much non-metals shine; near 0 for grass and fur |
| `emissive` | 0 | linear light given off; may exceed 1 |
| `texture` | none | multiplies `color` |
| `uv_scale` | 1, 1 | how often textures repeat |
| `normal_map`, `normal_strength` | none, 1 | glTF style; load with `.linear = true` |
| `surface_map` | none | green = roughness, blue = metallic; load with `.linear = true` |
| `occlusion` | 0 | how much the red of `surface_map` darkens creases |
| `emissive_map` | none | multiplies `emissive`, so set that too |
| `alpha_cutoff` | 0 | above 0: holes where the texture's alpha is lower. For leaves, fences, hair |
| `translucency` | 0 | sun shining through leaves and cloth |
| `two_sided` | false | also draws back faces |
| `mirror` | false | level and flat, like a lake: reflects the scene. See `mirror_height` |
| `casts_shadow`, `in_reflections` | true | turn off for small distant clutter |
| `shader`, `reach`, `params[2]`, `extra_map` | | for [your own shaders](#your-own-shaders) |

Colours (`pip_color`, `pip_rgba(r, g, b, a = 255)`, `PIP_WHITE`) are sRGB, as in any design tool. Light and `emissive` are
linear `vec3`.

## Textures and images

```c
pip_texture pip_load_texture(const char* png_path, const pip_texture_options& options = {});    // {} on failure
pip_texture pip_make_texture(const void* rgba, int width, int height, const pip_texture_options& options = {});
void        pip_free_texture(pip_texture texture);      // materials that use it go on without it
pip_image   pip_load_image(const char* png_path);       // only the pixels, for your own use
pip_image   pip_load_image_memory(const void* png, size_t size);
void        pip_free_image(pip_image& image);
bool        pip_save_image(const char* png_path, const void* pixels, int width, int height, int channels = 4);
```

A `pip_texture` has `.width` and `.height`; a `pip_image` has those and `.pixels` (RGBA, top row first).

`pip_texture_options`: `pixelated` (hard edges, for pixel art), `clamp` (no repeating), `linear` (data, not colours: normal and
surface maps), `compress` (BC7: a quarter of the memory, for photos and painted surfaces from 512 pixels).

## Models

glTF: `.glb`, or `.gltf` with its `.bin`. With materials, bones and animation clips; textures must be PNG.

```c
pip_model pip_load_model(const char* glb_path, const pip_model_options& options = {});
bool      pip_model_ready(pip_model model);                  // false while it loads in the background
void      pip_free_model(pip_model model);                   // and its meshes, materials and textures
void      pip_draw_model(const pip_draw_model_desc& draw);
int       pip_find_clip(pip_model model, const char* name);  // -1, and lists the names there are, when there is none
float     pip_clip_length(pip_model model, int clip);        // seconds
int       pip_find_joint(pip_model model, const char* name);
mat4      pip_joint_transform(const pip_draw_model_desc& draw, int joint);      // for a sword in a hand
int       pip_model_material_count(pip_model model);
pip_material_desc pip_get_model_material(pip_model model, int number);
void      pip_set_model_material(pip_model model, int number, const pip_material_desc& desc);
void      pip_plant_feet(pip_draw_model_desc& draw, pip_limb* feet, int count, float dt,
                         float (*ground)(float x, float z, void* user), void* user = nullptr);
```

`pip_model_options`: `background` (returns at once; the model draws nothing until it is ready) and `compress` (its textures).

Nothing plays by itself: each draw says which moment of which clip to show. To change clips smoothly keep the old one in
`before` and take `fade` from 0 to 1.

```cpp
pip_model fox  = pip_load_model("examples/assets/fox.glb");
int       walk = pip_find_clip(fox, "Walk"), run = pip_find_clip(fox, "Run");
float     time = (float)pip_time();
pip_draw_model({ .model = fox, .now = { run, time }, .before = { walk, time }, .fade = 0.5f });      // half walking, half running
```

| `pip_draw_model_desc`, in order | |
|---|---|
| `model`, `transform`, `tint` | |
| `now`, `before` | `pip_moment`: `clip`, `time` in seconds, `loop` (true) |
| `fade` | 1 = all of `now` |
| `limbs`, `limb_count` | inverse kinematics, after the animation |
| `custom` | for your own shader |

A `pip_limb` bends an arm or leg so that its end reaches a point: `hinge` (elbow or knee), `tip` (hand or foot), `target` (in
the world), `weight`. `pip_plant_feet` works out the targets for walking on uneven ground: keep one limb per foot between
frames and call it before `pip_draw_model`.

## Your own shaders

```c
pip_shader pip_load_shader(const char* glsl_path);      // {} and says why on failure; at most 15 at a time
void       pip_free_shader(pip_shader shader);          // its materials go back to the usual look
```

Write any of three GLSL functions; the engine still does textures, shadows, fog, reflections and bones.

```glsl
// toon.glsl
vec3 lighting(Surface s, vec3 to_light, vec3 arrives) {     // what comes back of one light; shadow is already in `arrives`
    return s.color * arrives * step(0.2, dot(s.normal, to_light)) / 3.14;
}
void surface(inout Surface s) { s.roughness = 0.9; }        // changes colour, normal, roughness, alpha...
void vertex(inout Point p) { p.position.y += sin(scene.time + p.position.x) * 0.1; }     // moves vertices; the material needs .reach
```

```cpp
pip_shader   toon = pip_load_shader("shaders/toon.glsl");
pip_material skin = pip_make_material({ .color = pip_rgba(240, 180, 150), .shader = toon, .reach = 0.1f, .params = { v4(1, 0, 0, 0) } });
pip_draw({ .mesh = mesh, .material = skin, .custom = v4(0.5f, 0, 0, 0) });
```

- `Surface`, given: `position, view, distance, uv, params, custom, extra_map`. Yours to change: `color, normal, alpha, opacity,
  metallic, roughness, specular, occlusion, translucency, emissive`.
- `Point`: `position, normal, uv, params, custom`.
- Also there: `scene.time`, `scene.to_sun`, `sky(direction)`, `picture(s.extra_map, uv)`, and `behind()`: metres of water below a
  see-through surface.
- For holes set `.alpha_cutoff` and lower `s.alpha`; do not use `discard`.
- In a file with a `vertex` function, put what exists only per pixel (`dFdx`, `behind()`...) between `#ifdef PIXEL` and `#endif`.

Compiling needs `glslc` from the Vulkan SDK. The result is saved as `toon.glsl.compiled`; ship that with the game.

## Drawing 3D

```c
void pip_draw(const pip_draw_desc& draw);
void pip_draw_many(pip_mesh mesh, pip_material material, const mat4* transforms, uint32_t count);
void pip_render(const pip_camera& camera);      // once per frame and window, after queueing
```

`pip_draw_desc`: `mesh`, `material` (left out = plain white), `transform`, `tint` (multiplies the colour; alpha below 255 fades the
whole thing out), `custom` (for your own shader).

The cost on the CPU is per draw, never per triangle. See-through things are sorted by their middle, so cut up large ones that
overlap.

## Camera

`pip_camera`: `position`, `direction`, `up`, `fovy` (60 degrees), `near_plane` (0.05; there is no far plane), and `orthographic`:
above 0 there is no perspective, and that many metres fit in the height of the picture.

```c
pip_camera pip_look_at(vec3 position, vec3 target);
vec3       pip_world_to_screen(const pip_camera& camera, vec3 point);     // x, y in pixels; z below 0 = behind the camera
pip_ray    pip_screen_to_ray(const pip_camera& camera, vec2 pixel);       // .origin, .direction: for picking with the mouse
```

```cpp
pip_ray ray = pip_screen_to_ray(camera, pip_mouse_position());
if (ray.direction.y < 0) {                                              // where the pointer touches the ground
    vec3 spot = v3add(ray.origin, v3scale(ray.direction, -ray.origin.y / ray.direction.y));
    pip_draw({ .mesh = mesh, .transform = mat4_translate(spot.x, 0, spot.z) });
}
```

## Lights

```c
void pip_add_light(const pip_light& light);     // every frame, before pip_render; up to 1024
```

| `pip_light`, in order | default | |
|---|---|---|
| `position` | | |
| `radius` | 10 | metres; exactly no light beyond this |
| `color` | 10, 10, 10 | linear, intensity included |
| `direction` | none | set = a spotlight |
| `angle` | 0.8 | of the spotlight, from edge to edge |
| `softness` | 0.3 | how much of the spot is soft edge |
| `shadows` | false | 16 spotlights or 10 bulbs at once, nearest first |

## Environment

`pip_environment& pip_env()` is shared by all windows; edit it in place.

| | default | |
|---|---|---|
| `to_sun`, `sun_color` | | the direction to the sun, and its linear light |
| `sky_zenith`, `sky_horizon`, `sky_ground` | | linear colours of the sky |
| `exposure` | 0.9 | |
| `grade` | nothing | see below |
| `bloom` | 0 | 0.05 is natural, 0.2 strong |
| `lod_error` | 1 | pixels that simplified meshes may be off by; 0 = full detail, 2 = faster |
| `occlusion_radius` | 0 | darkens creases, reaching this many metres; 0.5 to 2 for rooms |
| `bounce_distance` | 0 | global illumination in a box this many metres to each side of the camera; 10 to 20 for rooms. Needs ray tracing, others ignore it |
| `shadow_distance` | 0 | metres that get sun shadows; shorter = sharper |
| `fog_density`, `fog_height` | 0, 400 | per metre at y = 0; 0.0001 is clear mountain air, 0.01 mist |
| `clouds` | 0 | share of the sky covered |
| `mirror_height` | 0 | the height at which `.mirror` materials lie |

```cpp
pip_env().shadow_distance  = 80;
pip_env().occlusion_radius = 1;
pip_env().bloom            = 0.05f;
```

## Colour grading

`pip_env().grade` is a `pip_grade` with `warmth`, `magenta` (-1 to 1), `contrast`, `saturation`, the three wheels `shadows`, `midtones`, `highlights`,
and `lut`.

```c
bool        pip_save_neutral_lut(const char* png_path);
pip_texture pip_load_lut(const char* png_path);
```

To grade in a painting program: take a screenshot, change its colours until you like them, make the same changes to the
neutral LUT, and load that into `grade.lut`. Only changes that treat every pixel alike carry over.

## Particles

```c
pip_emitter pip_make_emitter(const pip_emitter_desc& desc);
void        pip_update_emitter(pip_emitter emitter, vec3 position, float dt, bool on = true);    // once a frame
void        pip_emit(pip_emitter emitter, vec3 position, int count);        // at once: an explosion
void        pip_draw_emitter(pip_emitter emitter);                          // once per window, before pip_render
int         pip_particle_count(pip_emitter emitter);                        // 0 = all gone
void        pip_free_emitter(pip_emitter emitter);
```

```cpp
pip_emitter smoke = pip_make_emitter({ .rate = 20, .life = 4, .velocity = v3(0, 1, 0), .size = 0.3f, .end_size = 1.5f });
pip_update_emitter(smoke, v3(0, 2, 0), pip_dt());
pip_draw_emitter(smoke);
```

`pip_emitter_desc`, in order: `texture`, `rate`, `life`, `radius`, `velocity`, `spread`, `pull` (gravity: `{ 0, -9.8f, 0 }`), `drag`,
`size`, `end_size`, `spin`, `variety`, `color`, `end_color`, `brightness` (fire: 5 to 50), `additive` (fire, magic), `lit`, `most`.

## 2D and text

Pixels from the top-left, y down. Later calls cover earlier ones.

```c
void     pip_draw_rect(pip_rect rect, pip_color color, const pip_rect_style& style = {});
void     pip_draw_circle(vec2 center, float radius, pip_color color, float thickness = 0);
void     pip_draw_line(vec2 a, vec2 b, float thickness, pip_color color);
void     pip_draw_image(pip_texture texture, pip_rect rect, const pip_image_style& style = {});
void     pip_draw_text(const char* text, float x, float y, float size, pip_color color, pip_font font = {});
void     pip_draw_textf(float x, float y, float size, pip_color color, const char* format, ...);     // like printf
vec2     pip_measure_text(const char* text, float size, pip_font font = {});
pip_font pip_load_font(const char* path);       // .ttf or .ttc
```

`pip_rect` is `{ x, y, w, h }`. `pip_rect_style`: `radius` (rounded corners), `thickness` (only an outline), `rotation`.
`pip_image_style`: `source` (part of the texture, in pixels), `tint`, `radius`, `rotation`.

Text is UTF-8. Letters are placed one by one, so scripts that join or reorder them (Bengali, Hindi, Arabic) come out wrong.

```cpp
pip_draw_rect({ 20, 20, 200, 60 }, pip_rgba(0, 0, 0, 160), { .radius = 12 });
pip_draw_textf(36, 34, 28, PIP_WHITE, "%.1f ms", pip_get_stats().gpu_ms);
```

## Drawing into a texture

```c
pip_window  pip_open_offscreen(int width, int height, bool transparent = false);
pip_texture pip_window_texture(pip_window window);
```

A window that is a texture: for minimaps, security cameras, portals, pictures of items. Draw to it like to any other, before the
window that shows it. `transparent`: no sky, so only what is drawn covers what is behind. Close it with `pip_close_window`.

```cpp
pip_window minimap = pip_open_offscreen(256, 256);
while (pip_frame()) {
    pip_use_window(minimap);
    pip_draw({ .mesh = mesh });
    pip_render({ .position = v3(0, 50, 0), .direction = v3(0, -1, 0), .up = v3(0, 0, -1), .orthographic = 40 });
    pip_use_window({});
    pip_draw({ .mesh = mesh });
    pip_render(camera);
    pip_draw_image(pip_window_texture(minimap), { 20, 20, 256, 256 }, { .radius = 128 });
}
```

## Sound

```c
pip_sound pip_load_sound(const char* wav_path);     // {} and says why on failure
pip_sound pip_make_sound(const float* samples, int frames, int channels = 1, int rate = 48000);     // -1 to 1; copied
float     pip_sound_length(pip_sound sound);        // seconds, at pitch 1
void      pip_free_sound(pip_sound sound);          // where it still plays it stops
pip_voice pip_play(const pip_play_desc& desc);
void      pip_set_voice(pip_voice voice, const pip_play_desc& desc);        // everything but the sound can change
void      pip_stop(pip_voice voice, float fade = 0);                        // seconds to fade out
bool      pip_playing(pip_voice voice);             // false once it has ended or was stopped
pip_audio_settings& pip_audio();
```

| `pip_play_desc`, in order | default | |
|---|---|---|
| `sound` | | |
| `volume` | 1 | |
| `pitch` | 1 | also the speed: 2 = an octave higher and twice as fast |
| `pan` | 0 | -1 left, 1 right; only without a radius |
| `muffle` | 0 | 0 clear, 1 only a rumble: through a wall, under water |
| `loop`, `paused` | false | |
| `fade` | 0 | seconds to fade in |
| `group` | 0 | 0 to 7 |
| `radius` | 0 | above 0: comes from `position`, and is silent beyond this many metres |
| `position`, `velocity` | | the velocity bends the pitch as things pass (Doppler) |
| `size` | 1 | metres; this close it is at full volume, twice as far at half |

`pip_play` needs no cleaning up. Keep the `pip_voice` only for what you want to change or stop; when it has ended, the calls on it
do nothing.

```cpp
enum { EFFECTS, MUSIC };                                                // your own names for the groups
pip_sound step = pip_load_sound("assets/step.wav"), hum = pip_load_sound("assets/engine.wav");
pip_play({ .sound = step, .volume = 0.5f });                            // straight to the ears
pip_play({ .sound = step, .radius = 30, .position = v3(4, 0, -2) });    // from a place in the world

pip_play_desc engine = { .sound = hum, .loop = true, .group = EFFECTS, .radius = 80 };
pip_voice     voice  = pip_play(engine);
while (pip_frame()) {
    pip_audio().listener = { camera.position, camera.direction };       // where the ears are
    pip_audio().groups[MUSIC].volume = 0.3f;                            // a slider in the options
    engine.pitch = 0.5f + (float)pip_time() * 0.01f;
    pip_set_voice(voice, engine);
}
```

`pip_audio()` has `volume` (of everything), `listener` (a `pip_listener`: `position`, `direction`, `up`, `velocity`) and `groups[8]`, each a `pip_sound_group` with `volume`,
`pitch`, `muffle` and `paused`. To pause the game but not the menu, pause the group of the game.

- WAV files only, mono or stereo, 8 to 32 bits or float, any sample rate. They stay in memory: a minute of stereo takes 11 MB.
- Up to 1024 voices; the 128 loudest are heard, the others go on in silence.
- What you change takes effect at the next `pip_frame`, over 10 ms, so nothing clicks. A limiter keeps many loud sounds from
  crackling.
- Sound goes on while the game loads, and waits while all windows are minimised. It follows the default device of Windows.

## Measuring and debugging

```c
pip_stats pip_get_stats();                  // of the window in use
void      pip_set_view(pip_view view);      // PIP_VIEW_SHADED, PIP_VIEW_CLUSTERS, PIP_VIEW_NORMALS
void      pip_set_culling(bool enabled);    // the picture must look the same either way
void      pip_log(const char* format, ...); // to stderr, with a newline
int       pip_error_count();
```

`pip_stats`: `instances`, `clusters`, `clusters_drawn`, `triangles_drawn`, `shadow_triangles`, `mirror_triangles`, `gpu_ms` (and where it
went: `cull_ms`, `bounce_ms`, `shadow_ms`, `mirror_ms`, `scene_ms`), `cpu_ms`. Counts are from two frames ago.

## Environment variables

For scripts, CI and coding agents; no code needed.

| | |
|---|---|
| `PIP_CAPTURE=shot.png` | nothing on screen; time steps by 1/60 s; saves one frame, prints its stats, quits. Turns validation on |
| `PIP_CAPTURE_FRAME=60` | which frame to save |
| `PIP_CAPTURE_SOUND=a.wav` | with `PIP_CAPTURE`: also saves all that would have been heard up to then |
| `PIP_VALIDATE=1` or `0` | Vulkan validation on or off; its messages count as errors |
| `PIP_CACHE=0` or a folder | keep nothing on disk, or keep it there |
| `PIP_GPU=intel` | use the GPU whose name contains this |

## Limits

Windows only so far. Not there yet:

- **Graphics:** reflections on curved things, JPEG textures, morph targets, reloading shaders while the game runs. Global
  illumination ignores animated models as blockers.
- **Sound:** compressed files (OGG, MP3), streaming long music from disk, reverb, walls that block sound by themselves, hearing
  above, below and behind (HRTF), surround speakers.
- **Input:** gamepads.

At most: 1024 lights, 15 shaders of your own, 4096 textures, 1024 voices, one mirror height per window.
