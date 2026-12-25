// piplup - TrueType fonts, turned into signed distance fields (sharp at any size). From pix, but
// any character works, not a fixed 128: each is read from the file the first time it is used.
#ifndef PIP_FONT_HPP
#define PIP_FONT_HPP
#include "../platform/platform.hpp"

struct pip_font { uint32_t id; };       // {} is the system's default font

// .ttf or .ttc with TrueType outlines. Returns {} and reports why when it can't be used.
// Characters are placed one by one, left to right: scripts that join or reorder letters
// (Bengali, Hindi, Arabic) come out wrong, and there is no kerning.
pip_font pip_load_font(const char* path);

#endif // PIP_FONT_HPP

// ============================================================================
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_FONT_IMPL)
#define PIP_FONT_IMPL

#define PIP__GLYPH_SIZE 48.0f       // atlas pixels from the font's highest to lowest point
#define PIP__GLYPH_SPREAD 6         // how far from the outline distances are stored, in atlas pixels
#define PIP__ATLAS_SIZE 2048        // shortcut: one fixed atlas, about 1,500 characters; add pages when a game needs more

struct pip__glyph {
    int   x, y, width, height;      // in the atlas; width 0 = nothing to draw
    float left, top;                // from the pen on the baseline to the rectangle's corner, y down
    float advance;                  // how far the pen moves. All in atlas pixels.
};

struct pip__font_file {
    std::vector<uint8_t> data;
    size_t loca, glyf, hmtx, cmap;  // offsets of the tables
    int    long_loca, glyph_count, metric_count;
    float  scale, ascent, line_height;
    std::unordered_map<uint32_t, pip__glyph> glyphs;    // by character

    // Every read goes through here, so a damaged font gives odd shapes, not a crash.
    int u8(size_t at) const  { return at < data.size() ? data[at] : 0; }
    int u16(size_t at) const { return u8(at) << 8 | u8(at + 1); }
    int i16(size_t at) const { return (int16_t)u16(at); }
    uint32_t u32(size_t at) const { return (uint32_t)u16(at) << 16 | u16(at + 2); }
};

static struct {
    std::vector<pip__font_file> files;      // index = font id
    std::vector<uint8_t> atlas;             // one byte per pixel, 128 = on the outline, above = inside
    int  shelf_x, shelf_y, shelf_height;    // glyphs are packed left to right in rows
    int  dirty_top, dirty_bottom;           // rows the GPU does not have yet
} pip__fonts;

static size_t pip__font_table(const pip__font_file& f, const char* name) {
    size_t start = f.data.size() > 16 && !memcmp(f.data.data(), "ttcf", 4) ? f.u32(12) : 0;     // a collection: its first font
    for (int i = 0; i < f.u16(start + 4); i++) {
        size_t entry = start + 12 + (size_t)i * 16;
        if (entry + 16 <= f.data.size() && !memcmp(&f.data[entry], name, 4)) return f.u32(entry + 8);
    }
    return 0;
}

// The table mapping characters to glyphs: the one covering most of Unicode.
static size_t pip__pick_cmap(const pip__font_file& f, size_t cmap) {
    size_t best = 0;
    int best_score = -1;
    for (int i = 0; i < f.u16(cmap + 2); i++) {
        size_t entry = cmap + 4 + (size_t)i * 8, table = cmap + f.u32(entry + 4);
        int platform = f.u16(entry), format = f.u16(table), score = -1;
        if (format == 12) score = 3;
        else if (format == 4) score = platform == 3 || platform == 0 ? 2 : 1;
        else if (format == 0 || format == 6) score = 0;
        if (score > best_score) { best_score = score; best = table; }
    }
    return best;
}

static int pip__glyph_index(const pip__font_file& f, uint32_t character) {
    size_t c = f.cmap;
    switch (c ? f.u16(c) : -1) {
        case 0: return character < 256 ? f.u8(c + 6 + character) : 0;
        case 4: {
            int segments = f.u16(c + 6) / 2;
            size_t ends = c + 14, starts = ends + segments * 2 + 2, deltas = starts + segments * 2, ranges = deltas + segments * 2;
            if (character > 0xFFFF) return 0;
            for (size_t i = 0; i < (size_t)segments * 2; i += 2) {
                if (character > (uint32_t)f.u16(ends + i)) continue;
                uint32_t start = f.u16(starts + i);
                if (character < start) return 0;
                int range = f.u16(ranges + i);
                int glyph = range ? f.u16(ranges + i + range + (character - start) * 2) : (int)character;
                return glyph ? (glyph + f.u16(deltas + i)) & 0xFFFF : 0;
            }
            return 0;
        }
        case 6: {
            uint32_t first = f.u16(c + 6), count = f.u16(c + 8);
            return character >= first && character - first < count ? f.u16(c + 10 + (character - first) * 2) : 0;
        }
        case 12: {
            uint32_t low = 0, high = f.u32(c + 12);     // sorted groups: binary search
            while (low < high) {
                uint32_t middle = low + (high - low) / 2;
                size_t group = c + 16 + (size_t)middle * 12;
                if (character < f.u32(group)) high = middle;
                else if (character > f.u32(group + 4)) low = middle + 1;
                else return (int)(f.u32(group + 8) + character - f.u32(group));
            }
            return 0;
        }
    }
    return 0;
}

