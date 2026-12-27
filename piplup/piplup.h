// piplup - a header-only, GPU-driven graphics engine, with sound. Vulkan 1.3, C++20. Runs on Windows;
// Linux and Android need only a platform file (see platform/platform.hpp).
//
//   #define PIP_IMPLEMENTATION          // in exactly ONE .cpp; other files just include it
//   #include "piplup/piplup.h"
//
//   int main() {
//       pip_init({ .title = "my game" });
//       pip_mesh     cube = pip_gen_cube(v3(1, 1, 1));
//       pip_material red  = pip_make_material({ .color = pip_rgba(220, 50, 40), .roughness = 0.3f });
//       while (pip_frame()) {
//           pip_draw({ .mesh = cube, .material = red, .transform = mat4_rotate(v3(0, 1, 0), (float)pip_time()) });
//           pip_render(pip_look_at(v3(2, 2, 4), v3(0, 0, 0)));
//           pip_draw_text("hello", 20, 20, 32, PIP_WHITE);
//       }
//       return pip_shutdown();
//   }
//
// Copy this whole folder into a project to use it. Build (see build.bat):
//   cl /std:c++20 /O2 /EHsc /I"%VULKAN_SDK%\Include" game.cpp /link /LIBPATH:"%VULKAN_SDK%\Lib"
//
// RULES
//   Y is up, right-handed, 1 unit = 1 metre, angles are radians, matrices are column-major.
//   Triangles are counter-clockwise seen from outside; back faces are not drawn.
//   Load meshes and materials once, before the loop; pip_free_ what a level no longer needs. A mesh that changes as the
//   game goes on is made with .changing = true: see pip_update_mesh and pip_move_vertices. Queue draws and lights every frame,
//   then call pip_render once: it draws everything queued and empties the queue.
//   2D calls (pip_draw_rect, _circle, _line, _image, _text) go on top, in pixels, y down.
//   Struct arguments: name the fields you want, in declaration order; the rest have defaults.
//   A camera with .orthographic above 0 has no perspective. pip_world_to_screen and pip_screen_to_ray go between the
//   world and pixels. pip_capture_mouse is for looking around, pip_set_fullscreen for the whole screen.
//   pip_env().occlusion_radius darkens creases; .bounce_distance is global illumination (GPUs with ray tracing).
//   pip_open_offscreen makes a window that is a texture: minimaps, portals, pictures of items (core/app.hpp).
//   A material can have a shader of your own: see core/shader.hpp.
//   pip_play makes a sound heard, from a place in the world or straight to the ears (audio/audio.hpp).
//   Handles are typed, and a zero handle ({}) is invalid, but for three that mean something: the main window, the default
//   font, no texture. Call everything from the main thread.
//
// ERRORS
//   Misuse never crashes. It prints "piplup error: <what, and how to fix it>" to stderr (each
//   message once), skips the call, and makes pip_shutdown return 1. If Vulkan itself fails,
//   the reason is printed and the program exits with code 1.
//
// SEEING WHAT YOU MADE (scripts, CI, coding agents) - environment variables, no code needed:
//   PIP_CAPTURE=shot.png     nothing on screen; time steps by exactly 1/60 s; saves one frame of
//                            the main window, prints its stats, then quits. Turns validation on.
//   PIP_CAPTURE_FRAME=60     which frame to save (default 60, so pip_time() is 1.0)
//   PIP_CAPTURE_SOUND=a.wav  with PIP_CAPTURE: also saves all that would have been heard up to then
//   PIP_VALIDATE=1 / 0       force Vulkan validation on / off; its messages count as errors
//   PIP_CACHE=0 or a folder  keep nothing on disk, or keep it there
//   PIP_GPU=intel            use the GPU whose name contains this (default: a discrete one)
//
// HOW IT DRAWS
//   Meshes are cut into clusters of up to 128 triangles. A compute shader tests every cluster of
//   every instance against the view and drops those outside it or facing away, and writes
//   one indexed draw command for each that is left. The CPU cost is per instance, never per triangle.
//
//   Every mesh gets levels of detail by itself when it is made (core/mesh.hpp, pip__add_lods), and each cluster picks
//   its own, so a large mesh is fine nearby and coarse far away. pip_env().lod_error is how many pixels that may be
//   off by. So load models as detailed as they come. Loose leaves and grass get fewer with distance, and those left get wider.
//   Many thousands of dense plants are still faster with coarser versions of your own far away, as in examples/nature.cpp:
//   every cluster of every one is tested each frame.
//   Making the levels takes about 2 seconds per million triangles, but only the first time: the result is kept on disk
//   (pip_config.cache). pip_load_model can also work in the background, while a loading screen or the game goes on.
//
//   In scenes of 8192 clusters or more, those hidden behind something else are dropped too. This is found in two
//   rounds, against the depth of the last frame and then of this one, so nothing is missing when things move or
//   the camera jumps. Walls, hills and houses hide a lot, grass and leaves little. Not yet for shadows and mirrors.
//
//   With pip_env().shadow_distance above 0 the same culling runs four more times from the sun, once per
//   shadow cascade. A .mirror material adds one more run, from the camera mirrored below it,
//   limited to the part of the screen where the mirrors are: keep .mirror meshes no bigger than the water.
//   pip_get_stats() says how long the GPU spent on each: cull_ms, shadow_ms, mirror_ms, scene_ms.
//   pip_env() also has fog, clouds, and colour grading and bloom.
//
//   Solid things come first, then the sky, then all that is see-through, sorted from far to near by the middle of each
//   mesh or cloud of particles: cut up see-through things that are large and overlap. The picture stays in linear light
//   until the end, where shaders/grade.frag tone maps and grades it.
//
// NOT HERE YET: reflections on curved things, JPEG textures, morph targets; for sound see audio/audio.hpp.
//
// MODULES, low to high. Each starts with its API; the code follows under PIP_IMPLEMENTATION.
//   core/math.hpp          vectors, matrices
//   core/base.hpp          colours, pip_log, errors
//   platform/platform.hpp  windows, keyboard, mouse; what a new system must implement
//   platform/win32.hpp       ...on Windows
//   loader/png_loader.hpp  pip_load_image
//   loader/png_writer.hpp  pip_save_image
//   core/font.hpp          pip_load_font
//   core/cache.hpp         keeps slow results on disk
//   backend/backend.hpp    the small GPU interface the modules below are written against
//   backend/vulkan.hpp       ...on Vulkan
//   loader/bc7.hpp         texture compression
//   core/texture.hpp       pip_load_texture, pip_make_texture
//   core/shader.hpp        looks of your own, in GLSL: pip_load_shader
//   core/simplify.hpp      fewer triangles for the levels of detail
//   core/mesh.hpp          meshes, materials
//   core/renderer.hpp      3D: pip_draw, lights, cameras, environment, pip_render, stats
//   loader/json.hpp, loader/gltf_loader.hpp    what core/model.hpp reads files with
//   core/model.hpp         glTF models with bones and animation, inverse kinematics: pip_load_model, pip_draw_model
//   core/particles.hpp     smoke, fire, sparks: pip_make_emitter, pip_draw_emitter
//   core/draw2d.hpp        2D: shapes, images, text
//   audio/audio.hpp        sound: pip_load_sound, pip_play, pip_audio
//   audio/mixer.hpp          ...adds it all up
//   audio/wasapi.hpp         ...on Windows
//   audio/wav_loader.hpp     ...reads and writes files
//   core/app.hpp           pip_init, pip_frame, time, multiple windows, screenshots
//   shaders/               GLSL; build.bat turns it into shaders/shaders.hpp

#if defined(_MSVC_LANG) ? _MSVC_LANG < 202002L : __cplusplus < 202002L
#error "piplup needs C++20: compile with /std:c++20"
#endif

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4996)   // getenv is fine here
#endif
#include "core/math.hpp"
#include "core/base.hpp"
#include "platform/platform.hpp"
#if defined(_WIN32)
#include "platform/win32.hpp"
#else
#error "piplup has no platform layer for this system yet: see platform/platform.hpp for what to write"
#endif
#include "loader/png_loader.hpp"
#include "loader/png_writer.hpp"
#include "core/font.hpp"
#include "core/cache.hpp"
#include "loader/bc7.hpp"
#include "backend/backend.hpp"
#include "backend/vulkan.hpp"
#include "core/texture.hpp"
#include "core/shader.hpp"
#include "core/mesh.hpp"
#include "core/renderer.hpp"
#include "loader/json.hpp"
#include "loader/gltf_loader.hpp"
#include "core/model.hpp"
#include "core/particles.hpp"
#include "core/draw2d.hpp"
#include "audio/audio.hpp"
#include "core/app.hpp"
#ifdef _MSC_VER
#pragma warning(pop)
#endif
