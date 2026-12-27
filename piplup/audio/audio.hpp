// piplup - sound: effects, voices, music, in 3D or straight to the ears.
//
//   pip_sound step = pip_load_sound("assets/step.wav");                     // before the loop
//   pip_play({ .sound = step });                                            // any time: plays once, nothing to clean up
//   pip_play({ .sound = step, .radius = 30, .position = foot });            // from a place in the world
//
//   pip_audio().listener = { camera.position, camera.direction };           // every frame, when sounds have places
//
// For a sound that changes while it plays, keep what you gave pip_play, change that, and hand it over again:
//   pip_play_desc engine = { .sound = hum, .loop = true, .radius = 80 };
//   pip_voice     voice  = pip_play(engine);
//   engine.position = car;  engine.pitch = 0.5f + speed / 40;  pip_set_voice(voice, engine);         // every frame
//
// Everything told between two pip_frame calls takes effect together, at the second one, and changes glide over 10 ms, so
// nothing clicks. Sounds go on by themselves while the game loads; when all windows are minimised they wait, like the game.
// However loud it gets, a limiter turns the whole down for a moment instead of letting it crackle.
//
// Nothing here needs the GPU, and nothing runs before the first sound is made. Without a sound card all works the same,
// unheard. PIP_CAPTURE_SOUND=out.wav, together with PIP_CAPTURE, saves what would have been heard.
//
// NOT HERE YET: compressed files and reading music from disk bit by bit (a minute of stereo takes 11 MB), echo and reverb,
// walls that block sound (set .muffle and .volume yourself), above/below/behind (HRTF), surround speakers.
#ifndef PIP_AUDIO_HPP
#define PIP_AUDIO_HPP
#include "../core/base.hpp"
#include "../core/math.hpp"

struct pip_sound { uint32_t id; };
struct pip_voice { uint32_t id; };          // one playing of a sound

struct pip_play_desc {
    pip_sound sound  = {};
    float     volume = 1;                   // 0.5 = half the amplitude, which sounds a bit quieter; may exceed 1
    float     pitch  = 1;                   // also the speed: 2 = an octave higher and twice as fast
    float     pan    = 0;                   // -1 left ... 1 right; only without a radius
    float     muffle = 0;                   // 0 = clear ... 1 = only a rumble is left: through a wall, under water
    bool      loop   = false;
    bool      paused = false;
    float     fade   = 0;                   // seconds to fade in
    int       group  = 0;                   // 0 to 7: see pip_audio
    float     radius = 0;                   // above 0: comes from `position`, and is silent beyond this many metres
    vec3      position = {};
    vec3      velocity = {};                // metres per second: things that come closer sound higher (Doppler)
    float     size     = 1;                 // metres; this close it is at full volume, twice as far at half
};

pip_sound pip_load_sound(const char* wav_path);     // {} and says why on failure
// samples from -1 to 1; with 2 channels left and right take turns. Copied, yours to free afterwards.
pip_sound pip_make_sound(const float* samples, int frames, int channels = 1, int rate = 48000);
float     pip_sound_length(pip_sound sound);        // seconds, at pitch 1
void      pip_free_sound(pip_sound sound);          // where it still plays it stops

// Up to 1024 at a time. The 128 loudest are heard, the others go on in silence until there is room.
pip_voice pip_play(const pip_play_desc& desc);
// These three do nothing once the voice has ended: no need to check first.
void      pip_set_voice(pip_voice voice, const pip_play_desc& desc);    // everything but the sound can change
void      pip_stop(pip_voice voice, float fade = 0);                    // seconds to fade out
bool      pip_playing(pip_voice voice);             // false once it has ended or was stopped; true while paused

struct pip_listener {                       // where the ears are, usually the camera
    vec3 position  = {};
    vec3 direction = { 0, 0, -1 };
    vec3 up        = { 0, 1, 0 };
    vec3 velocity  = {};
};

struct pip_sound_group {
    float volume = 1, pitch = 1, muffle = 0;    // on top of what each voice has
    bool  paused = false;
};

// Edit in place through pip_audio(), as with pip_env(). Groups are for what players want sliders for, and for pausing the
// game but not the menu. Give them names of your own: enum { EFFECTS, MUSIC, MENU };
struct pip_audio_settings {
    float volume = 1;                       // of everything
    pip_listener    listener  = {};
    pip_sound_group groups[8] = {};
};
pip_audio_settings& pip_audio();

#endif // PIP_AUDIO_HPP

