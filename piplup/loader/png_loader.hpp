// piplup - PNG images from files or memory. From pix, with table-driven inflate and every PNG
// type: 1 to 16 bits per channel, grey, RGB, palette, transparency, interlaced.
#ifndef PIP_PNG_LOADER_HPP
#define PIP_PNG_LOADER_HPP
#include "../platform/platform.hpp"

struct pip_image {
    int      width, height;
    uint8_t* pixels;        // RGBA, 8 bits each, top row first. Null when loading failed.
};

pip_image pip_load_image(const char* png_path);                     // reports why when it fails
pip_image pip_load_image_memory(const void* png, size_t size);
void      pip_free_image(pip_image& image);

#endif // PIP_PNG_LOADER_HPP

// ============================================================================
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_PNG_LOADER_IMPL)
#define PIP_PNG_LOADER_IMPL

// ---- inflate (RFC 1951) ----
struct pip__bits {
    const uint8_t *at, *end;
    uint64_t buffer;        // next bits, lowest first
    int count;              // how many are in `buffer`
    int past_end;           // zero bytes invented after the data ran out

    // Leaves at least 56 bits, more than any one symbol with its extras needs.
    void refill() {
        while (count <= 56) {
            uint64_t byte = 0;
            if (at < end) byte = *at++; else past_end++;
            buffer |= byte << count;
            count += 8;
        }
    }
    uint32_t take(int n) {
        uint32_t value = (uint32_t)(buffer & ((1ull << n) - 1));
        buffer >>= n;
        count -= n;
        return value;
    }
    bool truncated() const { return past_end * 8 > count; }     // used bits that were never there
};

#define PIP__HUFFMAN_FAST 10
struct pip__huffman {
    uint16_t fast[1 << PIP__HUFFMAN_FAST];  // the next 10 bits -> symbol << 4 | length; 0 = a longer code
    uint16_t counts[16];                    // codes of each length
    uint16_t symbols[288];                  // sorted by code

    bool build(const uint8_t* lengths, int n) {
        memset(this, 0, sizeof *this);
        for (int i = 0; i < n; i++) counts[lengths[i]]++;
        counts[0] = 0;
        uint16_t offsets[16] = {}, next_code[16] = {};
        for (int length = 1; length < 16; length++) {
            offsets[length] = offsets[length - 1] + counts[length - 1];
            next_code[length] = (uint16_t)((next_code[length - 1] + counts[length - 1]) << 1);
            if (next_code[length] + counts[length] > 1 << length) return false;    // more codes than fit
        }
        for (int symbol = 0; symbol < n; symbol++) {
            int length = lengths[symbol];
            if (!length) continue;
            symbols[offsets[length]++] = (uint16_t)symbol;
            uint32_t code = next_code[length]++, reversed = 0;
            if (length > PIP__HUFFMAN_FAST) continue;
            for (int i = 0; i < length; i++) reversed |= (code >> i & 1) << (length - 1 - i);
            for (uint32_t i = reversed; i < 1 << PIP__HUFFMAN_FAST; i += 1 << length) fast[i] = (uint16_t)(symbol << 4 | length);
        }
        return true;
    }

    int decode(pip__bits& bits) const {
        uint16_t entry = fast[bits.buffer & ((1 << PIP__HUFFMAN_FAST) - 1)];
        if (entry) { bits.take(entry & 15); return entry >> 4; }
        int code = 0, first = 0, index = 0;
        for (int length = 1; length < 16; length++) {
            code |= (int)(bits.buffer >> (length - 1) & 1);
            if (code - first < counts[length]) { bits.take(length); return symbols[index + code - first]; }
            index += counts[length];
            first = (first + counts[length]) << 1;
            code <<= 1;
        }
        return -1;
    }
};