// ---- outlines ----
struct pip__outline_point { float x, y; bool on_curve, ends_contour; };
struct pip__edge { vec2 a, b; };

// Adds a glyph's points, transformed by x' = a*x + c*y + dx, y' = b*x + d*y + dy.
static void pip__read_outline(const pip__font_file& f, int glyph, std::vector<pip__outline_point>& points,
                              float a, float b, float c, float d, float dx, float dy, int depth) {
    if (glyph < 0 || glyph >= f.glyph_count || depth > 4 || points.size() > 20000) return;
    size_t start = f.long_loca ? f.u32(f.loca + (size_t)glyph * 4)     : f.u16(f.loca + (size_t)glyph * 2) * 2u;
    size_t end   = f.long_loca ? f.u32(f.loca + (size_t)glyph * 4 + 4) : f.u16(f.loca + (size_t)glyph * 2 + 2) * 2u;
    if (end <= start || f.glyf + end > f.data.size()) return;      // empty, like a space
    size_t p = f.glyf + start;
    end += f.glyf;
    int contours = f.i16(p);
    p += 10;

    if (contours < 0) {     // built from other glyphs, like an accented letter
        for (int flags = 0x20; flags & 0x20 && p < end;) {
            flags = f.u16(p);
            int part = f.u16(p + 2);
            p += 4;
            bool words = flags & 1, offsets = flags & 2;
            float ox = 0, oy = 0;
            if (offsets) { ox = (float)(words ? f.i16(p) : (int8_t)f.u8(p)); oy = (float)(words ? f.i16(p + 2) : (int8_t)f.u8(p + 1)); }
            p += words ? 4 : 2;
            auto fraction = [&] { float v = f.i16(p) / 16384.0f; p += 2; return v; };
            float ma = 1, mb = 0, mc = 0, md = 1;
            if (flags & 0x08)      ma = md = fraction();
            else if (flags & 0x40) { ma = fraction(); md = fraction(); }
            else if (flags & 0x80) { ma = fraction(); mb = fraction(); mc = fraction(); md = fraction(); }
            pip__read_outline(f, part, points, ma * a + mb * c, ma * b + mb * d, mc * a + md * c, mc * b + md * d,
                              ox * a + oy * c + dx, ox * b + oy * d + dy, depth + 1);
        }
        return;
    }
    if (!contours) return;

    size_t contour_ends = p;
    int count = f.u16(p + (size_t)(contours - 1) * 2) + 1;
    p += (size_t)contours * 2;
    p += 2 + f.u16(p);      // skip the hinting program
    std::vector<uint8_t> flags;
    while ((int)flags.size() < count) {
        if (p >= end) return;
        uint8_t flag = (uint8_t)f.u8(p++);
        flags.insert(flags.end(), 1 + (flag & 8 ? f.u8(p++) : 0), flag);
    }
    std::vector<int> xs(count), ys(count);
    auto read_axis = [&](std::vector<int>& out, int short_bit, int same_bit) {      // stored as steps from the last point
        int value = 0;
        for (int i = 0; i < count; i++) {
            if (flags[i] & short_bit) value += flags[i] & same_bit ? f.u8(p) : -f.u8(p), p += 1;
            else if (!(flags[i] & same_bit)) value += f.i16(p), p += 2;
            out[i] = value;
        }
    };
    read_axis(xs, 2, 16);
    read_axis(ys, 4, 32);
    size_t first = points.size();
    for (int i = 0; i < count; i++)
        points.push_back({ xs[i] * a + ys[i] * c + dx, xs[i] * b + ys[i] * d + dy, (flags[i] & 1) != 0, false });
    for (int i = 0; i < contours; i++) {
        int last = f.u16(contour_ends + (size_t)i * 2);
        if (last < count) points[first + last].ends_contour = true;
    }
    points.back().ends_contour = true;
}

