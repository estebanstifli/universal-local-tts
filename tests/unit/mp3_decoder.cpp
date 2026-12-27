#include "mp3_decoder.h"

// Only the decoding half of miniaudio, and of that only MP3.
#define MA_NO_DEVICE_IO
#define MA_NO_THREADING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#define MA_NO_WAV
#define MA_NO_FLAC
#define MINIAUDIO_IMPLEMENTATION
#if defined(_MSC_VER)
#pragma warning(push, 0)
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wpedantic"
#endif
#include <miniaudio.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace utts::test {

DecodedAudio decode_mp3(const uint8_t * data, size_t size) {
    DecodedAudio audio;
    // The format of the file itself: no conversion asked for.
    ma_decoder_config config = ma_decoder_config_init(ma_format_s16, 0, 0);
    config.encodingFormat = ma_encoding_format_mp3;
    ma_decoder decoder;
    if (ma_decoder_init_memory(data, size, &config, &decoder) != MA_SUCCESS) return audio;
    audio.sample_rate = static_cast<int>(decoder.outputSampleRate);
    audio.channels = static_cast<int>(decoder.outputChannels);
    std::vector<int16_t> piece(4096 * static_cast<size_t>(audio.channels));
    for (;;) {
        ma_uint64 frames = 0;
        const ma_result result = ma_decoder_read_pcm_frames(&decoder, piece.data(), 4096, &frames);
        audio.samples.insert(audio.samples.end(), piece.begin(), piece.begin() + static_cast<ptrdiff_t>(frames * audio.channels));
        if (result != MA_SUCCESS || frames == 0) break;
    }
    ma_decoder_uninit(&decoder);
    audio.ok = true;
    return audio;
}

}  // namespace utts::test
