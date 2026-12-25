// piplup - particles: smoke, fire, sparks, dust, magic.
//
//   pip_emitter smoke = pip_make_emitter({ .rate = 20, .life = 4, .velocity = { 0, 1, 0 }, .size = 0.3f, .end_size = 1.5f });
//   pip_update_emitter(smoke, chimney, pip_dt());       // once a frame, also for things out of view
//   pip_draw_emitter(smoke);                            // once per window, before pip_render
//
// The CPU moves them, so tens of thousands are fine and millions are not. They fade where they touch something solid.
#ifndef PIP_PARTICLES_HPP
#define PIP_PARTICLES_HPP
#include "renderer.hpp"

struct pip_emitter { uint32_t id; };

struct pip_emitter_desc {
    pip_texture texture = {};               // colour and alpha; left out = a soft round dot
    float rate     = 20;                    // new ones per second; 0 = only with pip_emit
    float life     = 2;                     // seconds
    float radius   = 0;                     // they start anywhere in a ball of this size
    vec3  velocity = { 0, 1, 0 };           // metres per second
    float spread   = 0.3f;                  // up to this much more speed, in any direction
    vec3  pull     = { 0, 0, 0 };           // metres per second squared: { 0, -9.8f, 0 } falls
    float drag     = 0;                     // share of the speed lost per second, about; 2 stops smoke quickly
    float size     = 0.2f, end_size = 0.2f; // metres across, when new and at the end
    float spin     = 0;                     // radians per second at most, either way
    float variety  = 0.3f;                  // how much life and size differ, 0 to 1
    pip_color color = PIP_WHITE, end_color = { 255, 255, 255, 0 };      // alpha counts; new ones fade in quickly
    float brightness = 1;                   // of fire and sparks: 5 to 50
    bool  additive = false;                 // adds light and hides nothing: fire, magic
    bool  lit      = true;                  // by sun and sky, like smoke; false = as bright as `color` says
    int   most     = 5000;                  // never more than this many at a time
};

pip_emitter pip_make_emitter(const pip_emitter_desc& desc);
void        pip_update_emitter(pip_emitter emitter, vec3 position, float dt, bool on = true);  // off: what is there lives on
void        pip_emit(pip_emitter emitter, vec3 position, int count);        // at once: an explosion, a footstep
void        pip_draw_emitter(pip_emitter emitter);
int         pip_particle_count(pip_emitter emitter);                        // 0 = all gone, so it can be freed
void        pip_free_emitter(pip_emitter emitter);

#endif // PIP_PARTICLES_HPP

// ============================================================================
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_PARTICLES_IMPL)
#define PIP_PARTICLES_IMPL

struct pip__particle { vec3 position, velocity; float age, life, scale, turn, spin; };
struct pip__emitter {
    pip_emitter_desc desc;
    std::vector<pip__particle> particles;
    vec3 position;                          // at the last update
    float owed;                             // part of the next particle that is already due
    uint32_t random;
    bool alive, moved;                      // moved: has `position` been set
    float next() { random = random * 1664525u + 1013904223u; return (random >> 8) / 16777216.0f; }      // 0 to 1
    float either_way() { return next() * 2 - 1; }
    vec3 in_ball() {
        for (;;) {
            vec3 v = { either_way(), either_way(), either_way() };
            if (v3dot(v, v) <= 1) return v;
        }
    }
};
// shortcut: freed emitters keep their (small, empty) place, so that an old handle never means a new emitter
static std::vector<pip__emitter> pip__emitters;     // index = handle id - 1

pip_emitter pip_make_emitter(const pip_emitter_desc& desc) {
    if (!pip__need_init("pip_make_emitter")) return {};
    if (desc.life <= 0 || desc.rate < 0 || desc.size < 0 || desc.end_size < 0) {
        pip__error("pip_make_emitter needs life above 0, and rate and sizes that are not negative");
        return {};
    }
    pip__emitters.push_back({ .desc = desc, .random = (uint32_t)pip__emitters.size() * 7919 + 1, .alive = true });
    return { (uint32_t)pip__emitters.size() };
}

static pip__emitter* pip__get_emitter(const char* function, pip_emitter emitter) {
    if (emitter.id && emitter.id <= pip__emitters.size() && pip__emitters[emitter.id - 1].alive) return &pip__emitters[emitter.id - 1];
    pip__error("%s: invalid emitter: was it never made, or freed already?", function);
    return nullptr;
}

