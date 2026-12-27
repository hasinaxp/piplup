// Wind chimes at dusk: every sound here is computed, none is loaded. Walk with WASD, look around by dragging the mouse.
// Click a chime to strike it. U = under water, P = pause (the click still sounds), 1 / 2 = music quieter / louder. Esc quits.
#define PIP_IMPLEMENTATION
#include "../piplup/piplup.h"

enum { WORLD, MUSIC, MENU };        // groups of sounds

// A struck metal tube: a few tones that do not fit together as those of a string do, the high ones gone first.
static pip_sound make_chime(float hz) {
    std::vector<float> s(48000 * 4);
    const float ratio[] = { 1, 2.76f, 5.40f, 8.93f }, level[] = { 0.5f, 0.28f, 0.14f, 0.06f };
    for (size_t i = 0; i < s.size(); i++)
        for (int k = 0; k < 4; k++) {
            float t = i / 48000.0f;
            s[i] += level[k] * sinf(2 * PIP_PI * fmodf(hz * ratio[k] * t, 1)) * expf(-t * (1.2f + k * 2.2f)) * fminf(t * 1000, 1);
        }
    return pip_make_sound(s.data(), (int)s.size());
}

// Three low notes that swell and fade, each a whole number of waves long, so the end joins the start.
static pip_sound make_music() {
    std::vector<float> s(48000 * 12 * 2);
    const float hz[] = { 110, 165, 220, 277.25f };
    for (size_t i = 0; i < s.size() / 2; i++)
        for (int k = 0; k < 4; k++) {
            float t = i / 48000.0f, swell = 0.5f - 0.5f * cosf(2 * PIP_PI * (t / 12 * (k % 2 + 1) + k * 0.25f));
            float wave = 0.09f * swell * sinf(2 * PIP_PI * fmodf(hz[k] * t, 1));
            s[i * 2]     += wave * (k % 2 ? 1.0f : 0.5f);
            s[i * 2 + 1] += wave * (k % 2 ? 0.5f : 1.0f);
        }
    return pip_make_sound(s.data(), (int)s.size() / 2, 2);
}

// A bee: buzzing is a rough wave, 200 times a second.
static pip_sound make_buzz() {
    std::vector<float> s(48000);
    for (int i = 0; i < 48000; i++)
        for (int k = 1; k < 12; k++) s[i] += 0.2f / k * sinf(2 * PIP_PI * (i * 200 * k % 48000) / 48000.0f) * (1 + 0.3f * sinf(2 * PIP_PI * i * 25 / 48000.0f));
    return pip_make_sound(s.data(), 48000);
}

