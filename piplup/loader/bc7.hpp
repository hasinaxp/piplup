// piplup - compresses textures to BC7, a quarter of the memory. Every 4x4 pixels become 16 bytes: two colours, and for each
// pixel a step from 0 to 15 between them. (That is mode 6 of the format's eight, the best one for smooth pictures and the
// only one here; blocks where three very different colours meet get a little blurred.) No public API: see texture.hpp.
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_BC7_IMPL)
#define PIP_BC7_IMPL

static const int PIP__BC7_STEPS[16] = { 0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64 };

static void pip__bc7_block(const uint8_t pixels[64], uint8_t out[16]) {
    // the line through the colours along which they differ most
    float mean[4] = {}, spread[4][4] = {}, axis[4] = { 1, 1, 1, 1 };
    for (int i = 0; i < 16; i++) for (int c = 0; c < 4; c++) mean[c] += pixels[i * 4 + c] / 16.0f;
    for (int i = 0; i < 16; i++)
        for (int a = 0; a < 4; a++) for (int b = 0; b < 4; b++) spread[a][b] += (pixels[i * 4 + a] - mean[a]) * (pixels[i * 4 + b] - mean[b]);
    for (int a = 0; a < 4; a++) axis[a] = sqrtf(spread[a][a]) + 1e-3f;
    for (int a = 1; a < 4; a++) if (spread[0][a] < 0 && spread[0][0] > 0) axis[a] = -axis[a];
    for (int round = 0; round < 6; round++) {
        float next[4] = {}, most = 0;
        for (int a = 0; a < 4; a++) { for (int b = 0; b < 4; b++) next[a] += spread[a][b] * axis[b]; most = fmaxf(most, fabsf(next[a])); }
        if (most < 1e-6f) break;
        for (int a = 0; a < 4; a++) axis[a] = next[a] / most;
    }
    float length = 0, low = 0, high = 0;
    for (float a : axis) length += a * a;
    for (int i = 0; i < 16; i++) {
        float along = 0;
        for (int c = 0; c < 4; c++) along += (pixels[i * 4 + c] - mean[c]) * axis[c];
        low = fminf(low, along / length);
        high = fmaxf(high, along / length);
    }
    float ends[2][4];
    for (int c = 0; c < 4; c++) { ends[0][c] = mean[c] + axis[c] * low; ends[1][c] = mean[c] + axis[c] * high; }

    int best_error = INT32_MAX, best_ends[2][4] = {}, best_low_bits[2] = {}, best_steps[16] = {};
    for (int round = 0; round < 2; round++) {
        int start_error = best_error;
        for (int low_bits = 0; low_bits < 4; low_bits++) {      // each end has 7 bits a channel, and one last bit for all four
            int low_bit[2] = { low_bits & 1, low_bits >> 1 }, quantised[2][4], full[2][4];
            for (int e = 0; e < 2; e++) for (int c = 0; c < 4; c++) {
                quantised[e][c] = std::clamp((int)floorf((ends[e][c] - low_bit[e]) / 2 + 0.5f), 0, 127);
                full[e][c] = quantised[e][c] * 2 + low_bit[e];
            }
            int palette[16][4], error = 0, steps[16];
            for (int s = 0; s < 16; s++) for (int c = 0; c < 4; c++) palette[s][c] = ((64 - PIP__BC7_STEPS[s]) * full[0][c] + PIP__BC7_STEPS[s] * full[1][c] + 32) >> 6;
            for (int i = 0; i < 16 && error < best_error; i++) {
                int nearest = INT32_MAX;
                for (int s = 0; s < 16; s++) {
                    int off = 0;
                    for (int c = 0; c < 4; c++) { int d = palette[s][c] - pixels[i * 4 + c]; off += d * d; }
                    if (off < nearest) { nearest = off; steps[i] = s; }
                }
                error += nearest;
            }
            if (error >= best_error) continue;
            best_error = error;
            memcpy(best_ends, quantised, sizeof quantised);
            memcpy(best_low_bits, low_bit, sizeof low_bit);
            memcpy(best_steps, steps, sizeof steps);
        }
        if (!best_error || round || start_error == best_error) break;
        // Now that each pixel has its step, which two ends fit those best? Least squares.
        float aa = 0, ab = 0, bb = 0, pa[4] = {}, pb[4] = {};
        for (int i = 0; i < 16; i++) {
            float b = PIP__BC7_STEPS[best_steps[i]] / 64.0f, a = 1 - b;
            aa += a * a; ab += a * b; bb += b * b;
            for (int c = 0; c < 4; c++) { pa[c] += a * pixels[i * 4 + c]; pb[c] += b * pixels[i * 4 + c]; }
        }
        float det = aa * bb - ab * ab;
        if (fabsf(det) < 1e-4f) break;
        for (int c = 0; c < 4; c++) { ends[0][c] = (pa[c] * bb - pb[c] * ab) / det; ends[1][c] = (pb[c] * aa - pa[c] * ab) / det; }
    }
    if (best_steps[0] >= 8) {       // the first step has only 3 bits: turn the line round
        for (int c = 0; c < 4; c++) std::swap(best_ends[0][c], best_ends[1][c]);
        std::swap(best_low_bits[0], best_low_bits[1]);
        for (int& s : best_steps) s = 15 - s;
    }
    memset(out, 0, 16);
    int at = 0;
    auto put = [&](int value, int bits) { for (int b = 0; b < bits; b++, at++) out[at / 8] |= (value >> b & 1) << at % 8; };
    put(1 << 6, 7);
    for (int c = 0; c < 4; c++) for (int e = 0; e < 2; e++) put(best_ends[e][c], 7);
    put(best_low_bits[0], 1);
    put(best_low_bits[1], 1);
    for (int i = 0; i < 16; i++) put(best_steps[i], i ? 4 : 3);
}

