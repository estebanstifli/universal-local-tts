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

std::vector<uint8_t> make_wav_header(const AudioFormat & format, uint32_t data_bytes, uint32_t trailing_bytes) {
    std::vector<uint8_t> header(44);
    const uint16_t channels = static_cast<uint16_t>(std::max(format.channels, 1));
    const uint32_t rate = static_cast<uint32_t>(format.sample_rate);
    const uint16_t block_align = static_cast<uint16_t>(channels * 2);
    const bool unknown = data_bytes == std::numeric_limits<uint32_t>::max();
    std::memcpy(header.data(), "RIFF", 4);
    put_u32(header, 4, unknown ? data_bytes : data_bytes + 36 + trailing_bytes);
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

WavAudio read_wav_file(const std::filesystem::path & path, double max_seconds) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw Error(ErrorCode::IoError, "cannot open " + path.string());
    const auto bad = [&](const char * why) { return Error(ErrorCode::InvalidArgument, path.filename().string() + ": " + why); };
    const auto read = [&](void * into, size_t bytes) {
        file.read(static_cast<char *>(into), static_cast<std::streamsize>(bytes));
        return static_cast<size_t>(file.gcount()) == bytes;
    };
    const auto u16 = [](const uint8_t * at) { return static_cast<uint16_t>(at[0] | (at[1] << 8)); };
    const auto u32 = [](const uint8_t * at) {
        return static_cast<uint32_t>(at[0]) | (static_cast<uint32_t>(at[1]) << 8) | (static_cast<uint32_t>(at[2]) << 16) |
               (static_cast<uint32_t>(at[3]) << 24);
    };
    uint8_t riff[12];
    if (!read(riff, sizeof(riff)) || std::memcmp(riff, "RIFF", 4) != 0 || std::memcmp(riff + 8, "WAVE", 4) != 0) {
        throw bad("not a WAV file");
    }
    WavAudio audio;
    uint16_t format = 0;
    uint16_t bits = 0;
    bool described = false;
    for (;;) {
        uint8_t chunk[8];
        if (!read(chunk, sizeof(chunk))) throw bad("the WAV file has no audio in it");
        const uint32_t size = u32(chunk + 4);
        if (std::memcmp(chunk, "fmt ", 4) == 0) {
            uint8_t fmt[40] = {};
            const size_t take = std::min<size_t>(size, sizeof(fmt));
            if (take < 16 || !read(fmt, take)) throw bad("the WAV header is cut short");
            format = u16(fmt);
            audio.channels = u16(fmt + 2);
            audio.sample_rate = static_cast<int>(u32(fmt + 4));
            bits = u16(fmt + 14);
            // "Extensible": the real format is the first two bytes of the sub-format.
            if (format == 0xFFFE && take >= 26) format = u16(fmt + 24);
            file.seekg(static_cast<std::streamoff>(size - take + (size & 1)), std::ios::cur);
            described = true;
        } else if (std::memcmp(chunk, "data", 4) == 0) {
            if (!described) throw bad("the WAV file describes its audio after it");
            const bool pcm = format == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32);
            const bool floating = format == 3 && bits == 32;
            if ((!pcm && !floating) || audio.channels < 1 || audio.channels > 8 || audio.sample_rate < 4000 ||
                audio.sample_rate > 384000) {
                throw bad("only uncompressed WAV audio can be read");
            }
            const size_t width = bits / 8u;
            const double limit = max_seconds * audio.sample_rate * audio.channels * static_cast<double>(width);
            std::vector<uint8_t> bytes;
            // A stream of unknown length says 0xFFFFFFFF: what is there is read.
            constexpr size_t kBlock = 1u << 16;
            uint64_t left = size;
            while (left > 0) {
                const size_t want = static_cast<size_t>(std::min<uint64_t>(left, kBlock));
                const size_t before = bytes.size();
                bytes.resize(before + want);
                file.read(reinterpret_cast<char *>(bytes.data() + before), static_cast<std::streamsize>(want));
                const size_t got = static_cast<size_t>(file.gcount());
                bytes.resize(before + got);
                if (static_cast<double>(bytes.size()) > limit) throw bad("the recording is too long");
                if (got < want) break;
                left -= got;
            }
            const size_t count = bytes.size() / width;
            audio.samples.resize(count - count % static_cast<size_t>(audio.channels));
            for (size_t i = 0; i < audio.samples.size(); ++i) {
                const uint8_t * at = bytes.data() + i * width;
                float value = 0;
                if (floating) {
                    std::memcpy(&value, at, 4);
                } else if (bits == 8) {
                    value = (static_cast<float>(at[0]) - 128.0f) / 128.0f;
                } else if (bits == 16) {
                    value = static_cast<float>(static_cast<int16_t>(u16(at))) / 32768.0f;
                } else if (bits == 24) {
                    const int32_t wide = static_cast<int32_t>((static_cast<uint32_t>(at[0]) << 8) | (static_cast<uint32_t>(at[1]) << 16) |
                                                              (static_cast<uint32_t>(at[2]) << 24));
                    value = static_cast<float>(wide >> 8) / 8388608.0f;
                } else {
                    value = static_cast<float>(static_cast<double>(static_cast<int32_t>(u32(at))) / 2147483648.0);
                }
                audio.samples[i] = value == value ? std::clamp(value, -1.0f, 1.0f) : 0.0f;
            }
            if (audio.samples.empty()) throw bad("the WAV file has no audio in it");
            return audio;
        } else {
            file.seekg(static_cast<std::streamoff>(size + (size & 1)), std::ios::cur);
            if (!file) throw bad("the WAV file has no audio in it");
        }
    }
}

double frames_to_ms(uint64_t frames, int sample_rate) noexcept {
    return sample_rate > 0 ? static_cast<double>(frames) * 1000.0 / static_cast<double>(sample_rate) : 0.0;
}

}  // namespace utts::audio