// Fills `out` exactly; false if the data is damaged or gives a different amount.
static bool pip__inflate(const uint8_t* data, size_t size, std::vector<uint8_t>& out) {
    static const uint16_t length_base[] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
    static const uint8_t  length_bits[] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
    static const uint16_t distance_base[] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
    static const uint8_t  distance_bits[] = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };

    if (size < 2 || (data[0] & 15) != 8 || (data[1] & 0x20)) return false;     // zlib header: deflate, no dictionary
    pip__bits bits{ data + 2, data + size };
    size_t o = 0;
    pip__huffman literals, distances;
    for (bool last = false; !last;) {
        bits.refill();
        last = bits.take(1);
        uint32_t type = bits.take(2);
        if (type == 3) return false;

        if (type == 0) {        // stored as is
            bits.take(bits.count & 7);      // up to a whole byte
            bits.refill();
            uint32_t length = bits.take(16), check = bits.take(16);
            if (length != (check ^ 0xFFFF) || length > out.size() - o) return false;
            for (; length; length--) {
                if (!bits.count) bits.refill();
                out[o++] = (uint8_t)bits.take(8);
            }
            if (bits.truncated()) return false;
            continue;
        }

        uint8_t lengths[320] = {};
        if (type == 1) {        // the fixed codes
            memset(lengths, 8, 144);
            memset(lengths + 144, 9, 112);
            memset(lengths + 256, 7, 24);
            memset(lengths + 280, 8, 8);
            literals.build(lengths, 288);
            memset(lengths, 5, 30);
            distances.build(lengths, 30);
        } else {                // codes sent with the block, themselves compressed
            static const uint8_t order[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
            int literal_count = bits.take(5) + 257, distance_count = bits.take(5) + 1, code_count = bits.take(4) + 4;
            if (literal_count > 286 || distance_count > 30) return false;
            uint8_t code_lengths[19] = {};
            for (int i = 0; i < code_count; i++) { bits.refill(); code_lengths[order[i]] = (uint8_t)bits.take(3); }
            pip__huffman codes;
            if (!codes.build(code_lengths, 19)) return false;
            for (int n = 0, total = literal_count + distance_count; n < total;) {
                bits.refill();
                int symbol = codes.decode(bits), repeat = 1;
                uint8_t value = 0;
                if (symbol < 0 || (symbol == 16 && !n)) return false;
                if (symbol < 16)       value = (uint8_t)symbol;
                else if (symbol == 16) { value = lengths[n - 1]; repeat = 3 + bits.take(2); }
                else if (symbol == 17) repeat = 3 + bits.take(3);
                else                   repeat = 11 + bits.take(7);
                if (n + repeat > total) return false;
                while (repeat--) lengths[n++] = value;
            }
            if (!literals.build(lengths, literal_count) || !distances.build(lengths + literal_count, distance_count)) return false;
        }

        for (;;) {
            bits.refill();
            int symbol = literals.decode(bits);
            if (symbol == 256) break;
            if (symbol < 0 || symbol > 285 || bits.truncated() || o == out.size()) return false;
            if (symbol < 256) { out[o++] = (uint8_t)symbol; continue; }
            size_t length = length_base[symbol - 257] + bits.take(length_bits[symbol - 257]);
            symbol = distances.decode(bits);
            if (symbol < 0 || symbol > 29) return false;
            size_t distance = distance_base[symbol] + bits.take(distance_bits[symbol]);
            if (distance > o || length > out.size() - o) return false;
            for (; length; length--, o++) out[o] = out[o - distance];       // may overlap itself, so byte by byte
        }
        if (bits.truncated()) return false;
    }
    return o == out.size();
}

// ---- PNG ----
static uint8_t pip__paeth(int a, int b, int c) {
    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    return (uint8_t)(pa <= pb && pa <= pc ? a : pb <= pc ? b : c);
}

