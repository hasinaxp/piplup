// Textures, glass, particles, bloom, colour grading, 2D, text and a second window.
// F1 opens or closes the tools window. G goes through the grades, B switches the bloom. Esc quits.
#define PIP_IMPLEMENTATION
#include "../piplup/piplup.h"

static pip_texture make_checker() {
    std::vector<pip_color> pixels(256 * 256);
    for (int y = 0; y < 256; y++)
        for (int x = 0; x < 256; x++) pixels[y * 256 + x] = (x / 32 + y / 32) % 2 ? pip_rgba(225, 220, 205) : pip_rgba(90, 105, 120);
    return pip_make_texture(pixels.data(), 256, 256);
}

int main() {
    pip_init({ .title = "piplup - showcase" });
    pip_texture checker = make_checker();
    pip_mesh ground = pip_gen_plane(60, 60), cube = pip_gen_cube(v3(1.6f, 1.6f, 1.6f)), ball = pip_gen_sphere(1);
    pip_material floor   = pip_make_material({ .roughness = 0.5f, .texture = checker, .uv_scale = { 15, 15 } });
    pip_material crate   = pip_make_material({ .color = pip_rgba(255, 170, 90), .roughness = 0.4f, .texture = checker });
    pip_material gold    = pip_make_material({ .color = pip_rgba(255, 200, 90), .metallic = 1, .roughness = 0.25f });
    pip_material glass   = pip_make_material({ .color = pip_rgba(190, 230, 240, 50), .roughness = 0.05f, .two_sided = true });
    pip_emitter  fire    = pip_make_emitter({ .rate = 90, .life = 0.8f, .radius = 0.18f, .velocity = { 0, 1.2f, 0 }, .spread = 0.25f, .size = 0.42f, .end_size = 0.08f,
                                              .color = pip_rgba(255, 150, 40, 120), .end_color = pip_rgba(255, 40, 5, 0), .brightness = 4, .additive = true, .lit = false });
    pip_emitter  smoke   = pip_make_emitter({ .rate = 25, .life = 3.5f, .radius = 0.12f, .velocity = { 0.25f, 1.1f, 0 }, .spread = 0.15f, .drag = 0.25f, .size = 0.35f, .end_size = 1.6f,
                                              .color = pip_rgba(120, 115, 110, 150), .end_color = pip_rgba(170, 170, 170, 0) });
    const pip_grade grades[] = { {}, { .warmth = 0.5f, .contrast = 1.2f, .saturation = 1.15f, .shadows = { 0, 0.01f, 0.03f } },
                                 { .warmth = -0.6f, .contrast = 1.1f, .saturation = 0.45f, .midtones = { 0.95f, 1, 1.08f } } };
    int grade = 0;
    pip_env().bloom = 0.08f;
    pip_window tools = pip_open_window({ .title = "piplup - tools", .width = 420, .height = 420 });

    float history[120] = {};
    int frame = 0;
    while (pip_frame()) {
        float t = (float)pip_time();
        if (pip_key_pressed(PIP_KEY_ESC)) pip_quit();
        if (pip_key_pressed(PIP_KEY_F1)) {
            if (pip_window_open(tools)) pip_close_window(tools);
            else tools = pip_open_window({ .title = "piplup - tools", .width = 420, .height = 420 });
        }
        if (pip_key_pressed('G')) pip_env().grade = grades[grade = (grade + 1) % 3];
        if (pip_key_pressed('B')) pip_env().bloom = pip_env().bloom > 0 ? 0 : 0.08f;
        pip_update_emitter(fire, v3(0, 0.25f, 2.2f), pip_dt());
        pip_update_emitter(smoke, v3(0, 0.9f, 2.2f), pip_dt());
        auto draw_world = [&] {     // each window queues its own draws
            pip_draw({ .mesh = ground, .material = floor });
            pip_draw({ .mesh = cube, .material = crate, .transform = mat4_mul(mat4_translate(-1.6f, 1.2f, 0), mat4_rotate(v3(0.3f, 1, 0), t * 0.7f)) });
            pip_draw({ .mesh = ball, .material = gold, .transform = mat4_translate(1.6f, 1, 0) });
            pip_draw({ .mesh = ball, .material = glass, .transform = mat4_translate(0.2f, 1, -2.4f) });
            pip_draw_emitter(fire);
            pip_draw_emitter(smoke);
        };

        draw_world();
        pip_render(pip_look_at(v3(sinf(t * 0.2f) * 7, 3.2f, cosf(t * 0.2f) * 7), v3(0, 1, 0)));

        pip_draw_rect({ 24, 24, 400, 176 }, pip_rgba(12, 16, 24, 200), { .radius = 14 });
        pip_draw_rect({ 24, 24, 400, 176 }, pip_rgba(120, 190, 255), { .radius = 14, .thickness = 2 });
        pip_draw_text("piplup", 44, 32, 52, PIP_WHITE);
        pip_draw_text("Sharp at 13 px. Zażółć, naïve, Ελλάδα, Привет", 44, 98, 17, pip_rgba(170, 200, 230));
        pip_stats stats = pip_get_stats();
        pip_draw_textf(44, 124, 20, pip_rgba(255, 210, 120), "%u triangles\n%.2f ms on the GPU", stats.triangles_drawn, stats.gpu_ms);
        pip_draw_image(checker, { (float)pip_width() - 120, 24, 96, 96 }, { .radius = 48 });
        pip_draw_circle({ (float)pip_width() - 72, 72 }, 52, pip_rgba(255, 255, 255, 180), 3);

        history[frame++ % 120] = stats.gpu_ms;
        if (pip_window_open(tools)) {
            pip_use_window(tools);
            draw_world();
            pip_render(pip_look_at(v3(0.01f, 14, 0), v3(0, 0, 0)));     // the same scene from above
            float w = (float)pip_width(), h = (float)pip_height();
            pip_draw_rect({ 0, h - 110, w, 110 }, pip_rgba(0, 0, 0, 170));
            pip_draw_text("GPU time, 0 to 2 ms", 12, h - 104, 18, PIP_WHITE);
            for (int i = 1; i < 120; i++) {
                float a = history[(frame + i - 1) % 120], b = history[(frame + i) % 120];
                pip_draw_line({ (i - 1) * w / 119, h - 8 - fminf(a, 2) * 35 }, { i * w / 119, h - 8 - fminf(b, 2) * 35 }, 2, pip_rgba(120, 230, 150));
            }
            if (frame == 60) pip_screenshot("build/tools.png");
        }
    }
    return pip_shutdown();
}
