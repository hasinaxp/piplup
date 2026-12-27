// piplup - reads and writes WAV files, and changes how many samples per second a sound has. From pix, with more formats
// and a proper resampler. No public API: see audio.hpp. Not read: compressed WAVs (ADPCM and the like), over 2 channels.
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_WAV_IMPL)
#define PIP_WAV_IMPL

struct pip__pcm { std::vector<float> samples; int channels = 0, rate = 0; };

// Returns what is wrong with the file, or null. A file that was cut off plays as far as it goes.
static const char* pip__read_wav(const std::vector<uint8_t>& file, pip__pcm& pcm) {
    auto number = [&](size_t at, int bytes) { uint32_t v = 0; for (int i = 0; i < bytes; i++) v |= (uint32_t)file[at + i] << (i * 8); return v; };
    if (file.size() < 12 || memcmp(&file[0], "RIFF", 4) || memcmp(&file[8], "WAVE", 4)) return "this is not a WAV file";
    uint32_t format = 0, bits = 0, channels = 0, rate = 0;
    size_t data = 0, size = 0;
    for (size_t at = 12; at + 8 <= file.size() && !data;) {
        size_t body = at + 8, length = std::min<size_t>(number(at + 4, 4), file.size() - body);
        if (!memcmp(&file[at], "fmt ", 4) && length >= 16) {
            format = number(body, 2);
            channels = number(body + 2, 2);
            rate = number(body + 4, 4);
            bits = number(body + 14, 2);
            if (format == 0xFFFE && length >= 26) format = number(body + 24, 2);      // the long form of the header
        } else if (!memcmp(&file[at], "data", 4)) { data = body; size = length; }
        at = body + length + (length & 1);
    }
    if (!format || !data) return "it has no sound in it, or is damaged";
    if (channels < 1 || channels > 2) return "it has more than 2 channels: save it as mono or stereo";
    if (rate < 1000 || rate > 768000) return "its sample rate makes no sense, it may be damaged";
    bool whole = format == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32), real = format == 3 && (bits == 32 || bits == 64);
    if (!whole && !real) return "only uncompressed WAVs can be read: save it as 16-bit PCM";
    size_t bytes = bits / 8, count = size / (bytes * channels) * channels;
    if (!count) return "it is empty";
    if (count / channels > INT32_MAX) return "it is too long";
    pcm.channels = (int)channels;
    pcm.rate = (int)rate;
    pcm.samples.resize(count);
    for (size_t i = 0; i < count; i++) {
        size_t at = data + i * bytes;
        float v;
        if (real && bits == 64) { double d; memcpy(&d, &file[at], 8); v = (float)d; }
        else if (real) memcpy(&v, &file[at], 4);
        else if (bits == 8) v = ((int)file[at] - 128) / 128.0f;             // the only size without a sign
        else v = (float)(int32_t)(number(at, (int)bytes) << (32 - bits)) / 2147483648.0f;
        pcm.samples[i] = v;
    }
    return nullptr;
}

// 16 bits per sample, at 48000 Hz
static bool pip__write_wav(const char* path, const std::vector<float>& samples, int channels) {
    uint32_t size = (uint32_t)samples.size() * 2, rate = PIP__AUDIO_RATE, per_second = rate * channels * 2, sixteen = 16, whole = size + 36;
    uint16_t kind[2] = { 1, (uint16_t)channels }, shape[2] = { (uint16_t)(channels * 2), 16 };
    std::vector<uint8_t> file;
    auto add = [&](const void* from, size_t bytes) { file.insert(file.end(), (const uint8_t*)from, (const uint8_t*)from + bytes); };
    add("RIFF", 4); add(&whole, 4); add("WAVEfmt ", 8); add(&sixteen, 4); add(kind, 4); add(&rate, 4); add(&per_second, 4); add(shape, 4);
    add("data", 4); add(&size, 4);
    for (float s : samples) { int16_t v = (int16_t)lrintf(fminf(fmaxf(s, -1), 1) * 32767); add(&v, 2); }
    return pip__platform_write_file(path, file.data(), file.size());
}

// To 48000 Hz, once at loading, so that playing at pitch 1 is an exact copy. Every new sample is a sum of the old ones
// around it, weighted by a sinc: the curve that passes everything up to the highest note both rates can hold and nothing
// above. A Kaiser window cuts it off after 24 swings on each side.
static std::vector<float> pip__resample(const float* in, int frames, int channels, int rate) {
    const int SWINGS = 24, STEPS = 256;                 // the curve is tabulated, STEPS values per swing
    const double BETA = 9;                              // a wider window: less is let through above the limit
    static const std::vector<float> curve = [&] {
        auto bessel = [](double x) { double sum = 1, term = 1; for (int k = 1; k < 40; k++) sum += term *= x * x / (4.0 * k * k); return sum; };
        std::vector<float> c(SWINGS * STEPS + 2, 0.0f);
        for (int i = 0; i < SWINGS * STEPS; i++) {
            double x = (double)i / STEPS, edge = x / SWINGS;
            c[i] = (float)((i ? sin(PIP_PI * x) / (PIP_PI * x) : 1) * bessel(BETA * sqrt(1 - edge * edge)) / bessel(BETA));
        }
        return c;
    }();
    // A loop must stay seamless, so its new length has to be a whole number: the rate is bent by less than half a sample.
    const int64_t count = std::max<int64_t>(1, llround((double)frames * PIP__AUDIO_RATE / rate));
    const double  step = (double)frames / count, limit = std::min(1.0, 1 / step) * 0.93;      // the last bit is for the curve to fall off in
    const int     reach = (int)ceil(SWINGS / limit);
    // What lies beyond the ends: for a loop its other end, else silence. It is a loop if it is loud right up to both ends.
    float most = 0, head = 0, tail = 0;
    for (int64_t i = 0; i < (int64_t)frames * channels; i++) most = fmaxf(most, fabsf(in[i]));
    for (int i = 0; i < std::min(frames, 32) * channels; i++) { head = fmaxf(head, fabsf(in[i])); tail = fmaxf(tail, fabsf(in[(int64_t)frames * channels - 1 - i])); }
    const bool around = fminf(head, tail) > most * 0.01f;

    std::vector<float> out((size_t)count * channels);
    const int64_t PIECE = 16384;
    pip__on_all_cores((size_t)((count + PIECE - 1) / PIECE), [&](size_t piece) {
        for (int64_t n = (int64_t)piece * PIECE, end = std::min(n + PIECE, count); n < end; n++) {
            double at = n * step, total = 0, sum[2] = {};
            int64_t middle = (int64_t)at;
            for (int64_t k = middle - reach; k <= middle + reach + 1; k++) {
                double x = fabs(at - (double)k) * limit * STEPS;
                if (x >= SWINGS * STEPS) continue;
                int i = (int)x;
                double weight = curve[i] + (curve[i + 1] - curve[i]) * (x - i);
                total += weight;
                int64_t from = k;
                if (from < 0 || from >= frames) {
                    if (!around) continue;
                    from = (from % frames + frames) % frames;
                }
                for (int c = 0; c < channels; c++) sum[c] += weight * in[from * channels + c];
            }
            for (int c = 0; c < channels; c++) out[(size_t)n * channels + c] = (float)(sum[c] / total);
        }
    });
    return out;
}

#endif // PIP_WAV_IMPL
