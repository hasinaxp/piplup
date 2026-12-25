// piplup - writes PNG images. From pix, with real compression.
#ifndef PIP_PNG_WRITER_HPP
#define PIP_PNG_WRITER_HPP
#include "../platform/platform.hpp"

// `pixels` is tightly packed, 8 bits per channel, top row first. channels: 3 = RGB, 4 = RGBA.
bool pip_save_image(const char* png_path, const void* pixels, int width, int height, int channels = 4);

#endif // PIP_PNG_WRITER_HPP

// ============================================================================
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_PNG_WRITER_IMPL)
#define PIP_PNG_WRITER_IMPL

// zlib stream with one block of fixed Huffman codes. Repeats are found through a table holding
// the last place each 3-byte sequence was seen: quick, and enough for screenshots.
static std::vector<uint8_t> pip__deflate(const std::vector<uint8_t>& data) {
    std::vector<uint8_t> out = { 0x78, 0x01 };
    uint64_t buffer = 0;
    int count = 0;
    auto put = [&](uint32_t value, int bits) {
        buffer |= (uint64_t)value << count;
        for (count += bits; count >= 8; count -= 8, buffer >>= 8) out.push_back((uint8_t)buffer);
    };
    auto put_code = [&](uint32_t code, int bits) {      // Huffman codes go highest bit first
        uint32_t reversed = 0;
        for (int i = 0; i < bits; i++) reversed |= (code >> i & 1) << (bits - 1 - i);
        put(reversed, bits);
    };
    auto put_symbol = [&](uint32_t s) {
        if (s < 144) put_code(0x30 + s, 8);
        else if (s < 256) put_code(0x190 + s - 144, 9);
        else if (s < 280) put_code(s - 256, 7);
        else put_code(0xC0 + s - 280, 8);
    };
    // Lengths and distances share one scheme: a bucket, then the offset inside it in extra bits.
    auto bucket = [](uint32_t value, int direct_bits, uint32_t& extra, int& extra_bits) {
        extra_bits = 0;
        while (value >> extra_bits >= 2u << direct_bits) extra_bits++;
        extra = value & ((1u << extra_bits) - 1);
        return (extra_bits << direct_bits) + (value >> extra_bits);
    };

    put(1, 1);      // the last block
    put(1, 2);      // fixed codes
    std::vector<int64_t> seen(1 << 16, -1);
    for (size_t i = 0; i < data.size();) {
        size_t length = 0, distance = 0;
        if (i + 3 <= data.size()) {
            uint32_t hash = (data[i] | data[i + 1] << 8 | (uint32_t)data[i + 2] << 16) * 2654435761u >> 16;
            int64_t previous = seen[hash];
            seen[hash] = (int64_t)i;
            if (previous >= 0 && i - previous <= 32768) {
                size_t most = std::min<size_t>(258, data.size() - i);
                while (length < most && data[previous + length] == data[i + length]) length++;
                distance = i - previous;
            }
        }
        if (length < 3) { put_symbol(data[i++]); continue; }
        uint32_t extra;
        int extra_bits;
        if (length == 258) put_symbol(285);
        else {
            uint32_t symbol = bucket((uint32_t)length - 3, 2, extra, extra_bits);
            put_symbol(257 + symbol);
            put(extra, extra_bits);
        }
        uint32_t symbol = bucket((uint32_t)distance - 1, 1, extra, extra_bits);
        put_code(symbol, 5);
        put(extra, extra_bits);
        i += length;
    }
    put_symbol(256);
    put(0, 7);      // flush the last partial byte

    uint32_t a = 1, b = 0;      // Adler-32
    for (uint8_t v : data) { a = (a + v) % 65521; b = (b + a) % 65521; }
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back((uint8_t)((b << 16 | a) >> shift));
    return out;
}

bool pip_save_image(const char* path, const void* pixels, int width, int height, int channels) {
    if (!pixels || width <= 0 || height <= 0 || (channels != 3 && channels != 4)) {
        pip__error("pip_save_image needs pixels, a size above 0, and 3 or 4 channels");
        return false;
    }

    // Store each row as differences from its neighbours, whichever kind gives the smallest numbers.
    size_t stride = (size_t)width * channels;
    std::vector<uint8_t> rows, attempt(stride + 1), best;
    for (int y = 0; y < height; y++) {
        const uint8_t* now = (const uint8_t*)pixels + y * stride;
        const uint8_t* above = y ? now - stride : nullptr;
        size_t best_cost = SIZE_MAX;
        for (int filter : { 0, 1, 2, 4 }) {
            size_t cost = 0;
            attempt[0] = (uint8_t)filter;
            for (size_t x = 0; x < stride; x++) {
                uint8_t a = x >= (size_t)channels ? now[x - channels] : 0, b = above ? above[x] : 0;
                uint8_t c = above && x >= (size_t)channels ? above[x - channels] : 0;
                uint8_t guess = filter == 1 ? a : filter == 2 ? b : filter == 4 ? pip__paeth(a, b, c) : 0;
                attempt[x + 1] = (uint8_t)(now[x] - guess);
                cost += abs((int8_t)attempt[x + 1]);
            }
            if (cost < best_cost) { best_cost = cost; best = attempt; }
        }
        rows.insert(rows.end(), best.begin(), best.end());
    }

    uint32_t table[256];
    for (uint32_t i = 0; i < 256; i++) {
        table[i] = i;
        for (int k = 0; k < 8; k++) table[i] = table[i] & 1 ? 0xEDB88320u ^ table[i] >> 1 : table[i] >> 1;
    }
    std::vector<uint8_t> file = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
    auto put32 = [&](uint32_t v) { for (int shift = 24; shift >= 0; shift -= 8) file.push_back((uint8_t)(v >> shift)); };
    auto chunk = [&](const char* name, const std::vector<uint8_t>& data) {
        put32((uint32_t)data.size());
        size_t start = file.size();
        file.insert(file.end(), name, name + 4);
        file.insert(file.end(), data.begin(), data.end());
        uint32_t crc = ~0u;
        for (size_t i = start; i < file.size(); i++) crc = table[(crc ^ file[i]) & 255] ^ crc >> 8;
        put32(~crc);
    };
    auto byte = [](int v, int shift) { return (uint8_t)(v >> shift); };
    chunk("IHDR", { byte(width, 24), byte(width, 16), byte(width, 8), byte(width, 0),
                    byte(height, 24), byte(height, 16), byte(height, 8), byte(height, 0),
                    8, (uint8_t)(channels == 4 ? 6 : 2), 0, 0, 0 });
    chunk("IDAT", pip__deflate(rows));
    chunk("IEND", {});

    bool ok = pip__platform_write_file(path, file.data(), file.size());
    if (!ok) pip__error("could not write '%s': does the folder exist?", path);
    return ok;
}

#endif // PIP_PNG_WRITER_IMPL
