// Loading a text file to read it aloud.
#pragma once

#include <QString>

#include <optional>

namespace utts::reader {

// Files larger than this are not opened: nobody listens to that much, and the whole text is
// held in memory.
inline constexpr qint64 kMaxTextFileBytes = 8 * 1024 * 1024;

// The text of a file: UTF-8 or UTF-16 as its byte order mark says, UTF-8 without one, and the
// system's own encoding for what is not valid UTF-8, as old text files are. Markdown files
// (.md, .markdown) come back without their markup. Nothing, with the reason in `error`, when
// the file cannot be read or is too large.
std::optional<QString> loadTextFile(const QString & path, QString * error = nullptr);

}  // namespace utts::reader
