#include "ssml.h"

#include <cctype>

#include "markup.h"

namespace utts::speechd {

namespace {

using markup::attribute;
using markup::decode_entity;

bool only_space(const std::string & text) {
    for (const char c : text) {
        if (!std::isspace(static_cast<unsigned char>(c))) return false;
    }
    return true;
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
