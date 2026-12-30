#include <doctest/doctest.h>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "utts/core/audio/pcm.h"
#include "utts/core/audio/provenance.h"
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

TEST_CASE("trim_silence removes padding beyond what it is told to keep") {
    const int rate = 16000;
    const std::vector<float> speech = tone(rate, 0.5, 220);
    std::vector<float> padded(4800, 0.0f);  // 300 ms of silence
    padded.insert(padded.end(), speech.begin(), speech.end());
    padded.insert(padded.end(), 8000, 0.0f);  // 500 ms
    // The tone starts and may end on a zero crossing; those samples count as silence.
    size_t audible_begin = 0, audible_end = speech.size();
    while (std::fabs(speech[audible_begin]) <= 0.002f) ++audible_begin;
    while (std::fabs(speech[audible_end - 1]) <= 0.002f) --audible_end;
    const size_t audible = audible_end - audible_begin;

    std::vector<float> trimmed = padded;
    audio::trim_silence(trimmed, rate, 10, 100);
    CHECK(trimmed.size() == 160 + audible + 1600);
    CHECK(trimmed[160] == speech[audible_begin]);  // nothing audible was touched
    CHECK(trimmed[160 + audible - 1] == speech[audible_end - 1]);

    // It never adds samples: asking to keep more than there is keeps what there is.
    std::vector<float> generous = padded;
    audio::trim_silence(generous, rate, 1000, 1000);
    CHECK(generous == padded);

    // Faint noise below the threshold is silence too; anything above it is not.
    std::vector<float> noisy = padded;
    noisy[100] = 0.001f;
    noisy[noisy.size() - 100] = -0.001f;
    audio::trim_silence(noisy, rate, 0, 0);
    CHECK(noisy.size() == audible);
    std::vector<float> click = padded;
    click[100] = 0.1f;
    audio::trim_silence(click, rate, 0, 0);
    CHECK(click.size() == 4800 - 100 + audible_end);
}

TEST_CASE("trim_silence leaves alone what it cannot judge") {
    std::vector<float> silence(1000, 0.0f);
    audio::trim_silence(silence, 16000, 0, 0);
    CHECK(silence.size() == 1000);
    std::vector<float> empty;
    audio::trim_silence(empty, 16000, 0, 0);
    CHECK(empty.empty());
    std::vector<float> one = {0.5f};
    audio::trim_silence(one, 16000, 0, 0);
    CHECK(one == std::vector<float>{0.5f});
    std::vector<float> bad_rate(100, 0.0f);
    bad_rate[50] = 0.5f;
    audio::trim_silence(bad_rate, 0, 0, 0);
    CHECK(bad_rate.size() == 100);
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

TEST_CASE("a WAV file says that a machine made its speech, and is still the same sound") {
    const AudioFormat format{24000, 1};
    std::vector<int16_t> samples;
    for (int i = 0; i < 2400; ++i) samples.push_back(static_cast<int16_t>(i * 7 - 8000));
    audio::SyntheticMark mark;
    mark.software = "Universal Local TTS 9.9";
    mark.model = "some-model <&> \"quoted\"";
    const std::vector<uint8_t> chunks = audio::wav_synthetic_chunks(mark);
    CHECK(chunks.size() % 2 == 0);  // chunks start on even bytes

    const uint32_t data_bytes = static_cast<uint32_t>(samples.size() * 2);
    std::vector<uint8_t> wav = audio::make_wav_header(format, data_bytes, static_cast<uint32_t>(chunks.size()));
    const auto * raw = reinterpret_cast<const uint8_t *>(samples.data());
    wav.insert(wav.end(), raw, raw + data_bytes);
    wav.insert(wav.end(), chunks.begin(), chunks.end());
    // The file is as long as it says, and its samples as many as before.
    CHECK(u32_at(wav, 4) == wav.size() - 8);
    CHECK(u32_at(wav, 40) == data_bytes);
    CHECK(audio::has_synthetic_mark(wav));
    CHECK_FALSE(audio::has_synthetic_mark(audio::make_wav(format, samples)));

    // Chunk by chunk, as a program that reads the file walks it: the format, the samples, the
    // list of the file's own tags, and the XMP packet.
    std::vector<std::string> names;
    std::string info, xmp;
    for (size_t at = 12; at + 8 <= wav.size();) {
        const std::string name(wav.begin() + static_cast<std::ptrdiff_t>(at), wav.begin() + static_cast<std::ptrdiff_t>(at + 4));
        const uint32_t size = u32_at(wav, at + 4);
        REQUIRE(at + 8 + size <= wav.size());
        const std::string body(wav.begin() + static_cast<std::ptrdiff_t>(at + 8), wav.begin() + static_cast<std::ptrdiff_t>(at + 8 + size));
        if (name == "LIST") info = body;
        if (name == "_PMX") xmp = body;
        names.push_back(name);
        at += 8 + size + (size & 1);
    }
    CHECK(names == std::vector<std::string>{"fmt ", "data", "LIST", "_PMX"});
    CHECK(info.rfind("INFOICMT", 0) == 0);
    CHECK(info.find("AI-generated: synthetic speech made by a text-to-speech model (some-model <&> \"quoted\")") != std::string::npos);
    CHECK(info.find("ISFT") != std::string::npos);
    CHECK(info.find("Universal Local TTS 9.9") != std::string::npos);
    CHECK(xmp.rfind("<?xpacket begin=", 0) == 0);
    CHECK(xmp.find("Iptc4xmpExt:DigitalSourceType=\"http://cv.iptc.org/newscodes/digitalsourcetype/trainedAlgorithmicMedia\"") !=
          std::string::npos);
    // What a name may hold does not break the XML.
    CHECK(xmp.find("(some-model &lt;&amp;&gt; &quot;quoted&quot;)") != std::string::npos);
    CHECK(xmp.find("xmp:CreatorTool=\"Universal Local TTS 9.9\"") != std::string::npos);

    // And our own reader finds the same sound in it.
    const auto path = std::filesystem::temp_directory_path() / ("utts-test-" + platform::random_hex(6) + ".wav");
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char *>(wav.data()), static_cast<std::streamsize>(wav.size()));
    const audio::WavAudio read = audio::read_wav_file(path);
    std::filesystem::remove(path);
    CHECK(read.sample_rate == 24000);
    REQUIRE(read.samples.size() == samples.size());
    CHECK(read.samples[100] == doctest::Approx(samples[100] / 32768.0f));
}

TEST_CASE("frames_to_ms") {
    CHECK(audio::frames_to_ms(24000, 24000) == doctest::Approx(1000.0));
    CHECK(audio::frames_to_ms(100, 0) == 0.0);
}
