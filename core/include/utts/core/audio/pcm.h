#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

#include "utts/core/types.h"

namespace utts::audio {

// Converts float samples in [-1, 1] to signed 16-bit, applying `gain` and saturating.
void float_to_s16(std::span<const float> in, std::vector<int16_t> & out, float gain = 1.0f);

// Downmixes interleaved multi-channel float audio to mono by averaging.
std::vector<float> downmix_to_mono(std::span<const float> interleaved, int channels);

// Removes near-silence from both ends of mono float audio, keeping at most `keep_lead_ms` before
// the first audible sample and `keep_tail_ms` after the last one. It only ever removes samples,
// and leaves audio with nothing audible in it untouched. Models pad every utterance with silence;
// this is what keeps that padding from piling up where two segments meet.
void trim_silence(std::vector<float> & mono, int sample_rate, double keep_lead_ms, double keep_tail_ms,
                  float threshold = 0.002f);

// Changes the duration of mono float audio by `rate` (> 1 is faster) without changing pitch,
// using waveform-similarity overlap-add. Used for models with no native speed control.
std::vector<float> time_stretch(std::span<const float> mono, int sample_rate, float rate);

// 44-byte canonical PCM16 WAV header. `data_bytes` may be UINT32_MAX for a stream of unknown
// length, which players accept for progressive playback. `trailing_bytes` is the size of the
// chunks that follow the samples in the file, such as the mark of provenance.h.
std::vector<uint8_t> make_wav_header(const AudioFormat & format, uint32_t data_bytes, uint32_t trailing_bytes = 0);

// Complete in-memory WAV file.
std::vector<uint8_t> make_wav(const AudioFormat & format, std::span<const int16_t> samples);

void write_wav_file(const std::filesystem::path & path, const AudioFormat & format,
                    std::span<const int16_t> samples);

// A WAV file as float samples in [-1, 1], interleaved. Reads what recorders and editors write:
// PCM of 8, 16, 24 or 32 bits and 32-bit float, with any number of channels. Throws
// Error(IoError) for a file that cannot be read and Error(InvalidArgument) for one that is not
// such a WAV file, or is longer than `max_seconds`.
struct WavAudio {
    std::vector<float> samples;
    int sample_rate = 0;
    int channels = 1;
};
WavAudio read_wav_file(const std::filesystem::path & path, double max_seconds = 600.0);

double frames_to_ms(uint64_t frames, int sample_rate) noexcept;

}  // namespace utts::audio
