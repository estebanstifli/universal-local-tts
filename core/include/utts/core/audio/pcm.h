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
// length, which players accept for progressive playback.
std::vector<uint8_t> make_wav_header(const AudioFormat & format, uint32_t data_bytes);

// Complete in-memory WAV file.
std::vector<uint8_t> make_wav(const AudioFormat & format, std::span<const int16_t> samples);

void write_wav_file(const std::filesystem::path & path, const AudioFormat & format,
                    std::span<const int16_t> samples);

double frames_to_ms(uint64_t frames, int sample_rate) noexcept;

}  // namespace utts::audio
