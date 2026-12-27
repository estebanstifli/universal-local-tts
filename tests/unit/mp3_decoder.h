#pragma once

// Decodes MP3 with a decoder that has nothing to do with the encoder under test (the one inside
// miniaudio), so that the tests check what a player would get and not what LAME says it wrote.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace utts::test {

struct DecodedAudio {
    bool ok = false;
    int sample_rate = 0;
    int channels = 0;
    std::vector<int16_t> samples;  // interleaved
};

DecodedAudio decode_mp3(const uint8_t * data, size_t size);

}  // namespace utts::test
