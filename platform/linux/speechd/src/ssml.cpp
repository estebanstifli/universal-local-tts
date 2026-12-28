#include "ssml.h"

#include <cctype>
#include <cstdint>

namespace utts::speechd {

namespace {

void append_utf8(std::string & out, uint32_t code) {
    if (code == 0 || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) return;
    if (code < 0x80) {
        out += static_cast<char>(code);
    } else if (code < 0x800) {
        out += static_cast<char>(0xC0 | (code >> 6));
        out += static_cast<char>(0x80 | (code & 0x3F));
    } else if (code < 0x10000) {
        out += static_cast<char>(0xE0 | (code >> 12));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (code >> 18));
        out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
    }
}

// Decodes the entity that starts at `at` (an '&'). Returns how many characters it took, or 0
// when what follows is not an entity, in which case the '&' is text.
size_t decode_entity(std::string_view text, size_t at, std::string & out) {
    const size_t end = text.find(';', at);
    if (end == std::string_view::npos || end - at > 10 || end - at < 2) return 0;
    const std::string_view name = text.substr(at + 1, end - at - 1);
    if (name == "lt") out += '<';
    else if (name == "gt") out += '>';
    else if (name == "amp") out += '&';
    else if (name == "quot") out += '"';
    else if (name == "apos") out += '\'';
    else if (name[0] == '#') {
        const bool hex = name.size() > 1 && (name[1] == 'x' || name[1] == 'X');
        const std::string_view digits = name.substr(hex ? 2 : 1);
        if (digits.empty()) return 0;
        uint32_t code = 0;
        for (const char c : digits) {
            const int value = std::isdigit(static_cast<unsigned char>(c)) ? c - '0'
                              : hex && std::isxdigit(static_cast<unsigned char>(c)) ? std::tolower(static_cast<unsigned char>(c)) - 'a' + 10
                              : -1;
            if (value < 0) return 0;
            code = code * (hex ? 16 : 10) + static_cast<uint32_t>(value);
            if (code > 0x10FFFF) return 0;
        }
        append_utf8(out, code);
    } else {
        return 0;
    }
    return end - at + 1;
}

bool only_space(const std::string & text) {
    for (const char c : text) {
        if (!std::isspace(static_cast<unsigned char>(c))) return false;
    }
    return true;
}

// The value of the attribute `name` in the inside of a tag.
std::string attribute(std::string_view tag, std::string_view name) {
    size_t at = 0;
    while ((at = tag.find(name, at)) != std::string_view::npos) {
        size_t after = at + name.size();
        const bool starts_word = at == 0 || std::isspace(static_cast<unsigned char>(tag[at - 1]));
        while (after < tag.size() && std::isspace(static_cast<unsigned char>(tag[after]))) ++after;
        if (starts_word && after < tag.size() && tag[after] == '=') {
            ++after;
            while (after < tag.size() && std::isspace(static_cast<unsigned char>(tag[after]))) ++after;
            if (after < tag.size() && (tag[after] == '"' || tag[after] == '\'')) {
                const char quote = tag[after];
                const size_t close = tag.find(quote, after + 1);
                if (close == std::string_view::npos) return {};
                std::string value;
                const std::string_view raw = tag.substr(after + 1, close - after - 1);
                for (size_t i = 0; i < raw.size();) {
                    const size_t taken = raw[i] == '&' ? decode_entity(raw, i, value) : 0;
                    if (taken == 0) value += raw[i++];
                    else i += taken;
                }
                return value;
            }
        }
        at += name.size();
    }
    return {};
}

}  // namespace

std::vector<Step> parse_ssml(std::string_view ssml) {
    std::vector<Step> steps;
    std::string text;
    const auto flush = [&] {
        if (!only_space(text)) steps.push_back({Step::Kind::Text, text});
        text.clear();
    };
    for (size_t i = 0; i < ssml.size();) {
        const char c = ssml[i];
        if (c == '<') {
            const size_t close = ssml.find('>', i);
            if (close == std::string_view::npos) {
                // Not a tag after all: a message that was not escaped.
                text += c;
                ++i;
                continue;
            }
            std::string_view tag = ssml.substr(i + 1, close - i - 1);
            i = close + 1;
            if (tag.rfind("!--", 0) == 0 || tag.rfind("?", 0) == 0) continue;
            size_t name_end = 0;
            while (name_end < tag.size() && !std::isspace(static_cast<unsigned char>(tag[name_end])) && tag[name_end] != '/') ++name_end;
            const std::string_view name = tag.substr(0, name_end);
            if (name == "mark") {
                const std::string mark = attribute(tag.substr(name_end), "name");
                flush();
                if (!mark.empty()) steps.push_back({Step::Kind::Mark, mark});
            } else if (name == "break" || name == "p" || name == "/p" || name == "s" || name == "/s") {
                // Where the markup separates, so does the text.
                text += ' ';
            }
            continue;
        }
        if (c == '&') {
            const size_t taken = decode_entity(ssml, i, text);
            if (taken != 0) {
                i += taken;
                continue;
            }
        }
        text += c;
        ++i;
    }
    flush();
    return steps;
}

std::string plain_text(std::string_view ssml) {
    std::string text;
    for (const Step & step : parse_ssml(ssml)) {
        if (step.kind != Step::Kind::Text) continue;
        if (!text.empty()) text += ' ';
        text += step.text;
    }
    return text;
}

}  // namespace utts::speechd
