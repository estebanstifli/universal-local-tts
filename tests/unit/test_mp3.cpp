// MP3 output: what LAME writes is read back with another decoder and compared with what went in.

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "mp3_decoder.h"
#include "utts/core/audio/mp3.h"
#include "utts/core/audio/provenance.h"
#include "utts/core/error.h"

using namespace utts;
using namespace utts::test;

namespace {

constexpr double kPi = 3.14159265358979323846;

// A tone that fades in and out, so that neither end has a click the encoder would smear.
std::vector<int16_t> tone(int sample_rate, double seconds, double hertz, int channels = 1) {
    const size_t frames = static_cast<size_t>(sample_rate * seconds);
    std::vector<int16_t> samples(frames * static_cast<size_t>(channels));
    for (size_t i = 0; i < frames; ++i) {
        const double edge = std::min({1.0, i / (0.05 * sample_rate), (frames - i) / (0.05 * sample_rate)});
        const auto value = static_cast<int16_t>(12000 * edge * std::sin(2 * kPi * hertz * static_cast<double>(i) / sample_rate));
        for (int c = 0; c < channels; ++c) samples[i * static_cast<size_t>(channels) + static_cast<size_t>(c)] = value;
    }
    return samples;
}

double rms(const std::vector<int16_t> & samples, size_t from, size_t to) {
    double sum = 0;
    for (size_t i = from; i < to; ++i) sum += static_cast<double>(samples[i]) * samples[i];
    return std::sqrt(sum / static_cast<double>(to - from));
}

// The frequency of a tone, from how often it crosses zero going up.
double frequency(const std::vector<int16_t> & samples, int sample_rate, size_t from, size_t to) {
    int crossings = 0;
    for (size_t i = from + 1; i < to; ++i) {
        if (samples[i - 1] < 0 && samples[i] >= 0) ++crossings;
    }
    return crossings * static_cast<double>(sample_rate) / static_cast<double>(to - from);
}

// What an MPEG audio frame header says.
struct Frame {
    bool valid = false;
    int version = 0;  // 1, 2, or 25 for MPEG-2.5
    int layer = 0;
    int kbps = 0;
    int sample_rate = 0;
    bool mono = false;
    size_t size = 0;
};

Frame frame_at(const std::vector<uint8_t> & data, size_t offset) {
    Frame frame;
    if (offset + 4 > data.size() || data[offset] != 0xFF || (data[offset + 1] & 0xE0) != 0xE0) return frame;
    const int version_bits = (data[offset + 1] >> 3) & 3;
    const int layer_bits = (data[offset + 1] >> 1) & 3;
    const int bitrate_index = data[offset + 2] >> 4;
    const int rate_index = (data[offset + 2] >> 2) & 3;
    const int padding = (data[offset + 2] >> 1) & 1;
    if (version_bits == 1 || layer_bits != 1 || bitrate_index == 0 || bitrate_index == 15 || rate_index == 3) return frame;
    static const int kRates[3] = {44100, 48000, 32000};
    static const int kV1[16] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0};
    static const int kV2[16] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0};
    frame.version = version_bits == 3 ? 1 : version_bits == 2 ? 2 : 25;
    frame.layer = 3;
    frame.kbps = frame.version == 1 ? kV1[bitrate_index] : kV2[bitrate_index];
    frame.sample_rate = kRates[rate_index] / (frame.version == 1 ? 1 : frame.version == 2 ? 2 : 4);
    frame.mono = (data[offset + 3] >> 6) == 3;
    frame.size = static_cast<size_t>((frame.version == 1 ? 144 : 72) * frame.kbps * 1000 / frame.sample_rate + padding);
    frame.valid = true;
    return frame;
}

}  // namespace

