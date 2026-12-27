// piplup - colours, logging and error reporting. Every other module includes this one.
#ifndef PIP_BASE_HPP
#define PIP_BASE_HPP
#include <stddef.h>
#include <stdint.h>

struct pip_color { uint8_t r, g, b, a; };   // sRGB, as picked in any design tool
static inline pip_color pip_rgba(int r, int g, int b, int a = 255) {
    return { (uint8_t)r, (uint8_t)g, (uint8_t)b, (uint8_t)a };
}
static constexpr pip_color PIP_WHITE = { 255, 255, 255, 255 };

void pip_log(const char* format, ...);      // to stderr, with a newline
int  pip_error_count();

#endif // PIP_BASE_HPP

// ============================================================================
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_BASE_IMPL)
#define PIP_BASE_IMPL

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <mutex>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

static struct {
    int errors;
    std::vector<std::string> reported;
    std::mutex lock;                        // models load on another thread
} pip__report;

void pip_log(const char* format, ...) {
    va_list args;
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    fputc('\n', stderr);
}

static void pip__error(const char* format, ...) {
    char text[2048];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    va_end(args);
    std::lock_guard<std::mutex> hold(pip__report.lock);
    pip__report.errors++;
    for (auto& old : pip__report.reported) if (old == text) return;
    if (pip__report.reported.size() < 100) { pip__report.reported.push_back(text); pip_log("piplup error: %s", text); }
}

[[noreturn]] static void pip__fatal(const char* what, int code) {
    pip_log("piplup fatal: %s (code %d)", what, code);
    exit(1);
}

int pip_error_count() { return pip__report.errors; }

// Numbers for things that can be freed. A number is used again, so a handle also holds how often it was: the handle of
// something freed then no longer fits, instead of meaning whatever got its number.
struct pip__slots {
    static constexpr int INDEX_BITS = 20;           // the rest counts the uses; after 4096 it starts over
    std::vector<uint16_t> uses;
    std::vector<uint32_t> unused;

    static uint32_t index(uint32_t handle) { return handle & ((1u << INDEX_BITS) - 1); }
    uint32_t handle(uint32_t index) {               // for a number that something else hands out
        if (index >= uses.size()) uses.resize(index + 1);
        return index | (uint32_t)uses[index] << INDEX_BITS;
    }
    uint32_t take() {
        uint32_t index = (uint32_t)uses.size();
        if (!unused.empty()) { index = unused.back(); unused.pop_back(); }
        if (index >> INDEX_BITS) pip__fatal("more than a million meshes, materials or models", (int)index);
        return handle(index);
    }
    bool holds(uint32_t handle) const { return index(handle) < uses.size() && uses[index(handle)] == handle >> INDEX_BITS; }
    void end(uint32_t handle) { uint16_t& u = uses[index(handle)]; u = (u + 1) & 4095; }    // no longer valid...
    void reuse(uint32_t handle) { unused.push_back(index(handle)); }                        // ...and nothing needs its number any more
};

static thread_local bool pip__in_background = false;    // on the loading thread: leaves half of the cores to the game

// Calls work(0) to work(count - 1), spread over all cores, and returns when all are done.
template <typename F> static void pip__on_all_cores(size_t count, const F& work) {
    std::atomic<size_t> taken = 0;
    auto run = [&] { for (size_t i; (i = taken++) < count;) work(i); };
    std::vector<std::thread> threads;
    size_t cores = std::thread::hardware_concurrency();
    if (pip__in_background) cores /= 2;
    for (size_t i = 1; i < std::min(count, cores); i++) threads.emplace_back(run);
    run();
    for (auto& thread : threads) thread.join();
}

static const char* pip__getenv(const char* name) {
    const char* value = getenv(name);
    return value && *value ? value : nullptr;
}

#endif // PIP_BASE_IMPL