static void pip__move_particle(const pip_emitter_desc& desc, pip__particle& p, float dt) {
    p.velocity = v3scale(v3add(p.velocity, v3scale(desc.pull, dt)), expf(-fmaxf(desc.drag, 0) * dt));   // exp: the same at any frame rate
    p.position = v3add(p.position, v3scale(p.velocity, dt));
    p.turn += p.spin * dt;
    p.age += dt;
}

static void pip__add_particle(pip__emitter& e, vec3 position, float age) {
    const pip_emitter_desc& d = e.desc;
    if ((int)e.particles.size() >= d.most) return;
    float variety = fminf(fmaxf(d.variety, 0), 0.95f);
    pip__particle p = { .position = v3add(position, v3scale(e.in_ball(), d.radius)), .velocity = v3add(d.velocity, v3scale(e.in_ball(), d.spread)),
                        .life = d.life * (1 + e.either_way() * variety), .scale = 1 + e.either_way() * variety,
                        .turn = d.spin || d.texture.id ? e.next() * 2 * PIP_PI : 0, .spin = e.either_way() * d.spin };
    pip__move_particle(d, p, age);
    if (p.age < p.life) e.particles.push_back(p);
}

void pip_update_emitter(pip_emitter handle, vec3 position, float dt, bool on) {
    pip__emitter* e = pip__get_emitter("pip_update_emitter", handle);
    if (!e || !(dt > 0)) return;
    for (size_t i = 0; i < e->particles.size();) {
        pip__move_particle(e->desc, e->particles[i], dt);
        if (e->particles[i].age < e->particles[i].life) { i++; continue; }
        e->particles[i] = e->particles.back();
        e->particles.pop_back();
    }
    if (on && e->desc.rate > 0) {
        vec3 from = e->moved ? e->position : position;
        float due = fminf(dt * e->desc.rate, (float)e->desc.most), before = e->owed;
        e->owed += due;
        // Spread over the frame and the way the emitter went, so that a fast one leaves an even trail.
        for (float n = 1; n <= e->owed; n++) {
            float t = (n - before) / due;
            pip__add_particle(*e, v3lerp(from, position, t), (1 - t) * dt);
        }
        e->owed -= floorf(e->owed);
    }
    e->position = position;
    e->moved = on;      // after a pause it starts again where it is, without a trail
}

void pip_emit(pip_emitter handle, vec3 position, int count) {
    pip__emitter* e = pip__get_emitter("pip_emit", handle);
    for (int i = 0; e && i < count && (int)e->particles.size() < e->desc.most; i++) pip__add_particle(*e, position, 0);
}

int pip_particle_count(pip_emitter handle) {
    pip__emitter* e = pip__get_emitter("pip_particle_count", handle);
    return e ? (int)e->particles.size() : 0;
}

void pip_free_emitter(pip_emitter handle) {
    if (pip__emitter* e = pip__get_emitter("pip_free_emitter", handle)) *e = {};
}

void pip_draw_emitter(pip_emitter handle) {
    if (!pip__need_frame("pip_draw_emitter")) return;
    pip__emitter* e = pip__get_emitter("pip_draw_emitter", handle);
    if (!e) return;
    const pip_emitter_desc& d = e->desc;
    uint32_t texture = pip__texture_index("pip_draw_emitter", d.texture);
    vec4 start = pip__linear(d.color), end = pip__linear(d.end_color);
    static std::vector<pip__gpu_particle> out;
    out.clear();
    for (const pip__particle& p : e->particles) {
        float t = p.age / p.life, fade_in = fminf(t * 10, 1), light = d.brightness;
        auto mix = [&](float a, float b) { return a + (b - a) * t; };
        out.push_back({ .position = p.position, .size = fmaxf(mix(d.size, d.end_size) * p.scale, 1e-4f),
                        .color = { mix(start.x, end.x) * light, mix(start.y, end.y) * light, mix(start.z, end.z) * light, mix(start.w, end.w) * fade_in },
                        .turn = p.turn, .texture_id = texture, .additive = d.additive ? 1.0f : 0.0f, .lit = d.lit ? 1.0f : 0.0f });
    }
    pip__queue_particles(out);
}

#endif // PIP_PARTICLES_IMPL
