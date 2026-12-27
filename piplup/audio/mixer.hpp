// piplup - adds up all that plays into one stereo stream. No public API: see audio.hpp. Knows nothing of the system or
// the sound card: something else (wasapi.hpp, or pip_frame when capturing) calls pip__mix when more is needed.
//
// It runs on a thread that must never wait, or the sound breaks up. So the game and the mixer share no lock: every frame
// the game writes down how everything should be ("orders") in one of three boxes. One box is the game's, one the
// mixer's, and the third lies between them; each side swaps its own for that one, which is a single atomic step.
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_MIXER_IMPL)
#define PIP_MIXER_IMPL

static constexpr int      PIP__AUDIO_RATE = 48000;
static constexpr uint32_t PIP__MAX_VOICES = 1024, PIP__MAX_HEARD = 128;
static constexpr int      PIP__MIX_BLOCK  = 480;            // 10 ms: how long a change takes
static constexpr float    PIP__UNHEARD    = 0.0003f;        // -70 dB

struct pip__voice_order {
    uint32_t       handle;
    const int16_t* samples;
    uint32_t       frames;
    int            channels;
    bool           stopping;
    float          stop_fade;
    pip_play_desc  desc;
};
struct pip__orders {
    pip_audio_settings settings;
    bool     waiting;
    uint32_t count;
    pip__voice_order voices[PIP__MAX_VOICES];
};

static pip__orders pip__boxes[3];
static uint32_t pip__game_box = 0, pip__mixer_box = 1;
static std::atomic<uint32_t> pip__middle_box = 2;           // plus 4 when the mixer has not seen it
static std::atomic<uint32_t> pip__ended[PIP__MAX_VOICES];   // the handle of the last voice here that ended

static pip__orders& pip__orders_to_fill() { return pip__boxes[pip__game_box]; }
static void pip__send_orders() { pip__game_box = pip__middle_box.exchange(pip__game_box | 4) & 3; }

// How a voice arrives at the ears.
struct pip__heard { float left, right, step, muffle; };

// What the mixer remembers of a voice from block to block.
struct pip__playing {
    uint32_t   handle;
    bool       ended, started;
    double     at;              // in frames
    float      fade;            // 0 to 1
    pip__heard now;             // changes glide from this
    float      band[2], low[2]; // the muffling filter, per channel
};
static pip__playing pip__voices[PIP__MAX_VOICES];

static pip__heard pip__hear(const pip_audio_settings& settings, const pip_play_desc& d) {
    const pip_sound_group& group = settings.groups[d.group];
    const pip_listener& ears = settings.listener;
    float volume = d.volume * group.volume * settings.volume, pan = d.pan, step = d.pitch * group.pitch;
    if (d.radius > 0) {
        vec3 away = v3sub(d.position, ears.position);
        float distance = v3len(away), size = fmaxf(d.size, 0.01f);
        vec3 to = v3norm(away);
        // half as loud at twice the distance, as in the open air, and eased down to nothing at the radius
        float edge = distance / d.radius;
        edge = edge < 1 ? 1 - edge * edge * edge * edge : 0;
        volume *= size / fmaxf(distance, size) * edge * edge;
        // Never all the way to one side: the other ear hears it too. Something as near as its own size is all around.
        pan = v3dot(to, v3norm(v3cross(ears.direction, ears.up))) * 0.8f * fminf(distance / size, 1);
        const float SOUND = 343;    // metres per second
        step *= fminf(fmaxf((SOUND + v3dot(ears.velocity, to)) / fmaxf(SOUND + v3dot(d.velocity, to), 30), 0.25f), 4);
    }
    pan = fminf(fmaxf(pan, -1), 1);
    // keeps the same power from side to side, and is as loud as the file says in the middle
    float left = sqrtf(1 - pan), right = sqrtf(1 + pan);
    auto within = [](float x, float least, float most) { return x > least ? fminf(x, most) : least; };       // NaN gives the least
    float muffle = 1 - (1 - within(d.muffle, 0, 1)) * (1 - within(group.muffle, 0, 1));
    return { within(volume * left, 0, 16), within(volume * right, 0, 16), within(step, 0.01f, 32), muffle };
}