// Null on success, otherwise what is wrong with the file.
static const char* pip__decode_png(const uint8_t* file, size_t size, pip_image& image) {
    if (size < 8 || memcmp(file, "\x89PNG\r\n\x1a\n", 8)) return "not a PNG file";
    auto big_endian = [](const uint8_t* p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; };

    uint32_t width = 0, height = 0;
    int depth = 0, type = 0, interlaced = 0;
    uint8_t palette[256][4];
    memset(palette, 255, sizeof palette);
    int key[3] = { -1, -1, -1 };            // the one colour that is transparent, if any
    std::vector<uint8_t> packed;
    for (size_t p = 8; p + 12 <= size;) {
        uint32_t length = big_endian(file + p);
        const uint8_t *name = file + p + 4, *data = file + p + 8;
        if (length > size - p - 12) return "the file is cut short";
        if (!memcmp(name, "IHDR", 4) && length >= 13) {
            width = big_endian(data);
            height = big_endian(data + 4);
            depth = data[8]; type = data[9]; interlaced = data[12];
        } else if (!memcmp(name, "PLTE", 4)) {
            for (uint32_t i = 0; i < length / 3 && i < 256; i++) memcpy(palette[i], data + i * 3, 3);
        } else if (!memcmp(name, "tRNS", 4)) {
            if (type == 3) for (uint32_t i = 0; i < length && i < 256; i++) palette[i][3] = data[i];
            else for (uint32_t i = 0; i < 3 && i * 2 + 1 < length; i++) key[i] = data[i * 2] << 8 | data[i * 2 + 1];
        } else if (!memcmp(name, "IDAT", 4)) {
            packed.insert(packed.end(), data, data + length);
        } else if (!memcmp(name, "IEND", 4)) break;
        p += 12 + (size_t)length;
    }
    if (!width || !height || width > 16384 || height > 16384) return "its size is missing or over 16384 pixels";
    int channels = type == 0 || type == 3 ? 1 : type == 2 ? 3 : type == 4 ? 2 : type == 6 ? 4 : 0;
    bool depth_ok = depth == 8 || (depth == 16 && type != 3) || ((depth == 1 || depth == 2 || depth == 4) && channels == 1);
    if (!channels || !depth_ok || interlaced > 1) return "its header is not valid";

    // An interlaced image is seven smaller ones, each a sparse grid over the picture.
    struct Pass { uint32_t x, y, step_x, step_y; };
    static const Pass adam7[] = { {0,0,8,8}, {4,0,8,8}, {0,4,4,8}, {2,0,4,4}, {0,2,2,4}, {1,0,2,2}, {0,1,1,2} };
    static const Pass whole[] = { {0,0,1,1} };
    const Pass* passes = interlaced ? adam7 : whole;
    int pass_count = interlaced ? 7 : 1;
    auto columns = [&](const Pass& p) { return width > p.x ? (width - p.x + p.step_x - 1) / p.step_x : 0; };
    auto rows    = [&](const Pass& p) { return height > p.y ? (height - p.y + p.step_y - 1) / p.step_y : 0; };
    auto stride  = [&](const Pass& p) { return ((size_t)columns(p) * channels * depth + 7) / 8; };

    size_t raw_size = 0;
    for (int i = 0; i < pass_count; i++)
        if (columns(passes[i])) raw_size += (stride(passes[i]) + 1) * rows(passes[i]);
    if (raw_size / 1100 > packed.size()) return "the file is cut short";   // deflate can't shrink more than that
    std::vector<uint8_t> raw(raw_size);
    if (!pip__inflate(packed.data(), packed.size(), raw)) return "its compressed data is damaged";

    uint8_t* pixels = (uint8_t*)malloc((size_t)width * height * 4);
    if (!pixels) return "out of memory";
    size_t pixel_bytes = std::max(channels * depth / 8, 1);
    int highest = (1 << std::min(depth, 8)) - 1;
    uint8_t* line = raw.data();
    for (int i = 0; i < pass_count; i++) {
        const Pass& pass = passes[i];
        size_t bytes = stride(pass);
        const uint8_t* above = nullptr;
        for (uint32_t row = 0; columns(pass) && row < rows(pass); row++, line += bytes + 1) {
            uint8_t* now = line + 1;
            // undo the row's filter: each byte was stored as the difference from its neighbours
            for (size_t x = 0; x < bytes; x++) {
                uint8_t a = x >= pixel_bytes ? now[x - pixel_bytes] : 0, b = above ? above[x] : 0;
                uint8_t c = above && x >= pixel_bytes ? above[x - pixel_bytes] : 0;
                switch (line[0]) {
                    case 1: now[x] += a; break;
                    case 2: now[x] += b; break;
                    case 3: now[x] += (uint8_t)((a + b) / 2); break;
                    case 4: now[x] += pip__paeth(a, b, c); break;
                }
            }
            above = now;

            for (uint32_t column = 0; column < columns(pass); column++) {
                int full[4];        // as stored, up to 16 bits
                uint8_t s[4];       // reduced to 8
                for (int ch = 0; ch < channels; ch++) {
                    size_t n = (size_t)column * channels + ch;
                    if (depth == 8) full[ch] = s[ch] = now[n];
                    else if (depth == 16) { full[ch] = now[n * 2] << 8 | now[n * 2 + 1]; s[ch] = now[n * 2]; }
                    else {
                        full[ch] = now[n * depth / 8] >> (8 - depth - n * depth % 8) & highest;
                        s[ch] = (uint8_t)(type == 3 ? full[ch] : full[ch] * 255 / highest);
                    }
                }
                uint8_t* out = pixels + ((size_t)(pass.y + row * pass.step_y) * width + pass.x + column * pass.step_x) * 4;
                bool grey = channels <= 2;
                if (type == 3) { memcpy(out, palette[s[0]], 4); continue; }
                out[0] = s[0];
                out[1] = grey ? s[0] : s[1];
                out[2] = grey ? s[0] : s[2];
                out[3] = channels == 2 ? s[1] : channels == 4 ? s[3] : 255;
                if (key[0] == full[0] && (type == 0 || (type == 2 && key[1] == full[1] && key[2] == full[2]))) out[3] = 0;
            }
        }
    }
    image = { (int)width, (int)height, pixels };
    return nullptr;
}

pip_image pip_load_image_memory(const void* png, size_t size) {
    pip_image image = {};
    if (const char* problem = pip__decode_png((const uint8_t*)png, size, image)) pip__error("could not decode a PNG: %s", problem);
    return image;
}

pip_image pip_load_image(const char* path) {
    pip_image image = {};
    std::vector<uint8_t> file;
    if (!pip__platform_read_file(path, file)) {
        std::error_code ignored;
        pip__error("could not open image '%s' (looking from %s)", path, std::filesystem::current_path(ignored).string().c_str());
    } else if (const char* problem = pip__decode_png(file.data(), file.size(), image)) {
        pip__error("could not load image '%s': %s", path, problem);
    }
    return image;
}

void pip_free_image(pip_image& image) {
    free(image.pixels);
    image = {};
}

#endif // PIP_PNG_LOADER_IMPL
