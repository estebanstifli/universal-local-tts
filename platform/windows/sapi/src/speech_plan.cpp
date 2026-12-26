#include "speech_plan.h"

#include <algorithm>
#include <cmath>

#include <windows.h>

namespace utts::sapi {

namespace {

bool is_space(wchar_t c) { return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c == 0x00A0 || c == 0x3000; }

bool is_blank(std::wstring_view text) { return std::all_of(text.begin(), text.end(), is_space); }

bool ascii_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

bool ascii_alnum(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

// Counts as part of a word: a letter or digit, or any non-ASCII character.
bool word_char(char c) { return ascii_alnum(c) || (static_cast<unsigned char>(c) & 0x80) != 0; }

bool ends_a_sentence(wchar_t c) { return c == L'.' || c == L'!' || c == L'?' || c == L':' || c == L';' || c == 0x2026; }

// UTF-16 units taken by the characters that start in text[begin, end).
uint32_t utf16_units(const std::string & text, size_t begin, size_t end) {
    uint32_t units = 0;
    for (size_t i = begin; i < end && i < text.size(); ++i) {
        const unsigned char byte = static_cast<unsigned char>(text[i]);
        if ((byte & 0xC0) == 0x80) continue;  // continuation byte
        units += byte >= 0xF0 ? 2u : 1u;      // four-byte sequences are surrogate pairs
    }
    return units;
}

// "abc" -> "a, b, c": the service has no spelling mode, a comma-separated list reads as one.
std::wstring spelled_out(std::wstring_view text) {
    std::wstring out;
    for (const wchar_t c : text) {
        if (is_space(c)) continue;
        if (!out.empty()) out += L", ";
        out += c;
    }
    return out;
}

void append(Step & step, std::wstring_view text, uint32_t source_offset, uint32_t source_length, bool opaque) {
    const std::string utf8 = utf8_from_wide(text);
    if (utf8.empty()) return;
    Span span;
    span.utf8_begin = step.text.size();
    span.utf8_length = utf8.size();
    span.source_offset = source_offset;
    span.source_length = source_length;
    span.opaque = opaque;
    step.text += utf8;
    step.spans.push_back(span);
}

uint32_t map_position(const Step & step, size_t position, bool end_of_range) {
    for (const Span & span : step.spans) {
        const size_t span_end = span.utf8_begin + span.utf8_length;
        // The end of a range that stops exactly where a span stops belongs to that span.
        const bool inside = end_of_range ? (position > span.utf8_begin && position <= span_end)
                                         : (position >= span.utf8_begin && position < span_end);
        if (!inside) continue;
        if (span.opaque) return end_of_range ? span.source_offset + span.source_length : span.source_offset;
        return span.source_offset + utf16_units(step.text, span.utf8_begin, position);
    }
    if (step.spans.empty()) return 0;
    if (position <= step.spans.front().utf8_begin) return step.spans.front().source_offset;
    return step.spans.back().source_offset + step.spans.back().source_length;
}

}  // namespace

std::string utf8_from_wide(std::wstring_view wide) {
    if (wide.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    std::string utf8(static_cast<size_t>(size > 0 ? size : 0), '\0');
    if (size > 0) WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), utf8.data(), size, nullptr, nullptr);
    return utf8;
}

std::wstring wide_from_utf8(std::string_view utf8) {
    if (utf8.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring wide(static_cast<size_t>(size > 0 ? size : 0), L'\0');
    if (size > 0) MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), size);
    return wide;
}