// Turns contours of straight lines and quadratic curves into short straight edges.
static std::vector<pip__edge> pip__flatten(const std::vector<pip__outline_point>& points) {
    std::vector<pip__edge> edges;
    auto middle = [](pip__outline_point p, pip__outline_point q) { return vec2{ (p.x + q.x) / 2, (p.y + q.y) / 2 }; };
    for (size_t start = 0, end; start < points.size(); start = end) {
        for (end = start; !points[end++].ends_contour;) {}
        size_t n = end - start;
        if (n < 2) continue;
        auto at = [&](size_t i) { return points[start + i % n]; };
        size_t first = 0;
        while (first < n && !at(first).on_curve) first++;
        bool all_curves = first == n;       // no point lies on the outline: start halfway between two
        if (all_curves) first = 0;
        vec2 pen = all_curves ? middle(at(n - 1), at(0)) : vec2{ at(first).x, at(first).y };
        for (size_t i = all_curves ? 0 : 1; i < n + (all_curves ? 0 : 1); i++) {
            pip__outline_point p = at(first + i), next = at(first + i + 1);
            if (p.on_curve) { edges.push_back({ pen, { p.x, p.y } }); pen = { p.x, p.y }; continue; }
            // two curve points in a row mean an unwritten outline point halfway between them
            vec2 target = next.on_curve ? vec2{ next.x, next.y } : middle(p, next), from = pen;
            float bend = fabsf(from.x - 2 * p.x + target.x) + fabsf(from.y - 2 * p.y + target.y);
            int steps = std::min((int)sqrtf(bend * 2) + 1, 16);
            for (int s = 1; s <= steps; s++) {
                float t = (float)s / steps, u = 1 - t;
                vec2 to = { u * u * from.x + 2 * u * t * p.x + t * t * target.x, u * u * from.y + 2 * u * t * p.y + t * t * target.y };
                edges.push_back({ pen, to });
                pen = to;
            }
        }
    }
    return edges;
}

// ---- atlas ----
static void pip__draw_distances(const std::vector<pip__edge>& edges, const pip__glyph& g) {
    std::vector<const pip__edge*> near_row;
    for (int row = 0; row < g.height; row++) {
        float y = g.top + row + 0.5f;
        near_row.clear();
        for (auto& e : edges)
            if (y > std::min(e.a.y, e.b.y) - PIP__GLYPH_SPREAD && y < std::max(e.a.y, e.b.y) + PIP__GLYPH_SPREAD) near_row.push_back(&e);
        for (int column = 0; column < g.width; column++) {
            float x = g.left + column + 0.5f, nearest = PIP__GLYPH_SPREAD * PIP__GLYPH_SPREAD;
            int winding = 0;        // non-zero = inside: outline crossings to the right, counted by direction
            for (auto* e : near_row) {
                vec2 along = { e->b.x - e->a.x, e->b.y - e->a.y }, to = { x - e->a.x, y - e->a.y };
                float length = along.x * along.x + along.y * along.y;
                float t = length > 0 ? std::clamp((to.x * along.x + to.y * along.y) / length, 0.0f, 1.0f) : 0;
                float ex = to.x - t * along.x, ey = to.y - t * along.y;
                nearest = std::min(nearest, ex * ex + ey * ey);
                if ((e->a.y <= y) != (e->b.y <= y) && e->a.x + to.y / along.y * along.x > x) winding += along.y > 0 ? 1 : -1;
            }
            float distance = sqrtf(nearest) * (winding ? 1 : -1);
            pip__fonts.atlas[(size_t)(g.y + row) * PIP__ATLAS_SIZE + g.x + column] =
                (uint8_t)(std::clamp(0.5f + 0.5f * distance / PIP__GLYPH_SPREAD, 0.0f, 1.0f) * 255 + 0.5f);
        }
    }
}