// The picture and all its halvings, one after the other. Uses every core.
static std::vector<uint8_t> pip__bc7_levels(const uint8_t* rgba, int width, int height, bool srgb, int& levels) {
    static const std::vector<float> to_linear = [] { std::vector<float> t(256); for (int i = 0; i < 256; i++) { float x = i / 255.0f; t[i] = x <= 0.04045f ? x / 12.92f : powf((x + 0.055f) / 1.055f, 2.4f); } return t; }();
    std::vector<uint8_t> out, picture(rgba, rgba + (size_t)width * height * 4);
    for (levels = 1;; levels++) {
        int across = (width + 3) / 4, down = (height + 3) / 4;
        size_t start = out.size();
        out.resize(start + (size_t)across * down * 16);
        pip__on_all_cores(down, [&](size_t row) {
            for (int x = 0; x < across; x++) {
                uint8_t block[64];
                for (int i = 0; i < 16; i++)
                    memcpy(block + i * 4, &picture[((size_t)std::min((int)row * 4 + i / 4, height - 1) * width + std::min(x * 4 + i % 4, width - 1)) * 4], 4);
                pip__bc7_block(block, &out[start + (row * across + x) * 16]);
            }
        });
        if (width == 1 && height == 1) return out;
        int w = std::max(width / 2, 1), h = std::max(height / 2, 1);
        std::vector<uint8_t> half((size_t)w * h * 4);
        pip__on_all_cores(h, [&](size_t y) {
            for (int x = 0; x < w; x++) for (int c = 0; c < 4; c++) {
                float sum = 0;
                for (int i = 0; i < 4; i++) {
                    uint8_t v = picture[((size_t)std::min((int)y * 2 + i / 2, height - 1) * width + std::min(x * 2 + i % 2, width - 1)) * 4 + c];
                    sum += srgb && c < 3 ? to_linear[v] : v / 255.0f;
                }
                sum /= 4;
                if (srgb && c < 3) sum = sum <= 0.0031308f ? sum * 12.92f : 1.055f * powf(sum, 1 / 2.4f) - 0.055f;
                half[(y * w + x) * 4 + c] = (uint8_t)(sum * 255 + 0.5f);
            }
        });
        picture = std::move(half);
        width = w;
        height = h;
    }
}

#endif // PIP_BC7_IMPL
