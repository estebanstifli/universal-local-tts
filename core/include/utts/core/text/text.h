#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace utts::text {

// ---- UTF-8 helpers ---------------------------------------------------------

// Decodes one code point starting at `pos`. Returns its byte length (1..4) and stores the code
// point. Invalid sequences decode as U+FFFD with length 1, so iteration always advances.
size_t decode_utf8(std::string_view text, size_t pos, char32_t & out) noexcept;
void append_utf8(std::string & out, char32_t code_point);
// Returns `text` with invalid UTF-8 sequences replaced by U+FFFD.
std::string sanitize_utf8(std::string_view text);
size_t count_code_points(std::string_view text) noexcept;

// ---- Normalization ---------------------------------------------------------

// Cleanup applied to one segment right before synthesis. It never needs offsets, so it is free to
// change length: collapses whitespace, drops control and zero-width characters, maps typographic
// quotes and non-breaking spaces to plain forms, trims.
std::string normalize_for_speech(std::string_view text);

// Converts Markdown or simple HTML to speakable plain text: drops emphasis and heading markers,
// speaks link labels instead of URLs, omits fenced code blocks, turns table pipes into pauses.
std::string strip_markdown(std::string_view text);

// ---- Segmentation ----------------------------------------------------------

// Where a segment stops, which decides how long a pause belongs after it.
enum class Break {
    Sentence,  // at the end of a sentence
    Clause,    // inside a sentence, at clause punctuation
    Word,      // inside a clause, between two words or, failing that, anywhere
};

struct Segment {
    size_t offset = 0;  // UTF-8 byte offset into the segmented text
    size_t length = 0;  // UTF-8 byte length of the span (untrimmed)
    std::string text;   // normalized text to synthesize
    size_t cost = 0;    // how much speech it stands for, in the units budgets are measured in
    Break ends_at = Break::Sentence;
};

// Budgets are in characters of ordinary text. Digits and symbols that are read out as words
// ("7", "%", "@") count several times over, because they stand for that much more speech.
struct SegmenterOptions {
    // Budget of the first segment. Kept short so audio starts quickly.
    size_t first_chunk_chars = 80;
    // The first segment ends at the first sentence boundary once it holds this much, so a short
    // opening sentence is heard without waiting for the ones behind it. 0 turns this off.
    size_t quick_start_chars = 20;
    // Largest budget of any segment.
    size_t max_chunk_chars = 240;
    // How fast the engine is expected to be: synthesis time / audio duration. Each later segment
    // is budgeted so that it is ready before the audio ahead of it has played out; a faster
    // engine reaches max_chunk_chars sooner. At 0.5 the budget doubles from one segment to the
    // next.
    //
    // From kKeepsUpRtf on, the engine is not ahead of the playback by enough for any budget to
    // keep the audio continuous: there will be waits, and they belong where the text pauses.
    // Sentences are then kept whole, up to max_chunk_chars.
    double expected_rtf = 0.5;
    // What every inference call costs on top of its text, expressed as the amount of text that
    // would take as long: models synthesize padding silence that is then thrown away.
    double call_overhead_chars = 0;
};

// The engine speed from which sentences are no longer cut to keep the audio continuous.
inline constexpr double kKeepsUpRtf = 0.9;

// Splits text into sentence-aligned segments. A budget says how much text a segment should
// hold for its audio to be ready in time, and only max_chunk_chars is a limit: a model starts
// every segment anew, so a cut inside a sentence is heard, and a short wait where the text
// pauses anyway is not. Sentences are joined while they fit the budget. One that is a quarter
// over it is still kept whole. A longer one is cut at clause punctuation inside the budget, and
// failing that at the first such mark or at its own end, up to twice the budget (twice the
// first one, when it is larger). Between two words, and then anywhere, it is cut only when
// there is nothing else within that reach.
// Segments are contiguous and cover every non-blank part of the input in order.
std::vector<Segment> segment_text(std::string_view text, const SegmenterOptions & options = {});

// Splits `text` into two non-empty parts near its middle, at whitespace when there is any in the
// middle half and between two characters otherwise. Returns false when the text is too short to
// be worth splitting. Used to retry a segment the engine rejected as too long.
bool split_in_two(std::string_view text, std::string & first, std::string & second);

}  // namespace utts::text
