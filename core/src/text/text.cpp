#include "utts/core/text/text.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>

namespace utts::text {

// ---------------------------------------------------------------------------
// UTF-8
// ---------------------------------------------------------------------------

size_t decode_utf8(std::string_view text, size_t pos, char32_t & out) noexcept {
    const auto byte = [&](size_t i) { return static_cast<unsigned char>(text[i]); };
    const unsigned char lead = byte(pos);
    if (lead < 0x80) {
        out = lead;
        return 1;
    }
    size_t length = 0;
    char32_t code = 0;
    char32_t minimum = 0;
    if ((lead & 0xE0) == 0xC0) {
        length = 2;
        code = lead & 0x1F;
        minimum = 0x80;
    } else if ((lead & 0xF0) == 0xE0) {
        length = 3;
        code = lead & 0x0F;
        minimum = 0x800;
    } else if ((lead & 0xF8) == 0xF0) {
        length = 4;
        code = lead & 0x07;
        minimum = 0x10000;
    } else {
        out = 0xFFFD;
        return 1;
    }
    if (pos + length > text.size()) {
        out = 0xFFFD;
        return 1;
    }
    for (size_t i = 1; i < length; ++i) {
        const unsigned char next = byte(pos + i);
        if ((next & 0xC0) != 0x80) {
            out = 0xFFFD;
            return 1;
        }
        code = (code << 6) | (next & 0x3F);
    }
    if (code < minimum || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) {
        out = 0xFFFD;
        return 1;
    }
    out = code;
    return length;
}

void append_utf8(std::string & out, char32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

std::string sanitize_utf8(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (size_t pos = 0; pos < text.size();) {
        char32_t cp = 0;
        pos += decode_utf8(text, pos, cp);
        append_utf8(out, cp);
    }
    return out;
}

size_t count_code_points(std::string_view text) noexcept {
    size_t count = 0;
    for (size_t pos = 0; pos < text.size(); ++count) {
        char32_t cp = 0;
        pos += decode_utf8(text, pos, cp);
    }
    return count;
}

namespace {

bool is_space(char32_t cp) noexcept {
    switch (cp) {
        case U' ': case U'\t': case U'\n': case U'\r': case U'\v': case U'\f':
        case 0x00A0: case 0x1680: case 0x2028: case 0x2029: case 0x202F: case 0x205F: case 0x3000:
            return true;
        default:
            return cp >= 0x2000 && cp <= 0x200A;
    }
}

bool is_invisible(char32_t cp) noexcept {
    return cp == 0x200B || cp == 0x200C || cp == 0x200D || cp == 0x2060 || cp == 0xFEFF ||
           cp == 0x00AD || cp == 0xFFFD;
}

bool is_control(char32_t cp) noexcept {
    return cp < 0x20 || (cp >= 0x7F && cp <= 0x9F);
}

bool is_digit(char32_t cp) noexcept { return cp >= U'0' && cp <= U'9'; }

bool is_ascii_alpha(char32_t cp) noexcept {
    return (cp >= U'a' && cp <= U'z') || (cp >= U'A' && cp <= U'Z');
}

// Letters as far as abbreviation and case heuristics need them: ASCII plus Latin-1/Latin
// Extended, Greek and Cyrillic. Scripts without case never trigger the lowercase rule.
bool is_letter(char32_t cp) noexcept {
    return is_ascii_alpha(cp) || (cp >= 0x00C0 && cp <= 0x024F && cp != 0x00D7 && cp != 0x00F7) ||
           (cp >= 0x0370 && cp <= 0x03FF) || (cp >= 0x0400 && cp <= 0x04FF);
}

bool is_lower(char32_t cp) noexcept {
    if (cp >= U'a' && cp <= U'z') return true;
    if (cp >= 0x00DF && cp <= 0x00FF && cp != 0x00F7) return true;
    if (cp >= 0x0100 && cp <= 0x017F) return (cp & 1) != 0;  // Latin Extended-A alternates case
    if (cp >= 0x03B1 && cp <= 0x03C9) return true;
    if (cp >= 0x0430 && cp <= 0x045F) return true;
    return false;
}

bool is_upper(char32_t cp) noexcept { return is_letter(cp) && !is_lower(cp); }

char32_t ascii_lower(char32_t cp) noexcept {
    return (cp >= U'A' && cp <= U'Z') ? cp + 32 : cp;
}

}  // namespace

// ---------------------------------------------------------------------------
// Normalization
// ---------------------------------------------------------------------------

std::string normalize_for_speech(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    bool pending_space = false;
    for (size_t pos = 0; pos < text.size();) {
        char32_t cp = 0;
        pos += decode_utf8(text, pos, cp);
        if (is_space(cp)) {
            pending_space = !out.empty();
            continue;
        }
        if (is_control(cp) || is_invisible(cp)) continue;
        switch (cp) {
            case 0x2018: case 0x2019: case 0x201A: case 0x201B: case 0x2032: cp = U'\''; break;
            case 0x201C: case 0x201D: case 0x201E: case 0x201F: case 0x2033: cp = U'"'; break;
            case 0x2010: case 0x2011: cp = U'-'; break;
            default: break;
        }
        if (pending_space) {
            out.push_back(' ');
            pending_space = false;
        }
        append_utf8(out, cp);
    }
    return out;
}

namespace {

std::string_view trim_view(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

bool starts_with(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

bool is_rule_line(std::string_view line) {
    if (line.size() < 3) return false;
    const char mark = line.front();
    if (mark != '-' && mark != '*' && mark != '_') return false;
    size_t count = 0;
    for (char c : line) {
        if (c == mark) ++count;
        else if (c != ' ') return false;
    }
    return count >= 3;
}

bool is_table_separator(std::string_view line) {
    if (line.find('|') == std::string_view::npos || line.find('-') == std::string_view::npos) return false;
    return line.find_first_not_of("|-: \t") == std::string_view::npos;
}

void decode_entity(std::string_view s, size_t & i, std::string & out) {
    // s[i] == '&'. Decodes a known entity and advances i past it, or emits '&'.
    const size_t end = s.find(';', i);
    if (end == std::string_view::npos || end - i > 10) {
        out.push_back('&');
        ++i;
        return;
    }
    const std::string_view name = s.substr(i + 1, end - i - 1);
    char32_t cp = 0;
    if (name == "amp") cp = U'&';
    else if (name == "lt") cp = U'<';
    else if (name == "gt") cp = U'>';
    else if (name == "quot") cp = U'"';
    else if (name == "apos") cp = U'\'';
    else if (name == "nbsp") cp = U' ';
    else if (name.size() > 1 && name[0] == '#') {
        const bool hex = name.size() > 2 && (name[1] == 'x' || name[1] == 'X');
        char32_t value = 0;
        bool valid = true;
        for (size_t k = hex ? 2 : 1; k < name.size() && valid; ++k) {
            const char c = name[k];
            if (hex && std::isxdigit(static_cast<unsigned char>(c))) {
                value = value * 16 + static_cast<char32_t>(std::isdigit(static_cast<unsigned char>(c)) ? c - '0' : (std::tolower(c) - 'a' + 10));
            } else if (!hex && std::isdigit(static_cast<unsigned char>(c))) {
                value = value * 10 + static_cast<char32_t>(c - '0');
            } else {
                valid = false;
            }
            if (value > 0x10FFFF) valid = false;
        }
        if (valid && value != 0) cp = value;
    }
    if (cp == 0) {
        out.push_back('&');
        ++i;
        return;
    }
    append_utf8(out, cp);
    i = end + 1;
}

// Inline Markdown and HTML: links, images, code spans, emphasis, tags, entities.
std::string strip_inline(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    const auto prev_is_word = [&] {
        return !out.empty() && (std::isalnum(static_cast<unsigned char>(out.back())) ||
                                (static_cast<unsigned char>(out.back()) & 0x80));
    };
    for (size_t i = 0; i < s.size();) {
        const char c = s[i];
        if (c == '\\' && i + 1 < s.size() && std::ispunct(static_cast<unsigned char>(s[i + 1]))) {
            out.push_back(s[i + 1]);
            i += 2;
            continue;
        }
        if (c == '!' && i + 1 < s.size() && s[i + 1] == '[') {
            ++i;  // image: fall through to the link handling, which speaks the alt text
            continue;
        }
        if (c == '[') {
            const size_t close = s.find(']', i + 1);
            if (close != std::string_view::npos && close + 1 < s.size() && s[close + 1] == '(') {
                const size_t paren = s.find(')', close + 2);
                if (paren != std::string_view::npos) {
                    out += strip_inline(s.substr(i + 1, close - i - 1));
                    i = paren + 1;
                    continue;
                }
            }
            if (close != std::string_view::npos && close == i + 2 && (s[i + 1] == ' ' || s[i + 1] == 'x' || s[i + 1] == 'X')) {
                i = close + 1;  // task list marker
                continue;
            }
        }
        if (c == '`') {
            ++i;
            continue;
        }
        if (c == '*' || c == '~') {
            const bool space_before = i == 0 || s[i - 1] == ' ';
            const bool space_after = i + 1 >= s.size() || s[i + 1] == ' ';
            if (c == '*' && space_before && space_after) {
                out.push_back(c);  // a lone asterisk, as in "2 * 3"
            }
            ++i;
            continue;
        }
        if (c == '_') {
            const bool next_is_word = i + 1 < s.size() && (std::isalnum(static_cast<unsigned char>(s[i + 1])) ||
                                                           (static_cast<unsigned char>(s[i + 1]) & 0x80));
            if (prev_is_word() && next_is_word) out.push_back('_');  // snake_case stays intact
            ++i;
            continue;
        }
        if (c == '<') {
            const bool tag_like = i + 1 < s.size() && (std::isalpha(static_cast<unsigned char>(s[i + 1])) ||
                                                       s[i + 1] == '/' || s[i + 1] == '!');
            const size_t close = tag_like ? s.find('>', i + 1) : std::string_view::npos;
            if (close != std::string_view::npos) {
                const std::string_view inner = s.substr(i + 1, close - i - 1);
                if (starts_with(inner, "http://") || starts_with(inner, "https://") || starts_with(inner, "mailto:")) {
                    out += inner;  // autolink: keep the address
                } else if (starts_with(inner, "br") || starts_with(inner, "/p") || starts_with(inner, "/div") ||
                           starts_with(inner, "/li") || starts_with(inner, "/h")) {
                    out.push_back(' ');
                }
                i = close + 1;
                continue;
            }
        }
        if (c == '&') {
            decode_entity(s, i, out);
            continue;
        }
        out.push_back(c);
        ++i;
    }
    return out;
}

bool ends_with_terminal(std::string_view s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '"' || s.back() == '\'' || s.back() == ')')) {
        s.remove_suffix(1);
    }
    if (s.empty()) return true;
    const char c = s.back();
    if (c == '.' || c == '!' || c == '?' || c == ':' || c == ';' || c == ',') return true;
    // "…" U+2026 and CJK full stops end in these UTF-8 bytes.
    return s.size() >= 3 && (s.substr(s.size() - 3) == "\xE2\x80\xA6" || s.substr(s.size() - 3) == "\xE3\x80\x82");
}

}  // namespace

std::string strip_markdown(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    bool in_fence = false;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string_view::npos) eol = text.size();
        std::string_view line = trim_view(text.substr(pos, eol - pos));
        pos = eol + 1;

        if (starts_with(line, "```") || starts_with(line, "~~~")) {
            in_fence = !in_fence;
            continue;
        }
        if (in_fence) continue;
        if (line.empty() || is_rule_line(line) || is_table_separator(line)) {
            out.push_back('\n');
            continue;
        }

        bool heading = false;
        while (starts_with(line, ">")) line = trim_view(line.substr(1));
        if (line.front() == '#') {
            size_t level = 0;
            while (level < line.size() && line[level] == '#') ++level;
            if (level <= 6 && level < line.size() && line[level] == ' ') {
                line = trim_view(line.substr(level));
                while (!line.empty() && line.back() == '#') line.remove_suffix(1);
                line = trim_view(line);
                heading = true;
            }
        }
        if (line.size() >= 2 && (line[0] == '-' || line[0] == '*' || line[0] == '+') && line[1] == ' ') {
            line = trim_view(line.substr(2));
        }

        std::string stripped;
        if (line.find('|') != std::string_view::npos && (line.front() == '|' || line.back() == '|')) {
            // Table row: cells become comma separated.
            std::string cells;
            size_t start = 0;
            while (start <= line.size()) {
                size_t bar = line.find('|', start);
                if (bar == std::string_view::npos) bar = line.size();
                const std::string cell = strip_inline(trim_view(line.substr(start, bar - start)));
                if (!cell.empty()) {
                    if (!cells.empty()) cells += ", ";
                    cells += cell;
                }
                start = bar + 1;
            }
            stripped = cells;
        } else {
            stripped = strip_inline(line);
        }
        const std::string_view trimmed = trim_view(stripped);
        if (trimmed.empty()) {
            out.push_back('\n');
            continue;
        }
        out += trimmed;
        if (heading && !ends_with_terminal(trimmed)) out.push_back('.');
        out.push_back('\n');
    }
    while (!out.empty() && out.back() == '\n') out.pop_back();
    return out;
}

