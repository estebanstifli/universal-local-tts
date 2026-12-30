#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace utts::audio_out {

// Records the default input device, a microphone, as signed 16-bit mono.
//
// Nothing is recorded until start(), and nothing leaves the program: the samples stay in memory
// until stop() hands them over. All methods are thread-safe.
class Recorder {
public:
    Recorder();
    ~Recorder();
    Recorder(const Recorder &) = delete;
    Recorder & operator=(const Recorder &) = delete;

    // Opens the default input device and starts recording, for `max_seconds` at most. Throws
    // utts::Error(IoError) when no input device can be opened: there is none, or the system
    // does not let this program use it.
    void start(int sample_rate, double max_seconds);
    bool recording() const noexcept;
    // Stops, and returns what was recorded. Empty when nothing was being recorded.
    std::vector<int16_t> stop();

    // How long the recording is so far, in seconds, and whether it reached its longest.
    double seconds() const noexcept;
    bool full() const noexcept;
    // How loud the last moment was, from 0 to 1: the highest sample of about a twentieth of a
    // second. For a meter that shows the microphone is heard.
    float level() const noexcept;
    int sample_rate() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace utts::audio_out
