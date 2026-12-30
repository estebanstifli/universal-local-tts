#include "utts/core/models/voice_store.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <sstream>

#include "utts/core/audio/pcm.h"
#include "utts/core/error.h"
#include "utts/core/log.h"
#include "utts/core/platform/platform.h"

namespace utts {

using nlohmann::json;

namespace {

std::string read_text_file(const std::filesystem::path & path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return {};
    std::ostringstream buffer;
    buffer << file.rdbuf();
    std::string text = buffer.str();
    if (text.rfind("\xEF\xBB\xBF", 0) == 0) text.erase(0, 3);
    return text;
}

std::string trimmed(std::string text) {
    const auto blank = [](unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!text.empty() && blank(static_cast<unsigned char>(text.back()))) text.pop_back();
    size_t start = 0;
    while (start < text.size() && blank(static_cast<unsigned char>(text[start]))) ++start;
    return text.substr(start);
}

// A voice is asked for by its name, alone or after a language ("es-anna") or a model
// ("model/anna"), and "+" and "(" make a blend of voices: a name with those in it could not be
// asked for.
bool usable_name(const std::string & name) {
    return !name.empty() && name.find_first_of("/+()|\\") == std::string::npos && name.front() != '.';
}

// The name of a recording that is being added: one that can be asked for, and that a folder
// holds on every system.
bool writable_name(const std::string & name) {
    if (!usable_name(name) || name.back() == '.' || name.front() == ' ' || name.back() == ' ') return false;
    for (const char c : name) {
        if (static_cast<unsigned char>(c) < 0x20) return false;
    }
    return name.find_first_of(":*?\"<>") == std::string::npos;
}

// One line of text: what is said in a recording has no line breaks in prompt_text.
std::string one_line(std::string text) {
    for (char & c : text) {
        if (c == '\r' || c == '\n' || c == '\t') c = ' ';
    }
    return trimmed(std::move(text));
}

// The lines of a folder's prompt_text, in the order they are in, without the one of `id`.
std::vector<std::string> other_lines(const std::filesystem::path & folder, const std::string & id) {
    std::vector<std::string> kept;
    std::istringstream lines(read_text_file(folder / "prompt_text"));
    for (std::string line; std::getline(lines, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t bar = line.find('|');
        if (bar != std::string::npos && trimmed(line.substr(0, bar)) == id) continue;
        if (!trimmed(line).empty()) kept.push_back(line);
    }
    return kept;
}

// Replaces a file in one step, so that the service never reads half of it.
void replace_file(const std::filesystem::path & file, const std::string & bytes) {
    std::filesystem::path part = file;
    part += ".part";
    {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        if (!out) throw Error(ErrorCode::IoError, "cannot write " + platform::utf8_from_path(part));
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        out.flush();
        if (!out) throw Error(ErrorCode::IoError, "cannot write " + platform::utf8_from_path(part));
    }
    std::error_code ec;
    std::filesystem::rename(part, file, ec);
    if (ec) {
        std::error_code ignored;
        std::filesystem::remove(part, ignored);
        throw Error(ErrorCode::IoError, "cannot replace " + platform::utf8_from_path(file) + ": " + ec.message());
    }
}

void write_lines(const std::filesystem::path & folder, const std::vector<std::string> & lines) {
    const std::filesystem::path file = folder / "prompt_text";
    if (lines.empty()) {
        std::error_code ec;
        std::filesystem::remove(file, ec);
        return;
    }
    std::string text;
    for (const std::string & line : lines) text += line + "\n";
    replace_file(file, text);
}

std::string lower_extension(const std::filesystem::path & path) {
    std::string extension = platform::utf8_from_path(path.extension());
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return extension;
}

}  // namespace

std::vector<ReferenceVoice> read_voice_folder(const std::filesystem::path & folder, bool shipped) {
    std::vector<ReferenceVoice> voices;
    std::error_code ec;
    if (folder.empty() || !std::filesystem::is_directory(folder, ec)) return voices;

    std::map<std::string, std::string> words;
    std::istringstream lines(read_text_file(folder / "prompt_text"));
    for (std::string line; std::getline(lines, line);) {
        const size_t bar = line.find('|');
        if (bar == std::string::npos) continue;
        const std::string name = trimmed(line.substr(0, bar));
        if (!name.empty()) words[name] = trimmed(line.substr(bar + 1));
    }

    for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec) || lower_extension(it->path()) != ".wav") continue;
        ReferenceVoice voice;
        voice.id = platform::utf8_from_path(it->path().stem());
        if (!usable_name(voice.id)) {
            log::warn("the recording '", platform::utf8_from_path(it->path().filename()), "' is not used: a voice cannot be called that");
            continue;
        }
        voice.name = voice.id;
        voice.audio = it->path();
        voice.shipped = shipped;
        if (const auto said = words.find(voice.id); said != words.end()) voice.text = said->second;
        std::filesystem::path about = it->path();
        about.replace_extension(".json");
        if (const std::string text = read_text_file(about); !text.empty()) {
            const json node = json::parse(text, nullptr, false, true);
            if (node.is_object()) {
                const auto field = [&](const char * key, std::string & into) {
                    if (const auto found = node.find(key); found != node.end() && found->is_string()) into = found->get<std::string>();
                };
                field("name", voice.name);
                field("language", voice.language);
                field("gender", voice.gender);
                if (voice.name.empty()) voice.name = voice.id;
            }
        }
        voices.push_back(std::move(voice));
    }
    std::sort(voices.begin(), voices.end(), [](const ReferenceVoice & a, const ReferenceVoice & b) { return a.id < b.id; });
    return voices;
}