// ---------------------------------------------------------------------------
// Segmentation
// ---------------------------------------------------------------------------

namespace {

struct Cp {
    char32_t code;
    uint32_t byte_offset;
};

struct Sentence {
    size_t begin = 0;  // code-point indices, [begin, end)
    size_t end = 0;
    bool needs_period = false;  // ended by a line break without terminal punctuation
};

bool is_terminator(char32_t cp) noexcept {
    return cp == U'!' || cp == U'?' || cp == 0x2026 || cp == 0x3002 || cp == 0xFF01 || cp == 0xFF1F ||
           cp == 0x061F || cp == 0x0964 || cp == 0x203C || cp == 0x2047 || cp == 0x2048 || cp == 0x2049;
}

bool is_wide_terminator(char32_t cp) noexcept {
    return cp == 0x3002 || cp == 0xFF01 || cp == 0xFF1F;
}

bool is_closer(char32_t cp) noexcept {
    return cp == U'"' || cp == U'\'' || cp == U')' || cp == U']' || cp == U'}' || cp == 0x00BB ||
           cp == 0x201D || cp == 0x2019 || cp == 0x300D || cp == 0x300F || cp == 0xFF09;
}

bool is_strong_clause_mark(char32_t cp) noexcept {
    return cp == U';' || cp == U':' || cp == 0x2014 || cp == 0x2013 || cp == 0xFF1B || cp == 0xFF1A;
}

bool is_weak_clause_mark(char32_t cp) noexcept { return cp == U',' || cp == 0xFF0C || cp == 0x3001; }

bool is_wide_clause_mark(char32_t cp) noexcept {
    return cp == 0xFF1B || cp == 0xFF1A || cp == 0xFF0C || cp == 0x3001;
}

bool is_terminal_punct(char32_t cp) noexcept {
    return cp == U'.' || cp == U':' || cp == U';' || cp == U',' || is_terminator(cp);
}

constexpr std::array<std::u32string_view, 44> kAbbreviations = {
    U"mr", U"mrs", U"ms", U"dr", U"dra", U"prof", U"sr", U"sra", U"srta", U"st", U"vs", U"jr",
    U"e.g", U"i.e", U"p.ej", U"ej", U"no", U"núm", U"num", U"pág", U"pag", U"fig", U"vol", U"ud",
    U"uds", U"av", U"avda", U"inc", U"ltd", U"co", U"approx", U"aprox", U"tel", U"ee", U"uu",
    U"dña", U"mme", U"mlle", U"cf", U"ca", U"art", U"cap", U"ed", U"op",
};

// True when the period at index `dot` is part of an abbreviation or an initial.
bool period_is_abbreviation(const std::vector<Cp> & cps, size_t sentence_begin, size_t dot) {
    size_t start = dot;
    while (start > sentence_begin) {
        const char32_t prev = cps[start - 1].code;
        if (is_letter(prev) || prev == U'.') --start;
        else break;
    }
    while (start < dot && cps[start].code == U'.') ++start;
    if (start == dot) return false;
    if (dot - start == 1 && is_upper(cps[start].code)) return true;  // an initial: "J."
    std::u32string token;
    for (size_t i = start; i < dot; ++i) token.push_back(ascii_lower(cps[i].code));
    return std::find(kAbbreviations.begin(), kAbbreviations.end(), std::u32string_view(token)) != kAbbreviations.end();
}

bool line_starts_with_bullet(const std::vector<Cp> & cps, size_t i) {
    while (i < cps.size() && (cps[i].code == U' ' || cps[i].code == U'\t')) ++i;
    if (i >= cps.size()) return false;
    const char32_t cp = cps[i].code;
    if (cp == U'-' || cp == U'*' || cp == U'+' || cp == 0x2022 || cp == 0x2013 || cp == 0x2014 || cp == 0x25CF) {
        return i + 1 < cps.size() && is_space(cps[i + 1].code);
    }
    size_t j = i;
    while (j < cps.size() && is_digit(cps[j].code)) ++j;
    return j > i && j - i <= 3 && j + 1 < cps.size() && (cps[j].code == U'.' || cps[j].code == U')') &&
           is_space(cps[j + 1].code);
}

std::vector<Sentence> split_sentences(const std::vector<Cp> & cps) {
    constexpr size_t kShortLine = 60;
    std::vector<Sentence> sentences;
    const size_t n = cps.size();
    size_t begin = 0;
    size_t line_start = 0;

    const auto emit = [&](size_t end, bool needs_period) {
        size_t b = begin;
        while (b < end && is_space(cps[b].code)) ++b;
        size_t e = end;
        while (e > b && is_space(cps[e - 1].code)) --e;
        if (e > b) sentences.push_back({b, e, needs_period});
        begin = end;
    };

    for (size_t i = 0; i < n;) {
        const char32_t cp = cps[i].code;

        if (cp == U'\n') {
            size_t j = i;
            size_t newlines = 0;
            while (j < n && is_space(cps[j].code)) {
                if (cps[j].code == U'\n') ++newlines;
                ++j;
            }
            size_t last = i;
            while (last > begin && is_space(cps[last - 1].code)) --last;
            const bool has_content = last > begin;
            const bool terminal = has_content && (is_terminal_punct(cps[last - 1].code) || is_closer(cps[last - 1].code));
            const bool hard = newlines >= 2 || terminal || (i - line_start) < kShortLine || line_starts_with_bullet(cps, j);
            if (hard && has_content) emit(i, !terminal);
            else if (hard) begin = j;
            line_start = j;
            i = j;
            continue;
        }

        bool boundary = false;
        size_t after = i + 1;
        if (cp == U'.' || is_terminator(cp)) {
            // A run such as "?!", "..." or "…" counts as one mark.
            bool only_dots = true;
            while (after < n && (cps[after].code == U'.' || is_terminator(cps[after].code))) ++after;
            for (size_t k = i; k < after; ++k) only_dots = only_dots && (cps[k].code == U'.' || cps[k].code == 0x2026);
            const size_t run_end = after;
            while (after < n && is_closer(cps[after].code)) ++after;
            const bool at_end = after >= n;
            const bool followed_by_space = !at_end && is_space(cps[after].code);
            // What follows on the same line, for the lowercase-continuation rule.
            const auto continues_in_lowercase = [&] {
                size_t next = after;
                while (next < n && is_space(cps[next].code) && cps[next].code != U'\n') ++next;
                return next < n && is_lower(cps[next].code);
            };
            if (at_end) {
                boundary = true;
            } else if (cp == U'.' && run_end == i + 1) {
                // A single period: guard decimals ("3.5"), abbreviations and lowercase continuations.
                boundary = followed_by_space && !period_is_abbreviation(cps, begin, i) && !continues_in_lowercase();
            } else if (only_dots) {
                // An ellipsis mid-sentence ("well… maybe") is a pause, not an ending.
                boundary = followed_by_space && !continues_in_lowercase();
            } else {
                boundary = followed_by_space || is_wide_terminator(cp);
            }
        }
        if (boundary) {
            emit(after, false);
            i = after;
        } else {
            ++i;
        }
    }
    emit(n, false);
    return sentences;
}

// How much speech one code point stands for, in units of "one ordinary letter". A chunk budget
// counted in plain characters lets "1999 1999 1999 ..." through as if it were short, when it is
// spoken as several times as many sounds: models with a fixed input size reject such a chunk, and
// even when they accept it the listener waits far longer for it. The weights are deliberately
// rough and on the generous side; they only decide where chunks end.
uint32_t speech_cost(char32_t cp) noexcept {
    if (is_digit(cp)) return 6;  // "7" -> "seven"; long numbers also add "hundred", "thousand", ...
    switch (cp) {
        // Read out as a word.
        case U'$': case U'%': case U'&': case U'@': case U'+': case U'=': case U'#':
        case 0x20AC: case 0x00A3: case 0x00A5: case 0x00B0: case 0x00A7: case 0x00A9: case 0x00AE:
        case 0x00B1: case 0x00D7: case 0x00F7: case 0x2030: case 0x2122:
            return 8;
        // Read out when they appear inside paths, addresses and code.
        case U'/': case U'\\': case U'_': case U'*': case U'^': case U'~': case U'|': case U'<': case U'>':
            return 5;
        default: break;
    }
    // Emoji and pictographs are spoken by name ("smiling face with ...") where the voice knows them.
    if ((cp >= 0x1F000 && cp <= 0x1FAFF) || (cp >= 0x2600 && cp <= 0x27BF)) return 10;
    return 1;
}

// Picks where to cut a sentence that does not fit: the last strong clause mark inside the budget,
// then the last weak one. Failing those, the first clause mark beyond the budget and inside
// `reach`, or the end of the sentence when that is inside it: the segment comes out longer than
// was budgeted, and the wait that may cost falls where the text pauses. Only then the last
// whitespace inside the budget, and the budget itself. `cost` holds the running speech cost:
// cost[i] is the cost of everything before code point i. Returns `end` for "do not cut".
size_t find_cut(const std::vector<Cp> & cps, const std::vector<uint32_t> & cost, size_t begin, size_t end, size_t budget,
                size_t reach, Break & kind) {
    // The furthest cut that still fits. Always at least one code point, so the caller advances.
    const auto furthest = [&](size_t within) {
        const auto over = std::upper_bound(cost.begin() + static_cast<std::ptrdiff_t>(begin) + 1,
                                           cost.begin() + static_cast<std::ptrdiff_t>(end) + 1,
                                           cost[begin] + static_cast<uint32_t>(std::min<size_t>(within, UINT32_MAX / 2)));
        return std::clamp<size_t>(static_cast<size_t>(over - cost.begin()) - 1, begin + 1, end);
    };
    const auto clause_mark = [&](size_t i, bool & is_strong) {
        const char32_t cp = cps[i].code;
        const bool wide = is_wide_clause_mark(cp);
        const bool spaced = i + 1 < end && is_space(cps[i + 1].code);
        is_strong = is_strong_clause_mark(cp);
        return (is_strong || is_weak_clause_mark(cp)) && (wide || spaced);
    };
    const size_t limit = furthest(budget);
    // Do not cut in the first third: a tiny leading chunk helps nobody.
    size_t floor = begin + 1;
    while (floor < limit && cost[floor] - cost[begin] < budget / 3) ++floor;
    size_t strong = 0, weak = 0, space = 0;
    for (size_t i = floor; i < limit; ++i) {
        bool is_strong = false;
        if (clause_mark(i, is_strong)) (is_strong ? strong : weak) = i + 1;
        else if (is_space(cps[i].code)) space = i;
    }
    kind = Break::Clause;
    if (strong) return strong;
    if (weak) return weak;
    if (reach > budget) {
        const size_t far = furthest(reach);
        for (size_t i = limit; i < far; ++i) {
            bool is_strong = false;
            if (clause_mark(i, is_strong)) return i + 1;
        }
        if (far >= end) return end;
    }
    kind = Break::Word;
    if (space) return space;
    return limit;
}

}  // namespace

