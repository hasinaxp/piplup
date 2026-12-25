// piplup - reads JSON into a tree. Started from pix's reader; a tree instead of a token list makes every
// array lookup O(1), and nesting is limited so that a damaged file cannot overflow the stack. No public API.
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_JSON_IMPL)
#define PIP_JSON_IMPL

#include <charconv>

// Looking up something that is not there gives an empty value, so lookups can be chained and checked at the end:
//   int count = json["accessors"].at(3)["count"].integer(0);
struct pip__json {
    enum { NOTHING, OBJECT, ARRAY, STRING, NUMBER, BOOLEAN } type = NOTHING;
    double number = 0;                  // of a BOOLEAN: 0 or 1
    std::string text;
    std::vector<pip__json> items;       // of an ARRAY or OBJECT
    std::vector<std::string> keys;      // of an OBJECT, one per item

    static const pip__json& nothing() { static const pip__json none; return none; }
    explicit operator bool() const { return type != NOTHING; }
    int size() const { return (int)items.size(); }
    const pip__json& at(int i) const { return i >= 0 && i < size() ? items[i] : nothing(); }
    const pip__json& operator[](const char* key) const {
        for (size_t i = 0; i < keys.size(); i++) if (keys[i] == key) return items[i];
        return nothing();
    }
    int   integer(int missing) const { return type == NUMBER && fabs(number) < 2147483648.0 ? (int)number : missing; }
    float real(float missing) const  { return type == NUMBER ? (float)number : missing; }
};

struct pip__json_reader {
    const char *at, *end;

    char next() {       // skips white space; 0 at the end
        while (at < end && (*at == ' ' || *at == '\t' || *at == '\n' || *at == '\r')) at++;
        return at < end ? *at : 0;
    }
    bool take(char c) { if (next() != c) return false; at++; return true; }

    bool string(std::string& out) {
        if (!take('"')) return false;
        while (at < end && *at != '"') {
            if (*at != '\\') { out += *at++; continue; }
            if (end - at < 2) return false;
            char c = at[1];
            at += 2;
            if (c != 'u') { out += c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c == 'b' ? '\b' : c == 'f' ? '\f' : c; continue; }
            // shortcut: characters above U+FFFF come out as two wrong ones; join the pair if a file name ever needs it
            uint32_t code = 0;
            if (end - at < 4 || std::from_chars(at, at + 4, code, 16).ptr != at + 4) return false;
            at += 4;
            if (code < 0x80) out += (char)code;
            else if (code < 0x800) { out += (char)(0xC0 | code >> 6); out += (char)(0x80 | (code & 63)); }
            else { out += (char)(0xE0 | code >> 12); out += (char)(0x80 | (code >> 6 & 63)); out += (char)(0x80 | (code & 63)); }
        }
        return take('"');
    }

    bool value(pip__json& out, int depth = 0) {
        char c = next();
        if (depth > 64) return false;
        if (c == '{' || c == '[') {
            char close = c == '{' ? '}' : ']';
            out.type = c == '{' ? pip__json::OBJECT : pip__json::ARRAY;
            at++;
            if (take(close)) return true;
            do {
                if (c == '{' && (!string(out.keys.emplace_back()) || !take(':'))) return false;
                if (!value(out.items.emplace_back(), depth + 1)) return false;
            } while (take(','));
            return take(close);
        }
        if (c == '"') { out.type = pip__json::STRING; return string(out.text); }
        for (const char* word : { "true", "false", "null" }) {
            size_t length = strlen(word);
            if ((size_t)(end - at) < length || memcmp(at, word, length)) continue;
            at += length;
            out.type = *word == 'n' ? pip__json::NOTHING : pip__json::BOOLEAN;
            out.number = *word == 't';
            return true;
        }
        out.type = pip__json::NUMBER;
        auto result = std::from_chars(at, end, out.number);
        at = result.ptr;
        return result.ec == std::errc();
    }
};

static bool pip__parse_json(const void* text, size_t size, pip__json& out) {
    pip__json_reader reader{ (const char*)text, (const char*)text + size };
    return reader.value(out);
}

#endif // PIP_JSON_IMPL
