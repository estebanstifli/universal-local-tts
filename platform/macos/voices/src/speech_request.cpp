#include "speech_request.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>

#include "markup.h"

namespace utts::macvoices {

namespace {

constexpr unsigned kLongestSilenceMs = 10000;

bool only_space(const std::string & text) {
    for (const char c : text) {
        if (!std::isspace(static_cast<unsigned char>(c))) return false;
    }
    return true;
}

std::string lower_trimmed(std::string_view value) {
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front()))) value.remove_prefix(1);
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) value.remove_suffix(1);
    std::string out(value);
    for (char & c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

// A number at the start of `text`, and what follows it. False when there is none.
bool leading_number(const std::string & text, double & number, std::string & rest) {
    const char * const begin = text.c_str();
    char * end = nullptr;
    number = std::strtod(begin, &end);
    if (end == begin || !std::isfinite(number)) return false;
    rest = lower_trimmed(end);
    return true;
}

// The silence a <break> asks for, in milliseconds.
unsigned break_ms(std::string_view tag) {
    const std::string time = lower_trimmed(markup::attribute(tag, "time"));
    if (!time.empty()) {
        double number = 0;
        std::string unit;
        if (!leading_number(time, number, unit) || number <= 0) return 0;
        const double ms = unit == "s" ? number * 1000.0 : number;  // "ms", or nothing
        return static_cast<unsigned>(std::min(ms, static_cast<double>(kLongestSilenceMs)));
    }
    const std::string strength = lower_trimmed(markup::attribute(tag, "strength"));
    if (strength == "none" || strength == "x-weak") return 0;
    if (strength == "weak") return 200;
    if (strength == "strong") return 700;
    if (strength == "x-strong") return 1000;
    return 400;  // "medium", which is also what a bare <break/> means
}

struct Level {
    std::string tag;  // the tag that opened it
    float speed = 1.0f;
    float volume = 1.0f;
    bool skip = false;   // its content is not spoken
    bool spell = false;  // its content is spoken character by character
};

// One character of UTF-8 text starting at `at`: how many bytes it takes.
size_t utf8_length(std::string_view text, size_t at) {
    const unsigned char lead = static_cast<unsigned char>(text[at]);
    size_t length = lead < 0x80 ? 1 : (lead >> 5) == 0x6 ? 2 : (lead >> 4) == 0xE ? 3 : (lead >> 3) == 0x1E ? 4 : 1;
    length = std::min(length, text.size() - at);
    for (size_t i = 1; i < length; ++i) {
        if ((static_cast<unsigned char>(text[at + i]) & 0xC0) != 0x80) return i;
    }
    return length;
}

}  // namespace

float apply_rate(std::string_view value, float current) {
    const std::string text = lower_trimmed(value);
    double factor = 1.0;
    if (text.empty() || text == "medium" || text == "default") factor = 1.0;
    else if (text == "x-slow") factor = 0.5;
    else if (text == "slow") factor = 0.75;
    else if (text == "fast") factor = 1.5;
    else if (text == "x-fast") factor = 2.0;
    else {
        double number = 0;
        std::string unit;
        if (!leading_number(text, number, unit)) return current;
        const bool change = text[0] == '+' || text[0] == '-';
        if (unit == "%") factor = change ? 1.0 + number / 100.0 : number / 100.0;
        else if (unit.empty() && !change) factor = number;
        else return current;
        if (factor <= 0) return current;
    }
    return std::clamp(static_cast<float>(current * factor), 0.25f, 4.0f);
}

float apply_volume(std::string_view value, float current) {
    const std::string text = lower_trimmed(value);
    double factor = 1.0;
    if (text.empty() || text == "medium" || text == "default") factor = 1.0;
    else if (text == "silent") factor = 0.0;
    else if (text == "x-soft") factor = 0.25;
    else if (text == "soft") factor = 0.5;
    else if (text == "loud") factor = 1.5;
    else if (text == "x-loud") factor = 2.0;
    else {
        double number = 0;
        std::string unit;
        if (!leading_number(text, number, unit)) return current;
        const bool change = text[0] == '+' || text[0] == '-';
        if (unit == "db") factor = std::pow(10.0, number / 20.0);
        else if (unit == "%") factor = change ? 1.0 + number / 100.0 : number / 100.0;
        else if (unit.empty() && !change) factor = number / 100.0;  // 0 to 100, 100 being the voice's own
        else return current;
        if (factor < 0) return current;
    }
    return std::clamp(static_cast<float>(current * factor), 0.0f, 2.0f);
}

