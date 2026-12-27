#include "utts/core/audio/mp3.h"

#include <algorithm>
#include <string>

#include <lame.h>

#include "utts/core/error.h"

namespace utts::audio {

namespace {

// LAME reports through these when they are set; nothing of it belongs on a service's output.
void quiet(const char *, va_list) {}

// A bitrate at which speech is clean, among the ones each family of sample rates allows.
int bitrate_for(int sample_rate, int channels) {
    if (sample_rate <= 12000) return channels > 1 ? 48 : 32;  // MPEG-2.5
    if (sample_rate <= 24000) return channels > 1 ? 96 : 64;  // MPEG-2
    return channels > 1 ? 128 : 96;                           // MPEG-1
}

}  // namespace

struct Mp3Encoder::Impl {
    lame_t lame = nullptr;
    int channels = 1;
    bool finished = false;
};

Mp3Encoder::Mp3Encoder(int sample_rate, int channels, int kbps) : impl_(std::make_unique<Impl>()) {
    if (sample_rate < 8000 || sample_rate > 192000 || channels < 1 || channels > 2) {
        throw Error(ErrorCode::InvalidArgument, "MP3 needs mono or stereo audio at 8 kHz or more, not " + std::to_string(channels) +
                                                    " channel(s) at " + std::to_string(sample_rate) + " Hz");
    }
    impl_->lame = lame_init();
    if (!impl_->lame) throw Error(ErrorCode::OutOfMemory, "the MP3 encoder could not be created");
    impl_->channels = channels;
    lame_set_errorf(impl_->lame, &quiet);
    lame_set_debugf(impl_->lame, &quiet);
    lame_set_msgf(impl_->lame, &quiet);
    lame_set_in_samplerate(impl_->lame, sample_rate);
    lame_set_num_channels(impl_->lame, channels);
    lame_set_mode(impl_->lame, channels == 1 ? MONO : JOINT_STEREO);
    lame_set_VBR(impl_->lame, vbr_off);
    lame_set_brate(impl_->lame, kbps > 0 ? kbps : bitrate_for(sample_rate, channels));
    lame_set_quality(impl_->lame, 2);        // near the best the encoder does; speech is short work for it
    lame_set_bWriteVbrTag(impl_->lame, 0);   // no frame that would have to be rewritten at the end
    if (lame_init_params(impl_->lame) < 0) {
        lame_close(impl_->lame);
        impl_->lame = nullptr;
        throw Error(ErrorCode::InvalidArgument, "the MP3 encoder does not accept " + std::to_string(sample_rate) + " Hz at " +
                                                    std::to_string(kbps) + " kbit/s");
    }
}

Mp3Encoder::~Mp3Encoder() {
    if (impl_->lame) lame_close(impl_->lame);
}

int Mp3Encoder::bitrate_kbps() const noexcept { return lame_get_brate(impl_->lame); }

const char * Mp3Encoder::library_version() noexcept { return get_lame_short_version(); }

void Mp3Encoder::encode(const int16_t * samples, size_t frames, std::vector<uint8_t> & out) {
    if (impl_->finished) throw Error(ErrorCode::Internal, "the MP3 encoder was already finished");
    // In pieces, so that the room LAME asks for (5/4 of the samples plus 7200 bytes) stays small.
    constexpr size_t kPiece = 8192;
    while (frames > 0) {
        const size_t count = std::min(frames, kPiece);
        const size_t room = count * 5 / 4 + 7200;
        const size_t before = out.size();
        out.resize(before + room);
        short * const input = const_cast<short *>(samples);  // LAME's signatures are not const; it only reads
        const int written = impl_->channels == 1
                                ? lame_encode_buffer(impl_->lame, input, input, static_cast<int>(count), out.data() + before,
                                                     static_cast<int>(room))
                                : lame_encode_buffer_interleaved(impl_->lame, input, static_cast<int>(count), out.data() + before,
                                                                 static_cast<int>(room));
        out.resize(before + static_cast<size_t>(std::max(written, 0)));
        if (written < 0) throw Error(ErrorCode::Internal, "the MP3 encoder failed (" + std::to_string(written) + ")");
        samples += count * static_cast<size_t>(impl_->channels);
        frames -= count;
    }
}

void Mp3Encoder::finish(std::vector<uint8_t> & out) {
    if (impl_->finished) return;
    impl_->finished = true;
    const size_t before = out.size();
    out.resize(before + 7200);
    const int written = lame_encode_flush(impl_->lame, out.data() + before, 7200);
    out.resize(before + static_cast<size_t>(std::max(written, 0)));
    if (written < 0) throw Error(ErrorCode::Internal, "the MP3 encoder failed (" + std::to_string(written) + ")");
}

std::vector<uint8_t> make_mp3(int sample_rate, int channels, const int16_t * samples, size_t frames, int kbps) {
    Mp3Encoder encoder(sample_rate, channels, kbps);
    std::vector<uint8_t> out;
    encoder.encode(samples, frames, out);
    encoder.finish(out);
    return out;
}

}  // namespace utts::audio
