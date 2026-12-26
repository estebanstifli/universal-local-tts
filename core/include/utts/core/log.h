#pragma once

#include <functional>
#include <sstream>
#include <string>

namespace utts::log {

enum class Level : int { Debug = 0, Info = 1, Warn = 2, Error = 3, Off = 4 };

using Sink = std::function<void(Level, const std::string &)>;

void set_level(Level level) noexcept;
Level level() noexcept;
// Replaces the sink. The default sink writes "LEVEL message" lines to stderr.
void set_sink(Sink sink);
void write(Level level, const std::string & message);

namespace detail {
template <typename... Args>
std::string concat(const Args &... args) {
    std::ostringstream out;
    (out << ... << args);
    return out.str();
}
}  // namespace detail

template <typename... Args>
void debug(const Args &... args) {
    if (level() <= Level::Debug) write(Level::Debug, detail::concat(args...));
}
template <typename... Args>
void info(const Args &... args) {
    if (level() <= Level::Info) write(Level::Info, detail::concat(args...));
}
template <typename... Args>
void warn(const Args &... args) {
    if (level() <= Level::Warn) write(Level::Warn, detail::concat(args...));
}
template <typename... Args>
void error(const Args &... args) {
    if (level() <= Level::Error) write(Level::Error, detail::concat(args...));
}

}  // namespace utts::log
