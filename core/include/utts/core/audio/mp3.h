#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace utts::audio {

// MP3 from 16-bit PCM, encoded by LAME. Constant bitrate and no tags, so the output can be sent
// or written as it is produced and needs nothing rewritten at the end.
//
// This lives in a library of its own (utts_mp3) and not in utts_core: LAME is LGPL, and only
// the programs that write MP3 are to contain it.
class Mp3Encoder {
public:
    // `kbps` 0 picks a bitrate that suits speech at that sample rate. Throws
    // Error(InvalidArgument) for a format that cannot be encoded.
    Mp3Encoder(int sample_rate, int channels, int kbps = 0);
    ~Mp3Encoder();
    Mp3Encoder(const Mp3Encoder &) = delete;
    Mp3Encoder & operator=(const Mp3Encoder &) = delete;

    // Takes `frames` samples per channel, interleaved, and appends to `out` the MP3 data that
    // is complete; that may be nothing, the encoder works in frames of its own.
    void encode(const int16_t * samples, size_t frames, std::vector<uint8_t> & out);
    // Appends what is still inside the encoder. Once, at the end.
    void finish(std::vector<uint8_t> & out);

    int bitrate_kbps() const noexcept;
    // What LAME calls itself, e.g. "3.100", for --version and the license notices.
    static const char * library_version() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// A whole recording at once.
std::vector<uint8_t> make_mp3(int sample_rate, int channels, const int16_t * samples, size_t frames, int kbps = 0);

inline constexpr const char * kMp3ContentType = "audio/mpeg";

}  // namespace utts::audio