std::vector<Segment> segment_text(std::string_view text, const SegmenterOptions & options) {
    std::vector<Cp> cps;
    cps.reserve(text.size());
    for (size_t pos = 0; pos < text.size();) {
        char32_t cp = 0;
        const size_t length = decode_utf8(text, pos, cp);
        cps.push_back({cp, static_cast<uint32_t>(pos)});
        pos += length;
    }
    const auto byte_at = [&](size_t index) { return index < cps.size() ? size_t{cps[index].byte_offset} : text.size(); };
    std::vector<uint32_t> cost(cps.size() + 1, 0);
    for (size_t i = 0; i < cps.size(); ++i) cost[i + 1] = cost[i] + speech_cost(cps[i].code);
    const auto cost_of = [&](size_t begin, size_t end) { return size_t{cost[end]} - cost[begin]; };

    const size_t max_budget = std::max<size_t>(options.max_chunk_chars, 8);
    const size_t first_budget = std::clamp<size_t>(options.first_chunk_chars, 8, max_budget);
    // Segment n has to be synthesized while segments 1..n-1 play. With the engine producing audio
    // 1/rtf times faster than it plays, the first segment already out when playback starts, and
    // every call costing `overhead` on top of its text, that holds as long as
    //     cost(n) <= cost(1) + (1/rtf - 1) * cost(1..n-1) - (n - 1) * overhead.
    const double expected = std::isfinite(options.expected_rtf) && options.expected_rtf > 0 ? options.expected_rtf : 0.5;
    // An engine that is not ahead of the playback has no such budget: whatever the segments are,
    // the listener waits between them. The waits are then put at the ends of the sentences.
    const bool keeps_up = expected < kKeepsUpRtf;
    const double rtf = std::clamp(expected, 0.05, kKeepsUpRtf);
    const double growth = 1.0 / rtf - 1.0;
    const double overhead = std::isfinite(options.call_overhead_chars) ? std::clamp(options.call_overhead_chars, 0.0, 1000.0) : 0.0;
    // Below this a budget would join no two sentences at all; a slow engine then pauses
    // between segments instead.
    const size_t floor_budget = std::max<size_t>(first_budget / 2, 8);

    std::vector<Segment> segments;
    size_t budget = first_budget;
    size_t first_cost = 0, total_cost = 0;
    size_t chunk_begin = 0, chunk_end = 0;
    std::string chunk_text;

    const auto flush = [&](Break ends_at) {
        if (chunk_end > chunk_begin && !chunk_text.empty()) {
            const size_t spent = cost_of(chunk_begin, chunk_end);
            if (segments.empty()) first_cost = spent;
            total_cost += spent;
            Segment segment;
            segment.offset = byte_at(chunk_begin);
            segment.length = byte_at(chunk_end) - segment.offset;
            segment.text = std::move(chunk_text);
            segment.cost = spent;
            segment.ends_at = ends_at;
            segments.push_back(std::move(segment));
            const double next = static_cast<double>(first_cost) + growth * static_cast<double>(total_cost) -
                                overhead * static_cast<double>(segments.size());
            budget = !keeps_up                                   ? floor_budget
                     : next >= static_cast<double>(max_budget)   ? max_budget
                     : next <= static_cast<double>(floor_budget) ? floor_budget
                                                                 : static_cast<size_t>(next);
        }
        chunk_text.clear();
        chunk_begin = chunk_end = 0;
    };
    const auto append = [&](size_t begin, size_t end, bool needs_period) {
        std::string piece = normalize_for_speech(text.substr(byte_at(begin), byte_at(end) - byte_at(begin)));
        if (piece.empty()) return;
        if (needs_period) piece.push_back('.');
        if (chunk_text.empty()) chunk_begin = begin;
        else chunk_text.push_back(' ');
        chunk_text += piece;
        chunk_end = end;
    };

    for (const Sentence & sentence : split_sentences(cps)) {
        const size_t length = cost_of(sentence.begin, sentence.end);
        const size_t pending = chunk_end > chunk_begin ? cost_of(chunk_begin, sentence.end) : length;
        // The opening segment is not filled up: once it holds a sentence's worth it goes out.
        const bool quick_start = segments.empty() && options.quick_start_chars > 0 && chunk_end > chunk_begin &&
                                 cost_of(chunk_begin, chunk_end) >= options.quick_start_chars;
        if (!chunk_text.empty() && pending <= budget && !quick_start) {
            append(sentence.begin, sentence.end, sentence.needs_period);
            continue;
        }
        flush(Break::Sentence);
        size_t begin = sentence.begin;
        for (;;) {
            // What an engine that keeps up is given to finish a sentence: a quarter over the
            // budget without a cut, and twice the budget, or twice the first one when the budget
            // has shrunk below it, to get to a mark of punctuation. One that does not keep up
            // gets all a segment may hold, save for the opening one, which is still cut at a
            // comma so that there is something to listen to sooner.
            const bool whole_sentences = !keeps_up && !segments.empty();
            const size_t within = whole_sentences ? max_budget : budget;
            const size_t slack = whole_sentences ? max_budget : std::min(max_budget, budget + budget / 4);
            const size_t reach = keeps_up ? std::min(max_budget, 2 * std::max(budget, first_budget)) : max_budget;
            if (cost_of(begin, sentence.end) <= slack) break;
            Break kind = Break::Word;
            const size_t cut = find_cut(cps, cost, begin, sentence.end, within, reach, kind);
            if (cut >= sentence.end) break;
            append(begin, cut, false);
            flush(kind);
            begin = cut;
            while (begin < sentence.end && is_space(cps[begin].code)) ++begin;
        }
        if (begin < sentence.end) append(begin, sentence.end, sentence.needs_period);
    }
    flush(Break::Sentence);
    return segments;
}

bool split_in_two(std::string_view text, std::string & first, std::string & second) {
    std::vector<Cp> cps;
    cps.reserve(text.size());
    for (size_t pos = 0; pos < text.size();) {
        char32_t cp = 0;
        const size_t length = decode_utf8(text, pos, cp);
        cps.push_back({cp, static_cast<uint32_t>(pos)});
        pos += length;
    }
    if (cps.size() < 8) return false;

    // The whitespace nearest the middle, looking no further than a quarter of the text either way.
    const size_t middle = cps.size() / 2;
    size_t cut = middle;
    for (size_t distance = 0; distance <= cps.size() / 4; ++distance) {
        if (is_space(cps[middle + distance].code)) {
            cut = middle + distance;
            break;
        }
        if (is_space(cps[middle - distance].code)) {
            cut = middle - distance;
            break;
        }
    }
    first = normalize_for_speech(text.substr(0, cps[cut].byte_offset));
    second = normalize_for_speech(text.substr(cps[cut].byte_offset));
    return !first.empty() && !second.empty();
}

}  // namespace utts::text