// ============================================================================
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_AUDIO_IMPL)
#define PIP_AUDIO_IMPL
#include "mixer.hpp"
#if defined(_WIN32)
#include "wasapi.hpp"
#else
#error "piplup has no sound output for this system yet: write one like audio/wasapi.hpp"
#endif
#include "wav_loader.hpp"

struct pip__sound { std::vector<int16_t> samples; int channels = 0; };

static struct {
    pip_audio_settings settings;
    pip__slots sound_slots = { .uses = { 0 } };                 // no sound has number 0
    std::vector<pip__sound> sounds;
    std::vector<std::vector<int16_t>> leaving;                  // of freed sounds, until no voice reads them
    pip__voice_order voices[PIP__MAX_VOICES];                   // handle 0 = not in use
    uint32_t next_slot, plays;
    bool     capturing;                                         // no device: pip_frame mixes, 1/60 s each
    std::string capture;                                        // PIP_CAPTURE_SOUND
    std::vector<float> captured;
} pip__sfx;

pip_audio_settings& pip_audio() { return pip__sfx.settings; }

static pip__sound* pip__get_sound(const char* function, pip_sound sound) {
    if (pip__slots::index(sound.id) && pip__sfx.sound_slots.holds(sound.id)) return &pip__sfx.sounds[pip__slots::index(sound.id)];
    pip__error("%s: invalid sound: did loading it fail, was it freed, or was .sound left out?", function);
    return nullptr;
}

static void pip__start_audio(bool capturing) {
    pip__sfx.capturing = capturing;
    if (const char* path = pip__getenv("PIP_CAPTURE_SOUND")) {
        if (capturing) pip__sfx.capture = path;
        else pip__error("PIP_CAPTURE_SOUND needs PIP_CAPTURE as well, which says when to stop");
    }
}

pip_sound pip_make_sound(const float* samples, int frames, int channels, int rate) {
    if (!pip__need_init("pip_make_sound")) return {};
    if (!samples || frames <= 0 || channels < 1 || channels > 2 || rate < 1000 || rate > 768000) {
        pip__error("pip_make_sound needs samples, 1 or 2 channels and a rate from 1000 to 768000 (got %d frames, %d channels, rate %d)", frames, channels, rate);
        return {};
    }
    std::vector<float> resampled;
    size_t count = (size_t)frames * channels;
    if (rate != PIP__AUDIO_RATE) {
        resampled = pip__resample(samples, frames, channels, rate);
        samples = resampled.data();
        count = resampled.size();
    }
    pip__sound sound = { std::vector<int16_t>(count), channels };
    for (size_t i = 0; i < count; i++) sound.samples[i] = (int16_t)lrintf(samples[i] >= -1 ? fminf(samples[i], 1) * 32767 : -32767);

    uint32_t handle = pip__sfx.sound_slots.take(), number = pip__slots::index(handle);
    if (number >= pip__sfx.sounds.size()) pip__sfx.sounds.resize(number + 1);
    pip__sfx.sounds[number] = std::move(sound);
    if (!pip__sfx.capturing) pip__start_audio_device();
    return { handle };
}

pip_sound pip_load_sound(const char* path) {
    if (!pip__need_init("pip_load_sound")) return {};
    std::vector<uint8_t> file;
    pip__pcm pcm;
    const char* problem = pip__platform_read_file(path, file) ? pip__read_wav(file, pcm) : "cannot open the file";
    if (problem) { pip__error("could not load %s: %s", path, problem); return {}; }
    return pip_make_sound(pcm.samples.data(), (int)(pcm.samples.size() / pcm.channels), pcm.channels, pcm.rate);
}

float pip_sound_length(pip_sound handle) {
    pip__sound* sound = pip__get_sound("pip_sound_length", handle);
    return sound ? (float)(sound->samples.size() / sound->channels) / PIP__AUDIO_RATE : 0;
}

void pip_free_sound(pip_sound handle) {
    pip__sound* sound = pip__get_sound("pip_free_sound", handle);
    if (!sound) return;
    for (auto& v : pip__sfx.voices) if (v.handle && v.samples == sound->samples.data()) { v.stopping = true; v.stop_fade = 0; }
    pip__sfx.leaving.push_back(std::move(sound->samples));      // moving keeps the samples where they are
    *sound = {};
    pip__sfx.sound_slots.end(handle.id);
    pip__sfx.sound_slots.reuse(handle.id);
}

// ---- voices ----
// A handle is the number of the voice in the low bits, and above that how many sounds were played before it.
static pip__voice_order* pip__get_voice(pip_voice voice) {
    pip__voice_order& v = pip__sfx.voices[voice.id % PIP__MAX_VOICES];
    return voice.id && v.handle == voice.id && !v.stopping && pip__ended[voice.id % PIP__MAX_VOICES] != voice.id ? &v : nullptr;
}

