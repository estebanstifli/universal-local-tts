#include <doctest/doctest.h>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "utts/core/audio/pcm.h"
#include "utts/core/platform/platform.h"

using namespace utts;

namespace {

uint32_t u32_at(const std::vector<uint8_t> & bytes, size_t pos) {
    return static_cast<uint32_t>(bytes[pos]) | (static_cast<uint32_t>(bytes[pos + 1]) << 8) |
           (static_cast<uint32_t>(bytes[pos + 2]) << 16) | (static_cast<uint32_t>(bytes[pos + 3]) << 24);
}

uint16_t u16_at(const std::vector<uint8_t> & bytes, size_t pos) {
    return static_cast<uint16_t>(bytes[pos] | (bytes[pos + 1] << 8));
}

std::vector<float> tone(int sample_rate, double seconds, double hz) {
    std::vector<float> samples(static_cast<size_t>(sample_rate * seconds));
    for (size_t i = 0; i < samples.size(); ++i) {
        samples[i] = 0.5f * static_cast<float>(std::sin(2.0 * 3.14159265358979 * hz * static_cast<double>(i) / sample_rate));
    }
    return samples;
}

// Zero crossings per second approximate twice the fundamental frequency.
double zero_crossing_rate(const std::vector<float> & samples, int sample_rate) {
    size_t crossings = 0;
    for (size_t i = 1; i < samples.size(); ++i) {
        if ((samples[i - 1] < 0) != (samples[i] < 0)) ++crossings;
    }
    return static_cast<double>(crossings) * sample_rate / static_cast<double>(samples.size());
}

}  // namespace

TEST_CASE("float_to_s16 scales, saturates and survives NaN") {
    const std::vector<float> in = {0.0f, 1.0f, -1.0f, 2.0f, -2.0f, 0.5f, std::nanf("")};
    std::vector<int16_t> out;
    audio::float_to_s16(in, out);
    CHECK(out == std::vector<int16_t>{0, 32767, -32767, 32767, -32767, 16384, 0});

    audio::float_to_s16(in, out, 0.5f);
    CHECK(out[1] == 16384);
    CHECK(out[3] == 32767);  // 2.0 * 0.5 = 1.0

    audio::float_to_s16(in, out, 0.0f);
    for (const int16_t sample : out) CHECK(sample == 0);
}

TEST_CASE("downmix_to_mono averages channels") {
    const std::vector<float> stereo = {1.0f, 0.0f, 0.5f, 0.5f, -1.0f, 1.0f};
    CHECK(audio::downmix_to_mono(stereo, 2) == std::vector<float>{0.5f, 0.5f, 0.0f});
    CHECK(audio::downmix_to_mono(stereo, 1) == stereo);
}

TEST_CASE("time_stretch changes duration and keeps pitch") {
    constexpr int kRate = 24000;
    const std::vector<float> input = tone(kRate, 2.0, 220.0);
    const double input_zcr = zero_crossing_rate(input, kRate);

    for (const float rate : {0.5f, 0.75f, 1.25f, 1.5f, 2.0f, 3.0f}) {
        CAPTURE(rate);
        const std::vector<float> output = audio::time_stretch(input, kRate, rate);
        const double expected = static_cast<double>(input.size()) / rate;
        CHECK(static_cast<double>(output.size()) == doctest::Approx(expected).epsilon(0.05));
        // A resampler would move the pitch by `rate`; WSOLA must not.
        CHECK(zero_crossing_rate(output, kRate) == doctest::Approx(input_zcr).epsilon(0.05));
        float peak = 0;
        for (const float sample : output) peak = std::max(peak, std::fabs(sample));
        CHECK(peak <= 0.75f);
        CHECK(peak >= 0.35f);
    }
}

TEST_CASE("time_stretch leaves trivial input alone") {
    const std::vector<float> input = tone(24000, 0.5, 220.0);
    CHECK(audio::time_stretch(input, 24000, 1.0f) == input);
    CHECK(audio::time_stretch(input, 24000, 0.0f) == input);
    CHECK(audio::time_stretch({}, 24000, 2.0f).empty());
    const std::vector<float> tiny(100, 0.1f);  // shorter than two analysis windows
    CHECK(audio::time_stretch(tiny, 24000, 2.0f) == tiny);
}

TEST_CASE("WAV header and file") {
    const AudioFormat format{24000, 1};
    const std::vector<int16_t> samples = {0, 1, -1, 32767, -32768};
    const std::vector<uint8_t> wav = audio::make_wav(format, samples);
    REQUIRE(wav.size() == 44 + samples.size() * 2);
    CHECK(std::memcmp(wav.data(), "RIFF", 4) == 0);
    CHECK(u32_at(wav, 4) == wav.size() - 8);
    CHECK(std::memcmp(wav.data() + 8, "WAVEfmt ", 8) == 0);
    CHECK(u32_at(wav, 16) == 16);
    CHECK(u16_at(wav, 20) == 1);       // PCM
    CHECK(u16_at(wav, 22) == 1);       // channels
    CHECK(u32_at(wav, 24) == 24000);   // sample rate
    CHECK(u32_at(wav, 28) == 48000);   // byte rate
    CHECK(u16_at(wav, 32) == 2);       // block align
    CHECK(u16_at(wav, 34) == 16);      // bits per sample
    CHECK(std::memcmp(wav.data() + 36, "data", 4) == 0);
    CHECK(u32_at(wav, 40) == samples.size() * 2);
    CHECK(wav[44 + 6] == 0xFF);        // 32767 little-endian
    CHECK(wav[44 + 7] == 0x7F);

    // Streaming header: length unknown.
    const std::vector<uint8_t> streaming = audio::make_wav_header(format, UINT32_MAX);
    CHECK(u32_at(streaming, 4) == UINT32_MAX);
    CHECK(u32_at(streaming, 40) == UINT32_MAX);

    const auto path = std::filesystem::temp_directory_path() / ("utts-test-" + platform::random_hex(6) + ".wav");
    audio::write_wav_file(path, format, samples);
    CHECK(std::filesystem::file_size(path) == wav.size());
    std::filesystem::remove(path);
}

TEST_CASE("frames_to_ms") {
    CHECK(audio::frames_to_ms(24000, 24000) == doctest::Approx(1000.0));
    CHECK(audio::frames_to_ms(100, 0) == 0.0);
}
