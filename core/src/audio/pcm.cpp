#include "utts/core/audio/pcm.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>

#include "utts/core/error.h"

namespace utts::audio {

void float_to_s16(std::span<const float> in, std::vector<int16_t> & out, float gain) {
    out.resize(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        float sample = in[i] * gain;
        if (!(sample == sample)) sample = 0.0f;  // NaN guard
        sample = std::clamp(sample, -1.0f, 1.0f);
        out[i] = static_cast<int16_t>(std::lrintf(sample * 32767.0f));
    }
}

std::vector<float> downmix_to_mono(std::span<const float> interleaved, int channels) {
    if (channels <= 1) return {interleaved.begin(), interleaved.end()};
    const size_t frames = interleaved.size() / static_cast<size_t>(channels);
    std::vector<float> mono(frames);
    for (size_t frame = 0; frame < frames; ++frame) {
        float sum = 0.0f;
        for (int channel = 0; channel < channels; ++channel) {
            sum += interleaved[frame * static_cast<size_t>(channels) + static_cast<size_t>(channel)];
        }
        mono[frame] = sum / static_cast<float>(channels);
    }
    return mono;
}

void trim_silence(std::vector<float> & mono, int sample_rate, double keep_lead_ms, double keep_tail_ms, float threshold) {
    if (mono.empty() || sample_rate <= 0) return;
    size_t first = 0;
    while (first < mono.size() && std::fabs(mono[first]) <= threshold) ++first;
    if (first == mono.size()) return;  // nothing audible: not ours to judge
    size_t last = mono.size() - 1;
    while (last > first && std::fabs(mono[last]) <= threshold) --last;

    const auto frames = [sample_rate](double ms) {
        return static_cast<size_t>(std::max(0.0, ms) * static_cast<double>(sample_rate) / 1000.0);
    };
    const size_t begin = first - std::min(first, frames(keep_lead_ms));
    const size_t end = std::min(mono.size(), last + 1 + frames(keep_tail_ms));
    if (end < mono.size()) mono.resize(end);
    if (begin > 0) mono.erase(mono.begin(), mono.begin() + static_cast<std::ptrdiff_t>(begin));
}

std::vector<float> time_stretch(std::span<const float> mono, int sample_rate, float rate) {
    if (mono.empty() || sample_rate <= 0 || !(rate > 0.0f) || std::fabs(rate - 1.0f) < 0.01f) {
        return {mono.begin(), mono.end()};
    }
    // WSOLA: fixed synthesis hop, analysis hop scaled by `rate`, each frame aligned to the previous
    // output by searching a small window for the best waveform match.
    const size_t frame = static_cast<size_t>(sample_rate) * 30 / 1000;   // 30 ms window
    const size_t overlap = frame / 2;
    const size_t hop_out = frame - overlap;
    const size_t search = static_cast<size_t>(sample_rate) * 10 / 1000;  // +-10 ms
    if (mono.size() < frame * 2) return {mono.begin(), mono.end()};

    std::vector<float> out;
    out.reserve(static_cast<size_t>(static_cast<double>(mono.size()) / rate) + frame);
    out.insert(out.end(), mono.begin(), mono.begin() + static_cast<std::ptrdiff_t>(frame));

    double analysis = 0.0;
    while (true) {
        analysis += static_cast<double>(hop_out) * rate;
        const size_t target = static_cast<size_t>(analysis);
        if (target + frame + search >= mono.size()) break;

        // Natural continuation of what is already in the output tail.
        const float * tail = out.data() + out.size() - overlap;
        const size_t low = target > search ? target - search : 0;
        const size_t high = target + search;
        size_t best = target;
        double best_score = -std::numeric_limits<double>::infinity();
        for (size_t candidate = low; candidate <= high; ++candidate) {
            double dot = 0.0, energy = 1e-9;
            for (size_t i = 0; i < overlap; i += 2) {  // decimated correlation is enough to align
                const double a = tail[i];
                const double b = mono[candidate + i];
                dot += a * b;
                energy += b * b;
            }
            const double score = dot / std::sqrt(energy);
            if (score > best_score) {
                best_score = score;
                best = candidate;
            }
        }

        const size_t base = out.size() - overlap;
        for (size_t i = 0; i < overlap; ++i) {
            const float fade = static_cast<float>(i) / static_cast<float>(overlap);
            out[base + i] = out[base + i] * (1.0f - fade) + mono[best + i] * fade;
        }
        out.insert(out.end(), mono.begin() + static_cast<std::ptrdiff_t>(best + overlap),
                   mono.begin() + static_cast<std::ptrdiff_t>(best + frame));
    }
    return out;
}

namespace {

void put_u16(std::vector<uint8_t> & out, size_t pos, uint16_t value) {
    out[pos] = static_cast<uint8_t>(value & 0xFF);
    out[pos + 1] = static_cast<uint8_t>(value >> 8);
}

void put_u32(std::vector<uint8_t> & out, size_t pos, uint32_t value) {
    for (int i = 0; i < 4; ++i) out[pos + static_cast<size_t>(i)] = static_cast<uint8_t>((value >> (8 * i)) & 0xFF);
}

}  // namespace

std::vector<uint8_t> make_wav_header(const AudioFormat & format, uint32_t data_bytes) {
    std::vector<uint8_t> header(44);
    const uint16_t channels = static_cast<uint16_t>(std::max(format.channels, 1));
    const uint32_t rate = static_cast<uint32_t>(format.sample_rate);
    const uint16_t block_align = static_cast<uint16_t>(channels * 2);
    const bool unknown = data_bytes == std::numeric_limits<uint32_t>::max();
    std::memcpy(header.data(), "RIFF", 4);
    put_u32(header, 4, unknown ? data_bytes : data_bytes + 36);
    std::memcpy(header.data() + 8, "WAVEfmt ", 8);
    put_u32(header, 16, 16);
    put_u16(header, 20, 1);  // PCM
    put_u16(header, 22, channels);
    put_u32(header, 24, rate);
    put_u32(header, 28, rate * block_align);
    put_u16(header, 32, block_align);
    put_u16(header, 34, 16);
    std::memcpy(header.data() + 36, "data", 4);
    put_u32(header, 40, data_bytes);
    return header;
}

std::vector<uint8_t> make_wav(const AudioFormat & format, std::span<const int16_t> samples) {
    const size_t bytes = samples.size() * sizeof(int16_t);
    if (bytes > std::numeric_limits<uint32_t>::max() - 64) {
        throw Error(ErrorCode::InvalidArgument, "audio too long for a WAV file");
    }
    std::vector<uint8_t> wav = make_wav_header(format, static_cast<uint32_t>(bytes));
    wav.resize(44 + bytes);
    // WAV is little-endian; every supported target is too.
    std::memcpy(wav.data() + 44, samples.data(), bytes);
    return wav;
}

void write_wav_file(const std::filesystem::path & path, const AudioFormat & format,
                    std::span<const int16_t> samples) {
    const std::vector<uint8_t> wav = make_wav(format, samples);
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) throw Error(ErrorCode::IoError, "cannot open " + path.string() + " for writing");
    file.write(reinterpret_cast<const char *>(wav.data()), static_cast<std::streamsize>(wav.size()));
    if (!file) throw Error(ErrorCode::IoError, "failed to write " + path.string());
}

double frames_to_ms(uint64_t frames, int sample_rate) noexcept {
    return sample_rate > 0 ? static_cast<double>(frames) * 1000.0 / static_cast<double>(sample_rate) : 0.0;
}

}  // namespace utts::audio