std::vector<Step> plan_speech(std::string_view ssml) {
    std::vector<Step> steps;
    std::vector<Level> levels{Level{}};
    std::string text;
    const auto flush = [&] {
        if (!only_space(text)) {
            Step step;
            step.text = text;
            step.speed = levels.back().speed;
            step.volume = levels.back().volume;
            // The same speed and volume as the step before: one request, whole sentences.
            if (!steps.empty() && steps.back().kind == Step::Kind::Speak && steps.back().speed == step.speed &&
                steps.back().volume == step.volume) {
                steps.back().text += text;
            } else {
                steps.push_back(std::move(step));
            }
        }
        text.clear();
    };
    const auto add_text = [&](std::string_view piece) {
        const Level & level = levels.back();
        if (level.skip) return;
        if (!level.spell) {
            text += piece;
            return;
        }
        for (size_t i = 0; i < piece.size();) {
            const size_t length = utf8_length(piece, i);
            if (!std::isspace(static_cast<unsigned char>(piece[i]))) {
                text += piece.substr(i, length);
                text += ", ";
            }
            i += length;
        }
    };

    for (size_t i = 0; i < ssml.size();) {
        const char c = ssml[i];
        if (c == '<') {
            if (ssml.compare(i, 9, "<![CDATA[") == 0) {
                const size_t end = ssml.find("]]>", i + 9);
                const size_t stop = end == std::string_view::npos ? ssml.size() : end;
                add_text(ssml.substr(i + 9, stop - i - 9));
                i = end == std::string_view::npos ? ssml.size() : end + 3;
                continue;
            }
            if (ssml.compare(i, 4, "<!--") == 0) {
                const size_t end = ssml.find("-->", i + 4);
                i = end == std::string_view::npos ? ssml.size() : end + 3;
                continue;
            }
            const size_t close = ssml.find('>', i);
            if (close == std::string_view::npos) {
                // Not a tag after all: text that was not escaped.
                add_text(ssml.substr(i, 1));
                ++i;
                continue;
            }
            std::string_view tag = ssml.substr(i + 1, close - i - 1);
            i = close + 1;
            if (tag.empty() || tag.front() == '?' || tag.front() == '!') continue;
            const bool closing = tag.front() == '/';
            if (closing) tag.remove_prefix(1);
            const bool empty = !tag.empty() && tag.back() == '/';
            if (empty) tag.remove_suffix(1);
            size_t name_end = 0;
            while (name_end < tag.size() && !std::isspace(static_cast<unsigned char>(tag[name_end]))) ++name_end;
            std::string name = lower_trimmed(tag.substr(0, name_end));
            // A prefix of a namespace says nothing here.
            if (const size_t colon = name.rfind(':'); colon != std::string::npos) name.erase(0, colon + 1);
            const std::string_view attributes = tag.substr(name_end);

            if (closing) {
                // The level this tag opened ends, and with it the ones left open inside it.
                for (size_t level = levels.size(); level-- > 1;) {
                    if (levels[level].tag != name) continue;
                    const bool changes = levels[level - 1].speed != levels.back().speed || levels[level - 1].volume != levels.back().volume;
                    if (changes) flush();
                    levels.resize(level);
                    break;
                }
                if (name == "p" || name == "s") add_text(" ");
                continue;
            }
            if (name == "break") {
                if (levels.back().skip) continue;
                const unsigned ms = break_ms(attributes);
                if (ms == 0) {
                    add_text(" ");
                    continue;
                }
                flush();
                if (!steps.empty() && steps.back().kind == Step::Kind::Silence) {
                    steps.back().silence_ms = std::min(steps.back().silence_ms + ms, kLongestSilenceMs);
                } else {
                    Step silence;
                    silence.kind = Step::Kind::Silence;
                    silence.silence_ms = ms;
                    steps.push_back(silence);
                }
                continue;
            }
            Level level = levels.back();
            level.tag = name;
            if (name == "prosody") {
                level.speed = apply_rate(markup::attribute(attributes, "rate"), level.speed);
                level.volume = apply_volume(markup::attribute(attributes, "volume"), level.volume);
            } else if (name == "sub") {
                // What is said in place of the content.
                add_text(markup::attribute(attributes, "alias"));
                level.skip = true;
            } else if (name == "desc" || name == "metadata" || name == "lexicon" || name == "meta") {
                level.skip = true;
            } else if (name == "say-as") {
                const std::string as = lower_trimmed(markup::attribute(attributes, "interpret-as"));
                level.spell = as == "characters" || as == "spell-out" || as == "verbatim";
            } else if (name == "p" || name == "s") {
                add_text(" ");
            }
            if (empty) continue;
            if (level.speed != levels.back().speed || level.volume != levels.back().volume) flush();
            levels.push_back(std::move(level));
            continue;
        }
        if (c == '&') {
            std::string decoded;
            const size_t taken = markup::decode_entity(ssml, i, decoded);
            if (taken != 0) {
                add_text(decoded);
                i += taken;
                continue;
            }
        }
        // A run of plain text, up to the next tag or entity.
        size_t end = i + 1;
        while (end < ssml.size() && ssml[end] != '<' && ssml[end] != '&') ++end;
        add_text(ssml.substr(i, end - i));
        i = end;
    }
    flush();
    return steps;
}

}  // namespace utts::macvoices