std::vector<ReferenceVoice> read_voice_store(const std::filesystem::path & users, const std::filesystem::path & shipped) {
    std::vector<ReferenceVoice> voices = read_voice_folder(users, false);
    for (ReferenceVoice & voice : read_voice_folder(shipped, true)) {
        const bool taken = std::any_of(voices.begin(), voices.end(), [&](const ReferenceVoice & own) { return own.id == voice.id; });
        if (!taken) voices.push_back(std::move(voice));
    }
    return voices;
}

bool usable_voice_id(const std::string & id) { return writable_name(id); }

ReferenceVoice add_voice(const std::filesystem::path & folder, const NewVoice & voice, int sample_rate, int channels,
                         std::span<const int16_t> samples) {
    if (!writable_name(voice.id)) throw Error(ErrorCode::InvalidArgument, "a voice cannot be called '" + voice.id + "'");
    if (sample_rate <= 0 || channels < 1) throw Error(ErrorCode::InvalidArgument, "the recording has no format");
    const double seconds = static_cast<double>(samples.size()) / channels / sample_rate;
    if (seconds < kShortestVoiceSeconds) throw Error(ErrorCode::InvalidArgument, "the recording is too short to copy a voice from");
    if (seconds > kLongestVoiceSeconds + 0.5) throw Error(ErrorCode::InvalidArgument, "the recording is too long");

    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    if (ec) throw Error(ErrorCode::IoError, "cannot make the folder " + platform::utf8_from_path(folder) + ": " + ec.message());

    ReferenceVoice added;
    added.id = voice.id;
    added.name = voice.name.empty() ? voice.id : voice.name;
    added.language = voice.language;
    added.gender = voice.gender;
    added.text = one_line(voice.text);
    added.audio = folder / platform::path_from_utf8(voice.id + ".wav");

    // The sound last: a recording is a voice from the moment its ".wav" is there, and by then
    // its words and its description are in place.
    json about = {{"name", added.name}, {"language", added.language}, {"gender", added.gender}};
    if (!voice.consent.empty()) about["consent"] = voice.consent;
    replace_file(folder / platform::path_from_utf8(voice.id + ".json"), about.dump(2) + "\n");
    std::vector<std::string> lines = other_lines(folder, voice.id);
    if (!added.text.empty()) lines.push_back(voice.id + "|" + added.text);
    write_lines(folder, lines);

    AudioFormat format;
    format.sample_rate = sample_rate;
    format.channels = channels;
    const std::vector<uint8_t> wav = audio::make_wav(format, samples);
    replace_file(added.audio, std::string(wav.begin(), wav.end()));
    return added;
}

