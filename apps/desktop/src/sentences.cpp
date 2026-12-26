#include "sentences.h"

#include <algorithm>
#include <cstring>

namespace utts::reader {

namespace {

constexpr qsizetype kShortestSentence = 12;  // bytes; anything shorter joins the next sentence

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

bool is_closer(char c) { return c == '"' || c == '\'' || c == ')' || c == ']' || c == '}'; }

// The length of the multi-byte sequence at `at` when it is one of `sequences`, else 0.
template <size_t N>
qsizetype match(const char * at, qsizetype left, const char * const (&sequences)[N]) {
    for (const char * const sequence : sequences) {
        const qsizetype size = static_cast<qsizetype>(std::strlen(sequence));
        if (size <= left && std::memcmp(at, sequence, static_cast<size_t>(size)) == 0) return size;
    }
    return 0;
}

// Ends that need no space after them: full-width full stop, exclamation and question marks.
const char * const kWideEnds[] = {"\xE3\x80\x82", "\xEF\xBC\x81", "\xEF\xBC\x9F"};
// The ellipsis character, and the closing quotation marks that may follow the end of a sentence.
const char * const kEllipsis[] = {"\xE2\x80\xA6"};
const char * const kWideClosers[] = {"\xE2\x80\x9D", "\xE2\x80\x99", "\xC2\xBB", "\xE3\x80\x8D", "\xE3\x80\x8F"};

}  // namespace

std::vector<Span> splitSentences(const QByteArray & text, qsizetype offset, qsizetype length) {
    std::vector<Span> sentences;
    offset = std::clamp<qsizetype>(offset, 0, text.size());
    const qsizetype end = std::clamp<qsizetype>(offset + length, offset, text.size());
    const char * const data = text.constData();

    qsizetype start = offset;
    const auto close = [&](qsizetype stop) {
        qsizetype first = start;
        qsizetype last = stop;
        while (first < last && is_space(data[first])) ++first;
        while (last > first && is_space(data[last - 1])) --last;
        if (last > first) sentences.push_back(Span{first, last - first});
        start = stop;
    };

    for (qsizetype i = offset; i < end;) {
        const char c = data[i];
        if (c == '\n') {
            close(i);
            ++i;
            continue;
        }
        if (const qsizetype wide = match(data + i, end - i, kWideEnds)) {
            i += wide;
            while (i < end) {  // closing quotation marks belong to the sentence they close
                const qsizetype closer = match(data + i, end - i, kWideClosers);
                if (closer == 0) break;
                i += closer;
            }
            close(i);
            continue;
        }
        const qsizetype ellipsis = match(data + i, end - i, kEllipsis);
        if (c == '.' || c == '!' || c == '?' || ellipsis > 0) {
            qsizetype after = i + (ellipsis > 0 ? ellipsis : 1);
            for (;;) {  // "?!", "...", and what closes a quotation or a bracket
                if (after < end && (data[after] == '.' || data[after] == '!' || data[after] == '?' || is_closer(data[after]))) {
                    ++after;
                } else if (const qsizetype more = after < end ? match(data + after, end - after, kWideClosers) : 0) {
                    after += more;
                } else {
                    break;
                }
            }
            // Only a break when white space follows: "3.14" and "example.com" stay whole.
            if (after >= end || is_space(data[after])) close(after);
            i = after;
            continue;
        }
        ++i;
    }
    close(end);

    // Pieces too short to be sentences ("Dr.", "No.") go with the one that follows.
    std::vector<Span> merged;
    for (size_t i = 0; i < sentences.size(); ++i) {
        Span span = sentences[i];
        while (span.length < kShortestSentence && i + 1 < sentences.size()) {
            const Span & next = sentences[++i];
            span.length = next.offset + next.length - span.offset;
        }
        merged.push_back(span);
    }
    return merged;
}

}  // namespace utts::reader
