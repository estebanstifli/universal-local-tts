#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace utts::audio {

// What a sound file made by this program says about itself: that the speech in it was made by a
// machine. The programs write it into every file they save, as the European AI Act asks of
// whoever offers a system that generates speech (Article 50(2): marked in a machine-readable
// format).
//
// It is metadata, in the two forms other programs read:
//   - an XMP packet whose Iptc4xmpExt:DigitalSourceType is IPTC's "trainedAlgorithmicMedia",
//     the term news agencies and the big platforms use for media made by a model;
//   - a comment in the file's own tags (the INFO list of a WAV, the ID3 tag of an MP3), which
//     is what a file manager or a player shows.
//
// It is not a watermark in the sound: converting the file to another format, or recording what
// the loudspeaker plays, loses it.
struct SyntheticMark {
    std::string software;  // "Universal Local TTS 0.1.2"
    std::string model;     // the model that spoke, when it is known
};

// The term of IPTC's Digital Source Type vocabulary for media made by a trained model.
inline constexpr const char * kSyntheticSourceType = "http://cv.iptc.org/newscodes/digitalsourcetype/trainedAlgorithmicMedia";

// The sentence the comment of a marked file says, with the model after it when there is one.
std::string synthetic_comment(const SyntheticMark & mark);

// The chunks that follow the samples of a WAV file: "LIST" with an INFO list, and "_PMX" with
// the XMP packet. Give their size to make_wav_header() as what trails the samples.
std::vector<uint8_t> wav_synthetic_chunks(const SyntheticMark & mark);

// The ID3v2.3 tag an MP3 file opens with: a comment, the software, and the XMP packet in a
// private frame, as the XMP specification has it. With `size`, the tag is filled with padding
// up to that many bytes, so that a file written as the sound arrives can leave room for a tag
// that names the model, which is known at the end; a tag that would not fit is empty.
std::vector<uint8_t> mp3_synthetic_tag(const SyntheticMark & mark, size_t size = 0);

// Whether the bytes of a file carry the mark: its source type, where a program looks for it.
bool has_synthetic_mark(std::span<const uint8_t> file);

}  // namespace utts::audio
