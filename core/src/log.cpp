#include "utts/core/log.h"

#include <atomic>
#include <cstdio>
#include <mutex>

namespace utts::log {

namespace {

std::atomic<int> g_level{static_cast<int>(Level::Info)};

std::mutex & sink_mutex() {
    static std::mutex mutex;
    return mutex;
}

Sink & sink_slot() {
    static Sink sink;
    return sink;
}

const char * label(Level level) {
    switch (level) {
        case Level::Debug: return "DEBUG";
        case Level::Info: return "INFO ";
        case Level::Warn: return "WARN ";
        case Level::Error: return "ERROR";
        case Level::Off: break;
    }
    return "";
}

}  // namespace

void set_level(Level level) noexcept { g_level.store(static_cast<int>(level), std::memory_order_relaxed); }

Level level() noexcept { return static_cast<Level>(g_level.load(std::memory_order_relaxed)); }

void set_sink(Sink sink) {
    std::lock_guard lock(sink_mutex());
    sink_slot() = std::move(sink);
}

void write(Level level, const std::string & message) {
    if (level < log::level() || level == Level::Off) return;
    // One lock for the whole line keeps messages from different threads from interleaving.
    std::lock_guard lock(sink_mutex());
    if (const Sink & sink = sink_slot()) {
        sink(level, message);
        return;
    }
    std::fprintf(stderr, "%s %s\n", label(level), message.c_str());
    std::fflush(stderr);
}

}  // namespace utts::log
