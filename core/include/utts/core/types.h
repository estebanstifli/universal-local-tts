#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace utts {

struct AudioFormat {
    int sample_rate = 0;
    int channels = 1;
};

// Lower value runs first. Screen readers and OS speech APIs are interactive; exports are batch.
enum class Priority : int {
    Interactive = 0,
    Normal = 1,
    Batch = 2,
};

enum class InputFormat : int {
    Plain = 0,
    Markdown = 1,
};

struct SynthesisRequest {
    std::string text;
    std::string model;     // catalog model id; empty selects the default model
    std::string voice;     // voice id; empty selects the model's default voice
    std::string language;  // empty derives it from the voice
    float speed = 1.0f;    // 1.0 = model's natural rate
    float volume = 1.0f;   // linear gain applied by the service
    Priority priority = Priority::Normal;
    // True when the audio is played as it arrives: the text is then split so that the first
    // audio comes early. False when only the complete result matters: fewer, longer segments.
    bool streaming = true;
    InputFormat input_format = InputFormat::Plain;
    std::optional<int64_t> seed;
    std::map<std::string, std::string> options;  // extra engine request options
    std::string client;                          // label used in logs and metrics
};

// One synthesized unit of text. Offsets are UTF-8 byte offsets into the text that was segmented:
// the request text, or its Markdown-stripped form when input_format is Markdown.
struct SegmentInfo {
    uint32_t index = 0;
    uint32_t count = 0;
    uint64_t text_offset = 0;
    uint64_t text_length = 0;
    uint64_t audio_offset_frames = 0;
    uint64_t audio_frames = 0;
    std::string text;
};

struct SynthesisStats {
    std::string model;
    std::string voice;
    std::string backend;
    int sample_rate = 0;
    uint64_t audio_frames = 0;
    uint32_t segments = 0;
    double audio_ms = 0;        // duration of the generated audio
    double queue_ms = 0;        // submit -> first segment picked up
    double load_ms = 0;         // model load time paid by this request (0 when already resident)
    double first_audio_ms = 0;  // submit -> first PCM available
    double synth_ms = 0;        // inference wall time, all segments
    double total_ms = 0;        // submit -> end
    double rtf = 0;             // synth_ms / audio_ms
    bool cancelled = false;
};

}  // namespace utts