static pip__glyph pip__make_glyph(const pip__font_file& f, uint32_t character) {
    int index = pip__glyph_index(f, character);     // 0 is the font's "missing" box
    pip__glyph g = {};
    g.advance = f.u16(f.hmtx + (size_t)std::min(index, f.metric_count - 1) * 4) * f.scale;
    std::vector<pip__outline_point> points;
    pip__read_outline(f, index, points, f.scale, 0, 0, -f.scale, 0, 0, 0);
    if (points.empty()) return g;

    float left = points[0].x, right = left, top = points[0].y, bottom = top;
    for (auto& p : points) {
        left = std::min(left, p.x); right = std::max(right, p.x);
        top = std::min(top, p.y);   bottom = std::max(bottom, p.y);
    }
    g.left = floorf(left) - PIP__GLYPH_SPREAD;
    g.top = floorf(top) - PIP__GLYPH_SPREAD;
    float width = ceilf(right) + PIP__GLYPH_SPREAD - g.left, height = ceilf(bottom) + PIP__GLYPH_SPREAD - g.top;
    if (width > 512 || height > 512) return g;      // only a damaged font

    auto& a = pip__fonts;
    if (a.shelf_x + (int)width + 1 > PIP__ATLAS_SIZE) { a.shelf_x = 0; a.shelf_y += a.shelf_height; a.shelf_height = 0; }
    if (a.shelf_y + (int)height + 1 > PIP__ATLAS_SIZE) { pip__error("the font atlas is full: too many different characters were drawn"); return g; }
    g.x = a.shelf_x; g.y = a.shelf_y; g.width = (int)width; g.height = (int)height;
    a.shelf_x += g.width + 1;
    a.shelf_height = std::max(a.shelf_height, g.height + 1);
    pip__draw_distances(pip__flatten(points), g);
    a.dirty_top = std::min(a.dirty_top, g.y);
    a.dirty_bottom = std::max(a.dirty_bottom, g.y + g.height);
    return g;
}

static const pip__glyph& pip__get_glyph(pip__font_file& f, uint32_t character) {
    auto found = f.glyphs.find(character);
    if (found == f.glyphs.end()) found = f.glyphs.emplace(character, pip__make_glyph(f, character)).first;
    return found->second;
}

// Reads one UTF-8 character and steps past it; a damaged one gives U+FFFD.
static uint32_t pip__next_character(const char*& text) {
    uint8_t first = (uint8_t)*text++;
    int more = first < 0x80 ? 0 : first >> 5 == 6 ? 1 : first >> 4 == 14 ? 2 : first >> 3 == 30 ? 3 : -1;
    if (more < 0) return 0xFFFD;
    uint32_t character = more ? first & (0x3F >> more) : first;
    for (; more; more--) {
        if (((uint8_t)*text & 0xC0) != 0x80) return 0xFFFD;
        character = character << 6 | ((uint8_t)*text++ & 0x3F);
    }
    return character;
}

// Null on success, otherwise what is wrong with the file.
static const char* pip__open_font(const char* path, pip__font_file& f) {
    if (!pip__platform_read_file(path, f.data)) return "could not open it";
    size_t head = pip__font_table(f, "head"), hhea = pip__font_table(f, "hhea"), maxp = pip__font_table(f, "maxp");
    f.loca = pip__font_table(f, "loca");
    f.glyf = pip__font_table(f, "glyf");
    f.hmtx = pip__font_table(f, "hmtx");
    if (!head || !hhea || !maxp || !f.loca || !f.glyf || !f.hmtx) return "it has no TrueType outlines (.otf fonts usually don't)";
    f.cmap = pip__pick_cmap(f, pip__font_table(f, "cmap"));
    f.long_loca = f.u16(head + 50);
    f.glyph_count = f.u16(maxp + 4);
    f.metric_count = f.u16(hhea + 34);
    float ascent = (float)f.i16(hhea + 4), descent = (float)f.i16(hhea + 6), gap = (float)f.i16(hhea + 8);
    if (ascent - descent <= 0 || !f.metric_count || !f.cmap) return "its tables are damaged";
    f.scale = PIP__GLYPH_SIZE / (ascent - descent);
    f.ascent = ascent * f.scale;
    f.line_height = (ascent - descent + gap) * f.scale;
    return nullptr;
}

// Makes the default font and the atlas on first use.
static void pip__start_fonts() {
    if (!pip__fonts.files.empty()) return;
    pip__fonts.atlas.resize(PIP__ATLAS_SIZE * PIP__ATLAS_SIZE);
    pip__fonts.dirty_top = PIP__ATLAS_SIZE;
    pip__font_file font = {};
    const char* problem = "";
    for (const std::string& path : pip__platform_default_fonts()) {
        font = {};
        problem = pip__open_font(path.c_str(), font);
        if (!problem) break;
    }
    if (problem) pip__fatal("no default system font could be loaded", 0);
    pip__fonts.files.push_back(std::move(font));
}

pip_font pip_load_font(const char* path) {
    pip__start_fonts();
    pip__font_file font = {};
    if (const char* problem = pip__open_font(path, font)) {
        pip__error("could not use font '%s': %s", path, problem);
        return {};
    }
    pip__fonts.files.push_back(std::move(font));
    return { (uint32_t)pip__fonts.files.size() - 1 };
}

#endif // PIP_FONT_IMPL