TEST_CASE("mp3: speech-rate mono audio becomes MPEG-2 Layer III frames that another decoder plays back") {
    const int rate = 24000;  // what Kokoro produces
    const std::vector<int16_t> input = tone(rate, 2.0, 440.0);
    const std::vector<uint8_t> mp3 = audio::make_mp3(rate, 1, input.data(), input.size());

    // Nothing but frames, from the first byte to the last: no tag in front, nothing to rewrite.
    size_t offset = 0;
    int frames = 0;
    while (offset < mp3.size()) {
        const Frame frame = frame_at(mp3, offset);
        REQUIRE_MESSAGE(frame.valid, "no frame at byte " << offset << " of " << mp3.size());
        CHECK(frame.version == 2);
        CHECK(frame.sample_rate == rate);
        CHECK(frame.kbps == 64);
        CHECK(frame.mono);
        offset += frame.size;
        ++frames;
    }
    CHECK(offset == mp3.size());
    // 576 samples a frame; the encoder adds a frame or two of its own delay and padding.
    CHECK(frames >= static_cast<int>(input.size() / 576));
    CHECK(frames <= static_cast<int>(input.size() / 576) + 4);
    // 64 kbit/s is 8000 bytes a second: an eighth of the PCM.
    CHECK(mp3.size() > 15000);
    CHECK(mp3.size() < 17500);

    const DecodedAudio decoded = decode_mp3(mp3.data(), mp3.size());
    REQUIRE(decoded.ok);
    CHECK(decoded.sample_rate == rate);
    CHECK(decoded.channels == 1);
    // As long as what went in, give or take the encoder's padding.
    CHECK(decoded.samples.size() >= input.size());
    CHECK(decoded.samples.size() <= input.size() + 4 * 576);
    // And the same sound: the tone, as loud as it was.
    const size_t from = decoded.samples.size() / 4;
    const size_t to = decoded.samples.size() * 3 / 4;
    CHECK(frequency(decoded.samples, rate, from, to) == doctest::Approx(440.0).epsilon(0.01));
    CHECK(rms(decoded.samples, from, to) == doctest::Approx(rms(input, input.size() / 4, input.size() * 3 / 4)).epsilon(0.05));
}

TEST_CASE("mp3: the tag that says a machine made the speech is skipped by a player and read by a program") {
    const int rate = 24000;
    const std::vector<int16_t> input = tone(rate, 1.0, 440.0);
    const std::vector<uint8_t> sound = audio::make_mp3(rate, 1, input.data(), input.size());
    audio::SyntheticMark mark;
    mark.software = "Universal Local TTS 9.9";
    mark.model = "kokoro-82m";
    const std::vector<uint8_t> tag = audio::mp3_synthetic_tag(mark);

    // An ID3v2.3 tag: its ten bytes, then frames that fill exactly the size it says.
    REQUIRE(tag.size() > 10);
    CHECK(std::string(tag.begin(), tag.begin() + 3) == "ID3");
    CHECK(tag[3] == 3);
    const size_t said = (static_cast<size_t>(tag[6]) << 21) | (static_cast<size_t>(tag[7]) << 14) | (static_cast<size_t>(tag[8]) << 7) | tag[9];
    CHECK(said == tag.size() - 10);
    for (int i = 6; i < 10; ++i) CHECK(tag[static_cast<size_t>(i)] < 0x80);
    std::vector<std::string> names;
    std::string comment;
    for (size_t at = 10; at + 10 <= tag.size();) {
        const std::string name(tag.begin() + static_cast<std::ptrdiff_t>(at), tag.begin() + static_cast<std::ptrdiff_t>(at + 4));
        const size_t size = (static_cast<size_t>(tag[at + 4]) << 24) | (static_cast<size_t>(tag[at + 5]) << 16) |
                            (static_cast<size_t>(tag[at + 6]) << 8) | tag[at + 7];
        REQUIRE(at + 10 + size <= tag.size());
        if (name == "COMM") comment.assign(tag.begin() + static_cast<std::ptrdiff_t>(at + 10 + 5), tag.begin() + static_cast<std::ptrdiff_t>(at + 10 + size));
        names.push_back(name);
        at += 10 + size;
    }
    CHECK(names == std::vector<std::string>{"COMM", "TXXX", "TSSE", "PRIV"});
    CHECK(comment == "AI-generated: synthetic speech made by a text-to-speech model (kokoro-82m)");
    CHECK(audio::has_synthetic_mark(tag));
    CHECK_FALSE(audio::has_synthetic_mark(sound));

    // In front of the sound, it changes nothing of what a player plays.
    std::vector<uint8_t> file = tag;
    file.insert(file.end(), sound.begin(), sound.end());
    const DecodedAudio plain = decode_mp3(sound.data(), sound.size());
    const DecodedAudio marked = decode_mp3(file.data(), file.size());
    REQUIRE(plain.ok);
    REQUIRE(marked.ok);
    CHECK(marked.sample_rate == rate);
    CHECK(marked.samples == plain.samples);
}