int main() {
    pip_init({ .title = "piplup - sounds" });
    const int CHIMES = 7;
    const float notes[CHIMES] = { 440, 495, 556.9f, 660, 742.5f, 880, 990 };
    pip_sound sound[CHIMES];
    float rung[CHIMES] = {};
    for (int i = 0; i < CHIMES; i++) sound[i] = make_chime(notes[i]);

    pip_mesh ball = pip_gen_sphere(0.35f), tube = pip_gen_cube(v3(0.05f, 2.4f, 0.05f)), ground = pip_gen_plane(120, 120), body = pip_gen_sphere(0.08f);
    pip_material grass = pip_make_material({ .color = pip_rgba(58, 74, 62), .roughness = 1 });
    pip_material post  = pip_make_material({ .color = pip_rgba(60, 50, 45) });
    pip_material brass = pip_make_material({ .color = pip_rgba(235, 190, 110), .metallic = 1, .roughness = 0.25f });
    pip_material glow  = pip_make_material({ .emissive = v3(8, 5, 1) });
    pip_environment& env = pip_env();
    env.to_sun = v3(-0.6f, 0.12f, -0.8f);
    env.sun_color = v3(1.6f, 0.7f, 0.35f);
    env.sky_zenith = v3(0.05f, 0.07f, 0.2f);
    env.sky_horizon = v3(0.7f, 0.32f, 0.22f);
    env.shadow_distance = 40;
    env.bloom = 0.05f;

    pip_play({ .sound = make_music(), .loop = true, .fade = 3, .group = MUSIC });
    pip_play_desc buzz = { .sound = make_buzz(), .volume = 0.6f, .loop = true, .group = WORLD, .radius = 25, .size = 0.5f };
    pip_voice bee = pip_play(buzz);

    vec3 eye = v3(0, 1.7f, 0);
    float yaw = 0, pitch = 0, next_gust = 1, time = 0;
    uint32_t dice = 1;
    bool paused = false, under_water = false;
    while (pip_frame()) {
        if (pip_key_pressed(PIP_KEY_ESC)) pip_quit();
        if (pip_key_pressed('P')) { paused = !paused; pip_play({ .sound = sound[6], .volume = 0.3f, .pitch = paused ? 1.5f : 2.0f, .group = MENU }); }
        if (pip_key_pressed('U')) under_water = !under_water;
        float dt = paused ? 0 : pip_dt();
        time += dt;

        if (pip_key_down(PIP_MOUSE_LEFT)) { yaw -= pip_mouse_delta().x * 0.004f; pitch = fminf(fmaxf(pitch - pip_mouse_delta().y * 0.004f, -1.4f), 1.4f); }
        vec3 ahead = v3(-sinf(yaw), 0, -cosf(yaw)), aside = v3(cosf(yaw), 0, -sinf(yaw));
        float along = (float)(pip_key_down('W') - pip_key_down('S')), across = (float)(pip_key_down('D') - pip_key_down('A'));
        vec3 walk = v3add(v3scale(ahead, along * 4), v3scale(aside, across * 4));
        eye = v3add(eye, v3scale(walk, dt));
        pip_camera camera = { .position = eye, .direction = v3add(v3scale(ahead, cosf(pitch)), v3(0, sinf(pitch), 0)) };

        // Sound: where the ears are, and what the groups do.
        pip_audio_settings& audio = pip_audio();
        audio.listener = { .position = eye, .direction = camera.direction, .velocity = paused ? v3(0, 0, 0) : walk };
        audio.groups[WORLD].paused = paused;
        audio.groups[MUSIC].muffle = paused ? 0.5f : 0;
        audio.groups[WORLD].muffle = under_water ? 0.75f : 0;
        if (pip_key_down('1')) audio.groups[MUSIC].volume = fmaxf(audio.groups[MUSIC].volume - pip_dt(), 0);
        if (pip_key_down('2')) audio.groups[MUSIC].volume = fminf(audio.groups[MUSIC].volume + pip_dt(), 1);

        // the bee flies a wide eight around you; its velocity makes the pitch bend as it passes
        auto path = [](float t) { return v3(sinf(t * 0.9f) * 9, 1.8f + sinf(t * 2.3f) * 0.4f, sinf(t * 1.8f) * 5 - 1); };
        buzz.position = path(time);
        buzz.velocity = v3scale(v3sub(path(time + 0.01f), path(time - 0.01f)), 50);
        pip_set_voice(bee, buzz);

        int struck = -1;
        float force = 0;
        if (time > next_gust) {             // the wind
            dice = dice * 1664525 + 1013904223;
            struck = (int)(dice >> 16) % CHIMES;
            force = 0.3f + (dice >> 24) / 512.0f;
            next_gust = time + 0.15f + (dice >> 8 & 255) / 180.0f;
        }
        pip_ray ray = pip_screen_to_ray(camera, pip_mouse_position());
        for (int i = 0; i < CHIMES; i++) {
            float angle = (i - 3) * 0.55f;
            vec3 place = v3(sinf(angle) * 7, 2.3f, -cosf(angle) * 7), to = v3sub(place, ray.origin);
            float miss = v3len(v3sub(to, v3scale(ray.direction, v3dot(to, ray.direction))));
            if (pip_key_pressed(PIP_MOUSE_LEFT) && !paused && miss < 0.35f && v3dot(to, ray.direction) > 0) { struck = i; force = 1; }
            if (struck == i) {
                pip_play({ .sound = sound[i], .volume = force, .group = WORLD, .radius = 60, .position = place, .size = 3 });
                rung[i] = force;
            }
            rung[i] *= expf(-1.5f * dt);
            pip_draw({ .mesh = tube, .material = post, .transform = mat4_translate(place.x, 1.2f, place.z) });
            pip_draw({ .mesh = ball, .material = brass, .transform = mat4_translate(place.x + sinf(time * 40) * rung[i] * 0.05f, place.y, place.z) });
            if (rung[i] > 0.01f) pip_add_light({ .position = v3(place.x, place.y + 0.7f, place.z + 0.7f), .radius = 6, .color = v3(9 * rung[i], 5 * rung[i], 2 * rung[i]) });
        }
        pip_draw({ .mesh = ground, .material = grass });
        pip_draw({ .mesh = body, .material = glow, .transform = mat4_translate(buzz.position.x, buzz.position.y, buzz.position.z) });
        pip_render(camera);
        pip_draw_text(paused ? "paused" : under_water ? "under water" : "click a chime    WASD walk    drag to look    U under water    P pause    1 2 music", 20, 20, 22, PIP_WHITE);
    }
    return pip_shutdown();
}
