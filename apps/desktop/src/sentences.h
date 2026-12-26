// Splitting a passage into sentences, to follow a reading more closely than the service's
// segments allow: one segment is often several sentences long.
#pragma once

#include <QByteArray>

#include <vector>

namespace utts::reader {

struct Span {
    qsizetype offset = 0;  // bytes into the text
    qsizetype length = 0;
};

// The sentences of `length` bytes of UTF-8 text starting at `offset`, without the white space
// around them. A sentence ends at ". ", "! ", "? " or the like, at a line break, or at a
// full-width Chinese or Japanese full stop. Very short pieces, such as "Dr.", stay with what
// follows them. Text with nothing but white space gives no sentence.
std::vector<Span> splitSentences(const QByteArray & text, qsizetype offset, qsizetype length);

}  // namespace utts::reader