bool remove_voice(const std::filesystem::path & folder, const std::string & id) {
    if (!usable_name(id)) return false;
    const std::filesystem::path sound = folder / platform::path_from_utf8(id + ".wav");
    std::error_code ec;
    if (!std::filesystem::exists(sound, ec)) return false;
    std::filesystem::remove(sound, ec);
    if (ec) throw Error(ErrorCode::IoError, "cannot delete " + platform::utf8_from_path(sound) + ": " + ec.message());
    std::filesystem::remove(folder / platform::path_from_utf8(id + ".json"), ec);
    write_lines(folder, other_lines(folder, id));
    return true;
}

std::map<std::string, Preparation> load_preparations(const std::filesystem::path & file) {
    std::map<std::string, Preparation> records;
    if (file.empty()) return records;
    const std::string text = read_text_file(file);
    if (text.empty()) return records;
    const json root = json::parse(text, nullptr, false, true);
    if (!root.is_object()) return records;
    const auto models = root.find("models");
    if (models == root.end() || !models->is_object()) return records;
    for (const auto & [id, node] : models->items()) {
        if (!node.is_object()) continue;
        Preparation record;
        const std::string state = node.value("state", "");
        if (state == "ready") record.state = Preparation::State::Ready;
        else if (state == "failed") record.state = Preparation::State::Failed;
        else continue;
        record.error = node.value("error", "");
        record.entry = node.value("entry", "");
        record.backend = node.value("backend", "");
        record.asked_backend = node.value("asked_backend", "");
        record.voice_mode = node.value("voice_mode", "");
        record.reference = node.value("reference", false);
        record.task = node.value("task", "tts");
        record.takes_language = node.value("takes_language", true);
        if (const auto refused = node.find("refused"); refused != node.end() && refused->is_array()) {
            for (const auto & pair : *refused) {
                if (pair.is_string()) record.refused.push_back(pair.get<std::string>());
            }
        }
        record.sample_rate = node.value("sample_rate", 0);
        record.channels = node.value("channels", 0);
        record.load_ms = node.value("load_ms", 0.0);
        record.synth_ms = node.value("synth_ms", 0.0);
        record.audio_ms = node.value("audio_ms", 0.0);
        record.cut_short = node.value("cut_short", false);
        record.engine = node.value("engine", "");
        record.program = node.value("program", "");
        record.revision = node.value("revision", "");
        record.at = node.value("at", "");
        records[id] = std::move(record);
    }
    return records;
}

void save_preparations(const std::filesystem::path & file, const std::map<std::string, Preparation> & records) {
    if (file.empty()) return;
    json models = json::object();
    for (const auto & [id, record] : records) {
        if (record.state != Preparation::State::Ready && record.state != Preparation::State::Failed) continue;
        json node = {
            {"state", to_string(record.state)},
            {"backend", record.backend},
            {"asked_backend", record.asked_backend},
            {"engine", record.engine},
            {"program", record.program},
            {"revision", record.revision},
            {"at", record.at},
        };
        if (record.state == Preparation::State::Failed) {
            node["error"] = record.error;
        } else {
            if (!record.entry.empty()) node["entry"] = record.entry;
            node["voice_mode"] = record.voice_mode;
            node["reference"] = record.reference;
            node["task"] = record.task;
            node["takes_language"] = record.takes_language;
            if (!record.refused.empty()) node["refused"] = record.refused;
            node["sample_rate"] = record.sample_rate;
            node["channels"] = record.channels;
            node["load_ms"] = record.load_ms;
            node["synth_ms"] = record.synth_ms;
            node["audio_ms"] = record.audio_ms;
            if (record.cut_short) node["cut_short"] = true;
        }
        models[id] = std::move(node);
    }
    const json root = {{"schema_version", 1}, {"models", std::move(models)}};
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::filesystem::path part = file;
    part += ".part";
    {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        if (!out) throw Error(ErrorCode::IoError, "cannot write " + platform::utf8_from_path(part));
        out << root.dump(2) << "\n";
        if (!out) throw Error(ErrorCode::IoError, "cannot write " + platform::utf8_from_path(part));
    }
    std::filesystem::rename(part, file, ec);
    if (ec) throw Error(ErrorCode::IoError, "cannot replace " + platform::utf8_from_path(file) + ": " + ec.message());
}

}  // namespace utts