// On past the end: back to the start, or false when there is no more.
static bool pip__wrap(double& at, const pip__voice_order& v) {
    if (at < v.frames) return true;
    if (!v.desc.loop) return false;
    at = fmod(at, v.frames);
    return true;
}

static void pip__mix_voice(pip__playing& p, const pip__voice_order& v, const pip__heard& to, float* out, int count) {
    const float per_frame = 1.0f / count;
    const pip__heard from = p.now;
    const bool   filter = from.muffle > 0 || to.muffle > 0, loop = v.desc.loop;
    const int    channels = v.channels, frames = (int)v.frames;
    const bool   to_mono = channels == 2 && v.desc.radius > 0;      // it comes from one point
    double at = p.at;
    float  a1 = 0, a2 = 0, a3 = 0;
    for (int i = 0; i < count; i++) {
        float t = (i + 1) * per_frame;
        int k = (int)at;
        float f = (float)(at - k), s[2];
        // A smooth curve through the four samples around (Catmull-Rom); exact when f is 0.
        // shortcut: at pitches far above 1 the highest notes fold down; read a prefiltered half-rate copy when that is heard
        for (int c = 0; c < channels; c++) {
            float x[4];
            if (k >= 1 && k + 2 < frames) for (int j = 0; j < 4; j++) x[j] = v.samples[(k - 1 + j) * channels + c];
            else for (int j = 0; j < 4; j++) {
                int n = k - 1 + j;
                x[j] = loop ? v.samples[((n % frames + frames) % frames) * channels + c] : n >= 0 && n < frames ? v.samples[n * channels + c] : 0.0f;
            }
            s[c] = (x[1] + 0.5f * f * (x[2] - x[0] + f * (2 * x[0] - 5 * x[1] + 4 * x[2] - x[3] + f * (3 * (x[1] - x[2]) + x[3] - x[0])))) / 32768;
        }
        if (channels == 1) s[1] = s[0];
        else if (to_mono) s[0] = s[1] = 0.5f * (s[0] + s[1]);
        if (filter) {
            // Lets the low notes through, 12 dB per octave: Zavalishin's state variable filter, which stays calm when it is
            // turned while it runs. The first bit of muffle blends it in, so that switching it on is not heard.
            float muffle = from.muffle + (to.muffle - from.muffle) * t, blend = fminf(muffle * 20, 1);
            if (i == 0 || from.muffle != to.muffle) {
                float g = tanf(PIP_PI * 20000 / PIP__AUDIO_RATE * expf(-4.6f * muffle));      // 20000 Hz down to 200
                a1 = 1 / (1 + g * (g + 1.41421f));
                a2 = g * a1;
                a3 = g * a2;
            }
            if (i == 0 && from.muffle == 0) for (int c = 0; c < 2; c++) { p.low[c] = s[c]; p.band[c] = 0; }     // as if it had been running
            for (int c = 0; c < 2; c++) {
                float d = s[c] - p.low[c], band = a1 * p.band[c] + a2 * d, low = p.low[c] + a2 * p.band[c] + a3 * d;
                p.band[c] = 2 * band - p.band[c];
                p.low[c] = 2 * low - p.low[c];
                s[c] += (low - s[c]) * blend;
            }
        }
        out[i * 2]     += s[0] * (from.left + (to.left - from.left) * t);
        out[i * 2 + 1] += s[1] * (from.right + (to.right - from.right) * t);
        at += from.step + (to.step - from.step) * t;
        if (!pip__wrap(at, v)) { p.ended = true; break; }
    }
    p.at = at;
    p.now = to;
}

// Turns the whole down just before it would get too loud, and slowly up again. It hears everything 2.7 ms ahead: the gain
// is the lowest that any sample in that time needs, averaged over the same time, so it is there when the peak is.
static struct {
    static constexpr int AHEAD = 128;
    float    waiting[AHEAD][2], needs[AHEAD], gains[AHEAD];
    uint32_t lowest[AHEAD], first, last;        // the times of ever higher needs; the first is the lowest of all
    uint32_t time;
    float    gain;
    double   sum;
    bool     started;