std::vector<Step> plan_speech(const std::vector<Fragment> & fragments) {
    std::vector<Step> steps;
    bool open = false;  // the last step is a Speak step that can still take text
    std::wstring_view previous_text;

    for (const Fragment & fragment : fragments) {
        switch (fragment.action) {
        case Fragment::Action::Ignore:
            break;
        case Fragment::Action::Silence: {
            Step step;
            step.kind = Step::Kind::Silence;
            step.silence_ms = fragment.silence_ms;
            if (step.silence_ms > 0) steps.push_back(std::move(step));
            open = false;
            break;
        }
        case Fragment::Action::Bookmark: {
            Step step;
            step.kind = Step::Kind::Bookmark;
            step.bookmark = std::wstring(fragment.text);
            step.source_offset = fragment.source_offset;
            steps.push_back(std::move(step));
            open = false;
            break;
        }
        case Fragment::Action::Speak:
        case Fragment::Action::SpellOut:
        case Fragment::Action::Pronounce: {
            if (fragment.text.empty()) break;
            const bool blank = is_blank(fragment.text);
            const bool fits = open && steps.back().rate_adjust == fragment.rate_adjust &&
                              steps.back().volume == fragment.volume;
            if (blank && !fits) break;  // white space on its own says nothing
            if (!fits) {
                Step step;
                step.kind = Step::Kind::Speak;
                step.rate_adjust = fragment.rate_adjust;
                step.volume = fragment.volume;
                steps.push_back(std::move(step));
                open = true;
                previous_text = {};
            }
            Step & step = steps.back();
            const uint32_t length = static_cast<uint32_t>(fragment.text.size());
            // A tag can sit between two sentences with no space around it ("<p>One.</p><p>Two.</p>").
            if (!previous_text.empty() && ends_a_sentence(previous_text.back()) && !is_space(fragment.text.front())) {
                append(step, L" ", fragment.source_offset, 0, true);
            }
            if (fragment.action == Fragment::Action::SpellOut) {
                append(step, spelled_out(fragment.text), fragment.source_offset, length, true);
            } else {
                append(step, fragment.text, fragment.source_offset, length, false);
            }
            previous_text = fragment.text;
            break;
        }
        }
    }

    // A request with nothing to say would come back from the service as an error.
    steps.erase(std::remove_if(steps.begin(), steps.end(),
                               [](const Step & step) {
                                   return step.kind == Step::Kind::Speak &&
                                          std::none_of(step.text.begin(), step.text.end(), word_char);
                               }),
                steps.end());
    return steps;
}

SourceRange source_range(const Step & step, size_t utf8_begin, size_t utf8_length) {
    const size_t begin = std::min(utf8_begin, step.text.size());
    const size_t end = std::min(begin + utf8_length, step.text.size());
    SourceRange range;
    range.offset = map_position(step, begin, false);
    const uint32_t last = end > begin ? map_position(step, end, true) : range.offset;
    range.length = last > range.offset ? last - range.offset : 0;
    return range;
}

std::vector<Word> words_in(const Step & step, size_t utf8_begin, size_t utf8_length) {
    std::vector<Word> words;
    const std::string & text = step.text;
    const size_t end = std::min(utf8_begin + utf8_length, text.size());
    size_t i = std::min(utf8_begin, text.size());
    while (i < end) {
        while (i < end && ascii_space(text[i])) ++i;
        size_t first = i;
        while (i < end && !ascii_space(text[i])) ++i;
        size_t last = i;
        // Punctuation around the word is not part of it.
        while (first < last && !word_char(text[first])) ++first;
        while (last > first && !word_char(text[last - 1])) --last;
        if (last > first) words.push_back({first, last - first});
    }
    return words;
}

std::vector<Word> sentences_in(const Step & step, size_t utf8_begin, size_t utf8_length) {
    std::vector<Word> sentences;
    const std::string & text = step.text;
    const size_t end = std::min(utf8_begin + utf8_length, text.size());
    const auto starts_with = [&](size_t at, const char * bytes) { return text.compare(at, 3, bytes) == 0; };
    const auto add = [&](size_t first, size_t last) {
        while (first < last && ascii_space(text[first])) ++first;
        while (last > first && ascii_space(text[last - 1])) --last;
        if (std::any_of(text.begin() + static_cast<std::ptrdiff_t>(first), text.begin() + static_cast<std::ptrdiff_t>(last),
                        word_char)) {
            sentences.push_back({first, last - first});
        }
    };
    size_t first = std::min(utf8_begin, text.size());
    for (size_t i = first; i < end;) {
        size_t stop = 0;  // length of the sentence-ending mark at i, if there is one
        const char c = text[i];
        if (c == '.' || c == '!' || c == '?') {
            // "3.5" and "example.com" do not end a sentence: the mark must be followed by a space.
            if (i + 1 >= end || ascii_space(text[i + 1])) stop = 1;
        } else if (i + 3 <= end && (starts_with(i, "\xE3\x80\x82") || starts_with(i, "\xEF\xBC\x81") ||
                                    starts_with(i, "\xEF\xBC\x9F"))) {
            stop = 3;  // ideographic full stop, fullwidth exclamation and question marks
        }
        if (stop == 0) {
            ++i;
            continue;
        }
        add(first, i + stop);
        i += stop;
        first = i;
    }
    add(first, end);
    return sentences;
}

double speed_from_rate(int rate) {
    return std::pow(3.0, std::clamp(rate, -10, 10) / 10.0);
}

}  // namespace utts::sapi
