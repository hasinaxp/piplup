// The spinning cubes, on the engine. 1 2 3 = shaded, clusters, normals. Esc quits.
#define PIP_IMPLEMENTATION
#include "../piplup/piplup.h"

int main() {
    pip_init({ .title = "piplup - cubes" });
    pip_mesh cube   = pip_gen_cube(v3(0.84f, 0.84f, 0.84f));
    pip_mesh ball   = pip_gen_sphere(0.7f);
    pip_mesh ground = pip_gen_plane(200, 200);
    pip_material plastic = pip_make_material({ .roughness = 0.35f });
    pip_material floor   = pip_make_material({ .color = pip_rgba(120, 125, 130), .roughness = 0.9f });
    pip_material gold    = pip_make_material({ .color = pip_rgba(255, 200, 90), .metallic = 1, .roughness = 0.2f });
    pip_material chrome  = pip_make_material({ .color = pip_rgba(235, 235, 240), .metallic = 1, .roughness = 0.05f });

    while (pip_frame()) {
        if (pip_key_pressed(PIP_KEY_ESC)) pip_quit();
        for (int i = 0; i < 3; i++) if (pip_key_pressed('1' + i)) pip_set_view((pip_view)i);
        float t = (float)pip_time();

        pip_draw({ .mesh = ground, .material = floor });
        pip_draw({ .mesh = ball, .material = gold,   .transform = mat4_translate(-4.2f, 0.7f, 0) });
        pip_draw({ .mesh = ball, .material = chrome, .transform = mat4_translate( 4.2f, 0.7f, 0) });
        for (int i = 0; i < 27; i++) {
            vec3 cell = v3((float)(i % 3 - 1), (float)(i / 3 % 3 - 1), (float)(i / 9 - 1));
            mat4 place = mat4_translate(cell.x * 1.9f, cell.y * 1.9f + 2.8f, cell.z * 1.9f);
            mat4 spin  = mat4_rotate(v3add(cell, v3(0.3f, 1.5f, 0.2f)), t + i * 0.4f);
            pip_draw({ .mesh = cube, .material = plastic, .transform = mat4_mul(place, spin),
                       .tint = pip_rgba((int)(150 + cell.x * 95), (int)(150 + cell.y * 95), (int)(150 + cell.z * 95)) });
        }
        pip_add_light({ .position = v3(cosf(t) * 4, 1, sinf(t) * 4), .radius = 8, .color = v3(20, 8, 2) });

        float orbit = t * 0.25f;
        pip_render(pip_look_at(v3(sinf(orbit) * 10, 5.5f, cosf(orbit) * 10), v3(0, 2.4f, 0)));
    }
    return pip_shutdown();
}
