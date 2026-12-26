#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace utts::audio_out {

// Plays a stream of signed 16-bit PCM on the default output device as it arrives.
//
// write() applies back-pressure: it blocks once `max_buffer_ms` of audio is queued, which is what
// keeps a client from buffering an entire book in memory while the service synthesizes ahead.
// All methods are thread-safe.
class Player {
public:
    Player();
    ~Player();
    Player(const Player &) = delete;
    Player & operator=(const Player &) = delete;

    // Opens the default device. Throws utts::Error(IoError) when no output device can be opened.
    void open(int sample_rate, int channels = 1, int max_buffer_ms = 10000);
    bool is_open() const noexcept;

    // Queues samples (interleaved when stereo). Returns false if stop() interrupted the wait.
    bool write(const int16_t * samples, size_t count);

    void pause();
    void resume();
    bool paused() const noexcept;

    // Blocks until everything queued has been played, or stop() is called. Returns false if stopped.
    bool drain();

    // Drops queued audio and silences the output immediately. The player can be written to again
    // after resume_after_stop().
    void stop();
    void resume_after_stop();

    // Frames handed to the device so far, and how much is still queued.
    uint64_t played_frames() const noexcept;
    double buffered_ms() const noexcept;

    void close();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace utts::audio_out