static bool pip__good_group(const char* function, int group) {
    if (group >= 0 && group < 8) return true;
    pip__error("%s: .group goes from 0 to 7 (got %d)", function, group);
    return false;
}

pip_voice pip_play(const pip_play_desc& desc) {
    if (!pip__need_init("pip_play")) return {};
    pip__sound* sound = pip__get_sound("pip_play", desc.sound);
    if (!sound || !pip__good_group("pip_play", desc.group)) return {};
    for (uint32_t tried = 0; tried < PIP__MAX_VOICES; tried++) {
        uint32_t slot = pip__sfx.next_slot++ % PIP__MAX_VOICES;
        if (pip__sfx.voices[slot].handle) continue;
        const uint32_t most = UINT32_MAX / PIP__MAX_VOICES;     // then it starts over
        pip__sfx.plays = pip__sfx.plays % most + 1;
        uint32_t handle = pip__sfx.plays * PIP__MAX_VOICES + slot;
        pip__sfx.voices[slot] = { .handle = handle, .samples = sound->samples.data(), .frames = (uint32_t)(sound->samples.size() / sound->channels),
                                  .channels = sound->channels, .desc = desc };
        return { handle };
    }
    pip__error("more than %u sounds at once, new ones are skipped: is a .loop started again every frame?", PIP__MAX_VOICES);
    return {};
}

void pip_set_voice(pip_voice voice, const pip_play_desc& desc) {
    if (!pip__good_group("pip_set_voice", desc.group)) return;
    if (pip__voice_order* v = pip__get_voice(voice)) v->desc = desc;
}
void pip_stop(pip_voice voice, float fade) {
    if (pip__voice_order* v = pip__get_voice(voice)) { v->stopping = true; v->stop_fade = fade; }
}
bool pip_playing(pip_voice voice) { return pip__get_voice(voice) != nullptr; }

// ---- once a frame ----
// Hands the mixer everything as it is now. waiting: the game stands still, so sounds do too.
static void pip__update_audio(bool waiting = false) {
    bool any = false;
    for (uint32_t i = 0; i < PIP__MAX_VOICES; i++) {
        pip__voice_order& v = pip__sfx.voices[i];
        if (v.handle && pip__ended[i] == v.handle) v = {};
        any |= v.handle != 0;
    }
    // The mixer never touches the samples of a voice after it called it ended, so what no voice uses can go.
    std::erase_if(pip__sfx.leaving, [](auto& samples) {
        for (auto& v : pip__sfx.voices) if (v.handle && v.samples == samples.data()) return false;
        return true;
    });
    if (!any && !pip__audio_device_running() && !pip__sfx.capturing) return;

    pip__orders& orders = pip__orders_to_fill();
    orders.settings = pip__sfx.settings;
    orders.waiting = waiting;
    orders.count = 0;
    for (auto& v : pip__sfx.voices) if (v.handle) orders.voices[orders.count++] = v;
    pip__send_orders();

    if (pip__sfx.capturing) {
        float block[PIP__AUDIO_RATE / 60 * 2];
        pip__mix(block, PIP__AUDIO_RATE / 60);
        if (!pip__sfx.capture.empty()) pip__sfx.captured.insert(pip__sfx.captured.end(), std::begin(block), std::end(block));
    }
}

static void pip__stop_audio() {
    if (pip__audio_device_running()) {
        pip__update_audio(true);        // fades all out, so that quitting does not click
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        pip__stop_audio_device();
    }
    if (pip__sfx.capture.empty()) return;
    float loudest = 0;
    for (float s : pip__sfx.captured) loudest = fmaxf(loudest, fabsf(s));
    if (!pip__write_wav(pip__sfx.capture.c_str(), pip__sfx.captured, 2)) pip__error("could not write %s", pip__sfx.capture.c_str());
    else pip_log("piplup: saved %s (%.2f s, loudest sample %.3f)", pip__sfx.capture.c_str(), pip__sfx.captured.size() / 2 / (float)PIP__AUDIO_RATE, loudest);
    pip__sfx.capture.clear();
}

// A program that ends without pip_shutdown: the sound thread must stop before the samples it reads are gone. This is
// destroyed before pip__sfx, because it is made after it.
static struct pip__audio_guard { ~pip__audio_guard() { pip__stop_audio_device(); } } pip__at_audio_end;

#endif // PIP_AUDIO_IMPL