TEST_CASE("mp3: encoding piece by piece gives the same bytes as encoding at once") {
    const int rate = 24000;
    const std::vector<int16_t> input = tone(rate, 1.3, 300.0);
    const std::vector<uint8_t> whole = audio::make_mp3(rate, 1, input.data(), input.size());

    audio::Mp3Encoder encoder(rate, 1);
    CHECK(encoder.bitrate_kbps() == 64);
    std::vector<uint8_t> pieces;
    size_t sent = 0;
    size_t step = 1;
    bool grew_before_the_end = false;
    while (sent < input.size()) {
        const size_t count = std::min(step, input.size() - sent);
        encoder.encode(input.data() + sent, count, pieces);
        sent += count;
        step = step * 3 + 7;  // pieces of every size, as a synthesizer hands them over
        if (sent < input.size() && !pieces.empty()) grew_before_the_end = true;
    }
    CHECK(grew_before_the_end);  // audio can be sent while more is being made
    encoder.finish(pieces);
    encoder.finish(pieces);  // asking twice adds nothing
    CHECK(pieces == whole);
    CHECK_THROWS_AS(encoder.encode(input.data(), 10, pieces), Error);
}

TEST_CASE("mp3: other sample rates and stereo keep their format; what cannot be encoded is refused") {
    struct Case {
        int rate;
        int channels;
        int version;
        int kbps;
    };
    for (const Case & c : {Case{16000, 1, 2, 64}, Case{22050, 1, 2, 64}, Case{44100, 1, 1, 96}, Case{48000, 2, 1, 128},
                           Case{8000, 1, 25, 32}}) {
        CAPTURE(c.rate);
        const std::vector<int16_t> input = tone(c.rate, 0.6, 500.0, c.channels);
        const std::vector<uint8_t> mp3 = audio::make_mp3(c.rate, c.channels, input.data(), input.size() / static_cast<size_t>(c.channels));
        const Frame first = frame_at(mp3, 0);
        REQUIRE(first.valid);
        CHECK(first.version == c.version);
        CHECK(first.sample_rate == c.rate);
        CHECK(first.kbps == c.kbps);
        CHECK(first.mono == (c.channels == 1));
        const DecodedAudio decoded = decode_mp3(mp3.data(), mp3.size());
        REQUIRE(decoded.ok);
        CHECK(decoded.sample_rate == c.rate);
        CHECK(decoded.channels == c.channels);
        const size_t count = decoded.samples.size();
        if (c.channels == 1) {
            CHECK(frequency(decoded.samples, c.rate, count / 4, count * 3 / 4) == doctest::Approx(500.0).epsilon(0.02));
        }
    }
    // A bitrate of the caller's choosing.
    const std::vector<int16_t> input = tone(24000, 0.5, 440.0);
    CHECK(frame_at(audio::make_mp3(24000, 1, input.data(), input.size(), 32), 0).kbps == 32);

    CHECK_THROWS_AS(audio::Mp3Encoder(24000, 3), Error);
    CHECK_THROWS_AS(audio::Mp3Encoder(24000, 0), Error);
    CHECK_THROWS_AS(audio::Mp3Encoder(100, 1), Error);
    // No audio at all is still a well-formed, if empty, answer.
    audio::Mp3Encoder silent(24000, 1);
    std::vector<uint8_t> nothing;
    silent.finish(nothing);
    CHECK(decode_mp3(nothing.data(), nothing.size()).samples.size() <= 4 * 576);
    CHECK(std::string(audio::Mp3Encoder::library_version()) == "3.100");
}
