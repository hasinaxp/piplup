// How much geometry can it take: a field of rocks, 80,000 triangles each.
//   stress [rocks per side = 32] [nocull] [clusters]
// WASD + Q/E fly, right-drag looks, Shift is faster, C toggles culling, 1 2 3 = views. Esc quits.
#define PIP_IMPLEMENTATION
#include "../piplup/piplup.h"

static pip_mesh make_rock() {
    const int rings = 200, segments = 200;
    // the surface: a sphere pushed in and out by a few sines
    auto surface = [](float down, float around) {
        vec3 n = { sinf(down) * cosf(around), cosf(down), -sinf(down) * sinf(around) };
        float bumps = sinf(n.x * 5 + n.y * 3) * 0.10f + sinf(n.y * 9 - n.z * 7) * 0.05f + sinf(n.z * 23 + n.x * 19) * 0.012f;
        return v3scale(n, 1 + bumps);
    };
    std::vector<pip_vertex> vertices;
    std::vector<uint32_t> indices;
    for (int r = 0; r <= rings; r++)
        for (int s = 0; s <= segments; s++) {
            const float e = 0.004f;
            float down = PIP_PI * r / rings, around = 2 * PIP_PI * s / segments;
            float inside = fminf(fmaxf(down, 0.01f), PIP_PI - 0.01f);      // the normal is undefined exactly at a pole
            vec3 along_down   = v3sub(surface(inside + e, around), surface(inside - e, around));
            vec3 along_around = v3sub(surface(inside, around + e), surface(inside, around - e));
            vertices.push_back({ surface(down, around), v3norm(v3cross(along_down, along_around)), {} });
        }
    for (int r = 0; r < rings; r++)
        for (int s = 0; s < segments; s++) {
            uint32_t a = r * (segments + 1) + s, b = a + segments + 1;
            for (uint32_t i : { a, b, a + 1, a + 1, b, b + 1 }) indices.push_back(i);
        }
    return pip_make_mesh({ vertices.data(), (uint32_t)vertices.size(), indices.data(), (uint32_t)indices.size() });
}

int main(int argc, char** argv) {
    int side = 32;
    bool culling = true;
    pip_view view = PIP_VIEW_SHADED;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "nocull")) culling = false;
        else if (!strcmp(argv[i], "clusters")) view = PIP_VIEW_CLUSTERS;
        else if (atoi(argv[i]) > 0) side = atoi(argv[i]);
    }

    pip_init({ .title = "piplup - stress", .vsync = false });
    pip_set_view(view);
    pip_mesh rock = make_rock();
    pip_material stone = pip_make_material({ .color = pip_rgba(150, 138, 122), .roughness = 0.85f });
    std::vector<mat4> rocks;
    for (int z = 0; z < side; z++)
        for (int x = 0; x < side; x++) {
            float turn = (float)(x * 7 + z * 13), size = 0.8f + 0.5f * sinf(turn);
            rocks.push_back(mat4_mul(mat4_translate((x - side / 2) * 3.2f, 0, -z * 3.2f),
                                     mat4_mul(mat4_rotate(v3(0.3f, 1, 0.2f), turn), mat4_scale(size, size * 0.8f, size))));
        }

    pip_camera camera = { .position = v3(0, 4, 6) };
    float yaw = 0, pitch = -0.25f, title_timer = 0;
    while (pip_frame()) {
        if (pip_key_pressed(PIP_KEY_ESC)) pip_quit();
        if (pip_key_pressed('C')) culling = !culling;
        for (int i = 0; i < 3; i++) if (pip_key_pressed('1' + i)) pip_set_view((pip_view)i);
        if (pip_key_down(PIP_MOUSE_RIGHT)) {
            yaw += pip_mouse_delta().x * 0.003f;
            pitch = fminf(fmaxf(pitch - pip_mouse_delta().y * 0.003f, -1.5f), 1.5f);
        }
        camera.direction = v3(sinf(yaw) * cosf(pitch), sinf(pitch), -cosf(yaw) * cosf(pitch));
        vec3 right = v3(cosf(yaw), 0, sinf(yaw));
        float step = pip_dt() * (pip_key_down(PIP_KEY_SHIFT) ? 40.0f : 8.0f);
        camera.position = v3add(camera.position, v3scale(camera.direction, step * (pip_key_down('W') - pip_key_down('S'))));
        camera.position = v3add(camera.position, v3scale(right, step * (pip_key_down('D') - pip_key_down('A'))));
        camera.position.y += step * (pip_key_down('E') - pip_key_down('Q'));

        pip_set_culling(culling);
        pip_draw_many(rock, stone, rocks.data(), (uint32_t)rocks.size());
        pip_render(camera);

        if ((title_timer += pip_dt()) > 0.25f) {
            title_timer = 0;
            pip_stats s = pip_get_stats();
            char title[200];
            snprintf(title, sizeof title, "piplup - %u rocks, %.1fM triangles drawn, %u of %u clusters, gpu %.2f ms, cpu %.2f ms",
                     s.instances, s.triangles_drawn / 1e6f, s.clusters_drawn, s.clusters, s.gpu_ms, s.cpu_ms);
            pip_set_title(title);
        }
    }
    return pip_shutdown();
}