    void run(float* out, int count) {
        if (!started) { started = true; gain = 1; sum = AHEAD; for (float& g : gains) g = 1; }
        for (int i = 0; i < count; i++, time++) {
            uint32_t slot = time % AHEAD;
            float peak = fmaxf(fabsf(out[i * 2]), fabsf(out[i * 2 + 1])), need = peak > 0.98f ? 0.98f / peak : 1;
            if (first != last && time - lowest[first % AHEAD] >= AHEAD) first++;
            while (first != last && needs[lowest[(last - 1) % AHEAD] % AHEAD] >= need) last--;
            needs[slot] = need;
            lowest[last++ % AHEAD] = time;
            float low = needs[lowest[first % AHEAD] % AHEAD];
            gain = low < gain ? low : gain + (low - gain) * (1 / (0.2f * PIP__AUDIO_RATE));
            sum += (double)gain - gains[slot];
            gains[slot] = gain;
            waiting[slot][0] = out[i * 2];
            waiting[slot][1] = out[i * 2 + 1];
            const float* ready = waiting[(time + 1) % AHEAD];
            for (int c = 0; c < 2; c++) out[i * 2 + c] = fminf(fmaxf(ready[c] * (float)(sum / AHEAD), -1), 1);
        }
    }
} pip__limiter;

static void pip__mix_block(float* out, int count) {
    memset(out, 0, sizeof(float) * 2 * count);
    if (pip__middle_box & 4) pip__mixer_box = pip__middle_box.exchange(pip__mixer_box) & 3;
    const pip__orders& orders = pip__boxes[pip__mixer_box];

    struct entry { const pip__voice_order* order; pip__playing* voice; pip__heard to; };
    static entry list[PIP__MAX_VOICES];
    int listed = 0;
    auto end = [](pip__playing& p) { p.ended = true; pip__ended[p.handle % PIP__MAX_VOICES] = p.handle; };
    for (uint32_t i = 0; i < orders.count; i++) {
        const pip__voice_order& v = orders.voices[i];
        pip__playing& p = pip__voices[v.handle % PIP__MAX_VOICES];
        if (p.handle != v.handle) p = { .handle = v.handle, .fade = v.desc.fade > 0 ? 0.0f : 1.0f };
        if (p.ended) continue;
        bool paused = orders.waiting || v.desc.paused || orders.settings.groups[v.desc.group].paused;
        if (paused && p.now.left == 0 && p.now.right == 0) { if (v.stopping) end(p); continue; }        // stands still

        float start = p.fade, seconds = v.stopping ? v.stop_fade : v.desc.fade;
        float change = seconds > 0 ? count / (seconds * PIP__AUDIO_RATE) : 1;
        p.fade = v.stopping ? fmaxf(p.fade - change, 0) : fminf(p.fade + change, 1);
        pip__heard to = pip__hear(orders.settings, v.desc);
        if (!p.started) { p.now = to; p.now.left *= start; p.now.right *= start; }       // at once: a drum must not fade in
        to.left  *= paused ? 0 : p.fade;
        to.right *= paused ? 0 : p.fade;
        list[listed++] = { &v, &p, to };
    }

    auto loudness = [](const entry& e) { return fmaxf(e.to.left, e.to.right); };
    if (listed > (int)PIP__MAX_HEARD)
        std::nth_element(list, list + PIP__MAX_HEARD, list + listed, [&](const entry& a, const entry& b) { return loudness(a) > loudness(b); });
    for (int i = 0; i < listed; i++) {
        auto& [order, p, to] = list[i];
        if (i >= (int)PIP__MAX_HEARD) { to.left = to.right = 0; if (!p->started) p->now.left = p->now.right = 0; }
        p->started = true;
        if (fmaxf(fmaxf(to.left, to.right), fmaxf(p->now.left, p->now.right)) >= PIP__UNHEARD) pip__mix_voice(*p, *order, to, out, count);
        else {
            p->at += (double)to.step * count;
            p->now = to;
            p->ended = !pip__wrap(p->at, *order);
        }
        if (p->ended || (order->stopping && p->fade == 0)) end(*p);
    }
    pip__limiter.run(out, count);
}

// The next `frames` frames of all sound, left and right in turn.
static void pip__mix(float* out, int frames) {
    for (int done = 0, count; done < frames; done += count) {
        count = std::min(frames - done, PIP__MIX_BLOCK);
        pip__mix_block(out + done * 2, count);
    }
}

#endif // PIP_MIXER_IMPL
