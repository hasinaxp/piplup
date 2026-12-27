// piplup - keeps what takes long to work out (levels of detail, compressed textures) on disk for the next start.
// No public API: see pip_config.cache. A file is named after a hash of what it was made from, so a changed model simply
// gets a new one, and a damaged file counts as missing. The oldest are deleted when all together pass 2 GB.
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_CACHE_IMPL)
#define PIP_CACHE_IMPL

#define PIP__CACHE_VERSION 4        // raise when what is stored, or how it is made, changes

static struct { std::string folder; } pip__cache;       // empty = off

static uint64_t pip__hash(const void* data, size_t bytes, uint64_t h = 0x9E3779B97F4A7C15ull) {
    auto mix = [&](uint64_t v) { h ^= v; h *= 0xFF51AFD7ED558CCDull; h ^= h >> 32; };
    const uint8_t* p = (const uint8_t*)data;
    mix(bytes);
    for (; bytes >= 8; p += 8, bytes -= 8) { uint64_t v; memcpy(&v, p, 8); mix(v); }
    uint64_t rest = 0;
    memcpy(&rest, p, bytes);
    mix(rest);
    return h;
}

// Lists of plain values, one after the other.
struct pip__blob {
    std::vector<uint8_t> bytes;
    size_t at = 0;
    template <typename T> void put(const std::vector<T>& list) {
        uint64_t count = list.size();
        size_t start = bytes.size();
        bytes.resize(start + 8 + count * sizeof(T));
        memcpy(&bytes[start], &count, 8);
        if (count) memcpy(&bytes[start + 8], list.data(), count * sizeof(T));
    }
    template <typename T> bool get(std::vector<T>& list) {
        uint64_t count;
        if (bytes.size() - at < 8) return false;
        memcpy(&count, &bytes[at], 8);
        at += 8;
        if (count > (bytes.size() - at) / sizeof(T)) return false;
        list.resize((size_t)count);
        if (count) memcpy(list.data(), &bytes[at], (size_t)count * sizeof(T));
        at += (size_t)count * sizeof(T);
        return true;
    }
};

static void pip__start_cache(const char* folder) {
    if (const char* forced = pip__getenv("PIP_CACHE")) folder = strcmp(forced, "0") ? forced : "";
    pip__cache.folder = folder ? folder : pip__platform_cache_folder();
    if (pip__cache.folder.empty()) return;
    std::error_code failed;
    std::filesystem::path path = std::filesystem::u8path(pip__cache.folder);
    std::filesystem::create_directories(path, failed);
    if (failed) { pip__cache.folder.clear(); return; }      // then without
    struct entry { std::filesystem::file_time_type time; uint64_t size; std::filesystem::path path; };
    std::vector<entry> files;
    uint64_t total = 0;
    for (auto it = std::filesystem::directory_iterator(path, failed); !failed && it != std::filesystem::directory_iterator(); it.increment(failed)) {
        std::error_code gone;
        if (it->path().extension() != ".pipcache") continue;
        files.push_back({ it->last_write_time(gone), it->file_size(gone), it->path() });
        if (gone) files.pop_back(); else total += files.back().size;
    }
    std::sort(files.begin(), files.end(), [](auto& a, auto& b) { return a.time < b.time; });
    for (size_t i = 0; i < files.size() && total > (2ull << 30); i++) { std::filesystem::remove(files[i].path, failed); total -= files[i].size; }
}

static std::string pip__cache_path(uint64_t key) {
    char name[40];
    snprintf(name, sizeof name, "/%016llx.pipcache", (unsigned long long)key);
    return pip__cache.folder + name;
}

// These two may run on any thread.
static bool pip__load_cached(uint64_t key, pip__blob& blob) {
    std::vector<uint8_t> file;
    uint64_t head[3];       // version, key, hash of the rest
    if (pip__cache.folder.empty() || !pip__platform_read_file(pip__cache_path(key).c_str(), file) || file.size() < sizeof head) return false;
    memcpy(head, file.data(), sizeof head);
    if (head[0] != PIP__CACHE_VERSION || head[1] != key || head[2] != pip__hash(file.data() + sizeof head, file.size() - sizeof head)) return false;
    blob.bytes = std::move(file);
    blob.at = sizeof head;
    return true;
}
static void pip__save_cached(uint64_t key, const pip__blob& blob) {
    if (pip__cache.folder.empty()) return;
    uint64_t head[3] = { PIP__CACHE_VERSION, key, pip__hash(blob.bytes.data(), blob.bytes.size()) };
    std::vector<uint8_t> file(sizeof head + blob.bytes.size());
    memcpy(file.data(), head, sizeof head);
    if (!blob.bytes.empty()) memcpy(file.data() + sizeof head, blob.bytes.data(), blob.bytes.size());
    // Written aside and then renamed, so another program never finds half a file. It is no error when this fails.
    static std::atomic<uint32_t> number = 0;
    std::string path = pip__cache_path(key), aside = path + "." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "." + std::to_string(number++);
    std::error_code failed;
    if (pip__platform_write_file(aside.c_str(), file.data(), file.size())) std::filesystem::rename(std::filesystem::u8path(aside), std::filesystem::u8path(path), failed);
    else failed = std::make_error_code(std::errc::io_error);
    if (failed) std::filesystem::remove(std::filesystem::u8path(aside), failed);
}

#endif // PIP_CACHE_IMPL
