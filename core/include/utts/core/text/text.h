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

struct Segment {
    size_t offset = 0;  // UTF-8 byte offset into the segmented text
    size_t length = 0;  // UTF-8 byte length of the span (untrimmed)
    std::string text;   // normalized text to synthesize
};

// Budgets are in characters of ordinary text. Digits and symbols that are read out as words
// ("7", "%", "@") count several times over, because they stand for that much more speech.
struct SegmenterOptions {
    // Budget of the first segment. Kept short so audio starts quickly.
    size_t first_chunk_chars = 80;
    // Budget once warmed up; it doubles from first_chunk_chars up to this.
    size_t max_chunk_chars = 240;
};

// Splits text into sentence-aligned segments that fit the budget. Sentences longer than the
// budget are cut at clause punctuation, then at whitespace, then hard. Segments are contiguous
// and cover every non-blank part of the input in order.
std::vector<Segment> segment_text(std::string_view text, const SegmenterOptions & options = {});

// Splits `text` into two non-empty parts near its middle, at whitespace when there is any in the
// middle half and between two characters otherwise. Returns false when the text is too short to
// be worth splitting. Used to retry a segment the engine rejected as too long.
bool split_in_two(std::string_view text, std::string & first, std::string & second);

}  // namespace utts::text
