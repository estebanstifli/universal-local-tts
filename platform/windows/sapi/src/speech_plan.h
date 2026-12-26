// Turns the list of text fragments SAPI hands to an engine into the requests to send to the TTS
// service, and maps what the service reports back (byte ranges of UTF-8 text) to the positions
// SAPI events use (UTF-16 offsets into the text the application passed to Speak).
//
// Nothing here touches COM or the service, so all of it is unit-tested.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace utts::sapi {

// One SPVTEXTFRAG, reduced to what the engine uses.
struct Fragment {
    enum class Action { Speak, Silence, Bookmark, SpellOut, Pronounce, Ignore };
    Action action = Action::Speak;
    std::wstring_view text;      // the fragment's text; for a bookmark, its name
    uint32_t source_offset = 0;  // UTF-16 offset of `text` in the text given to Speak
    int rate_adjust = 0;         // -10 .. 10, added to the voice's rate
    unsigned volume = 100;       // 0 .. 100, multiplied with the voice's volume
    unsigned silence_ms = 0;
};

// A stretch of a request's UTF-8 text and the fragment text it came from.
struct Span {
    size_t utf8_begin = 0;
    size_t utf8_length = 0;
    uint32_t source_offset = 0;  // UTF-16 offset in the original text
    uint32_t source_length = 0;  // UTF-16 units
    // True when the UTF-8 text is not a plain transcoding of the source (spelled-out text, a
    // separator this code inserted): positions inside it map to the whole source range.
    bool opaque = false;
};

struct Step {
    enum class Kind { Speak, Silence, Bookmark };
    Kind kind = Kind::Speak;

    // Speak
    std::string text;        // UTF-8, sent to the service
    std::vector<Span> spans; // in order, covering `text`
    int rate_adjust = 0;
    unsigned volume = 100;

    // Silence
    unsigned silence_ms = 0;

    // Bookmark
    std::wstring bookmark;
    uint32_t source_offset = 0;
};

// Consecutive spoken fragments with the same rate and volume become one request, so that the
// service sees whole sentences and not the pieces an XML tag cut them into.
std::vector<Step> plan_speech(const std::vector<Fragment> & fragments);

// A range of the original text, in UTF-16 units.
struct SourceRange {
    uint32_t offset = 0;
    uint32_t length = 0;
};

// The original text a UTF-8 byte range of a step came from. The range is clamped to the step.
SourceRange source_range(const Step & step, size_t utf8_begin, size_t utf8_length);

// A word of a step's text, as a UTF-8 byte range.
struct Word {
    size_t utf8_begin = 0;
    size_t utf8_length = 0;
};

// The words (runs of non-space characters that contain a letter or a digit) inside a byte range.
std::vector<Word> words_in(const Step & step, size_t utf8_begin, size_t utf8_length);

// The sentences inside a byte range, without the white space around them. A range with no
// sentence punctuation is one sentence.
std::vector<Word> sentences_in(const Step & step, size_t utf8_begin, size_t utf8_length);

// SAPI's rate scale: every 10 steps triple or third the speed. Clamped to -10 .. 10.
double speed_from_rate(int rate);

std::string utf8_from_wide(std::wstring_view wide);
std::wstring wide_from_utf8(std::string_view utf8);

}  // namespace utts::sapi
