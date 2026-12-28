#include "module.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>

namespace utts::speechd {

namespace {

// Samples in one audio event. The server queues the events and plays them in order; small ones
// keep a STOP from waiting for a long write.
constexpr size_t kSamplesPerEvent = 4096;

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

int clamp_setting(const std::string & value, int fallback) {
    char * end = nullptr;
    const long parsed = std::strtol(value.c_str(), &end, 10);
    if (end == value.c_str()) return fallback;
    return static_cast<int>(std::clamp(parsed, -100L, 100L));
}

// A key as the server names it ("shift_a", "control_KP_Enter") in words to speak.
std::string spoken_key(std::string key) {
    std::replace(key.begin(), key.end(), '_', ' ');
    return key;
}

}  // namespace

float speed_of_rate(int rate) {
    return std::pow(3.0f, static_cast<float>(std::clamp(rate, -100, 100)) / 100.0f);
}

float gain_of_volume(int volume) {
    return static_cast<float>(std::clamp(volume, -100, 100) + 100) / 200.0f;
}

std::string normalize_language(const std::string & language) {
    std::string out;
    bool region = false;
    for (const char c : language) {
        if (c == '_' || c == '-') {
            out += '-';
            region = true;
        } else if (c == '.' || c == '@') {
            break;  // "es_ES.UTF-8"
        } else {
            out += static_cast<char>(region ? std::toupper(static_cast<unsigned char>(c)) : std::tolower(static_cast<unsigned char>(c)));
        }
    }
    return out;
}

std::string choose_voice(const std::vector<Voice> & voices, const MessageSettings & settings) {
    if (!settings.synthesis_voice.empty()) {
        for (const Voice & voice : voices) {
            if (voice.id == settings.synthesis_voice) return voice.id;
        }
    }
    const std::string type = lower(settings.voice_type);
    const std::string gender = type.find("female") != std::string::npos ? "female" : type.find("male") != std::string::npos ? "male" : "";
    if (gender.empty()) return {};
    const std::string language = lower(normalize_language(settings.language));
    const std::string base = language.substr(0, language.find('-'));
    // The exact language first, then any region of it.
    for (const bool exact : {true, false}) {
        for (const Voice & voice : voices) {
            if (voice.gender != gender) continue;
            const std::string candidate = lower(voice.language);
            if (language.empty() || (exact ? candidate == language : candidate.substr(0, candidate.find('-')) == base)) return voice.id;
        }
    }
    return {};
}

std::string spoken_language(const std::vector<Voice> & voices, const std::string & language) {
    const std::string wanted = normalize_language(language);
    const std::string folded = lower(wanted);
    if (folded.empty() || folded == "c" || folded == "posix") return {};
    const std::string base = folded.substr(0, folded.find('-'));
    bool base_spoken = false;
    for (const Voice & voice : voices) {
        const std::string candidate = lower(normalize_language(voice.language));
        if (candidate == folded) return wanted;
        if (candidate.substr(0, candidate.find('-')) == base) base_spoken = true;
    }
    // Another region of the language: the language alone, and the service picks the region.
    return base_spoken ? base : std::string();
}

Module::Module(Synthesizer & synthesizer, std::istream & in, std::ostream & out) : synthesizer_(synthesizer), in_(in), out_(out) {}

Module::~Module() {
    interrupt(Ending::Stop);
    finish_message();
}

void Module::write(const std::string & lines) {
    const std::lock_guard<std::mutex> lock(out_mutex_);
    out_ << lines;
    out_.flush();
}

bool Module::read_line(std::string & line) {
    if (!std::getline(in_, line)) return false;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    return true;
}

bool Module::read_block(std::vector<std::string> & lines) {
    std::string line;
    while (read_line(line)) {
        if (line == ".") return true;
        // A line of the message that starts with a dot arrives with one more in front.
        if (line.rfind("..", 0) == 0) line.erase(0, 1);
        lines.push_back(line);
    }
    return false;
}

int Module::run() {
    std::string line;
    while (read_line(line)) {
        if (line == "INIT") command_init();
        else if (line == "AUDIO") command_settings(207, "AUDIO ", "203 OK AUDIO INITIALIZED", false);
        else if (line == "LOGLEVEL") command_settings(207, "LOGLEVEL ", "203 OK LOGLEVEL SET", false);
        else if (line == "SET") command_settings(203, "", "203 OK SETTINGS RECEIVED", true);
        else if (line == "SPEAK" || line == "CHAR" || line == "KEY" || line == "SOUND_ICON") command_speak(line);
        else if (line == "STOP") interrupt(Ending::Stop);
        else if (line == "PAUSE") interrupt(Ending::Pause);
        else if (line.rfind("LIST VOICES", 0) == 0) command_list_voices();
        else if (line.rfind("DEBUG", 0) == 0) write("200 OK DEBUGGING " + std::string(line.find(" ON") != std::string::npos ? "ON" : "OFF") + "\n");
        else if (line == "QUIT") {
            interrupt(Ending::Stop);
            finish_message();
            write("210 OK QUIT\n");
            return 0;
        } else if (!line.empty()) {
            write("300 ERR UNKNOWN COMMAND\n");
        }
    }
    // The server went away without saying so.
    interrupt(Ending::Stop);
    finish_message();
    return 0;
}

void Module::command_init() {
    std::string error;
    connected_ = synthesizer_.connect(error);
    if (connected_) {
        voices_ = synthesizer_.voices();
        // A module without voices is discarded by the server, and it would have nothing to say.
        if (voices_.empty()) {
            connected_ = false;
            error = "the service has no voice: no voice model is installed (utts pull installs the default one)";
        }
    }
    if (!connected_) {
        std::replace(error.begin(), error.end(), '\n', ' ');
        write("399-Universal Local TTS: " + (error.empty() ? std::string("the service cannot be reached") : error) + "\n399 ERR CANT INIT MODULE\n");
        return;
    }
    write("299-Universal Local TTS: " + std::to_string(voices_.size()) + " voices\n299 OK LOADED SUCCESSFULLY\n");
}

void Module::command_settings(int acknowledgement, const std::string & kind, const std::string & done, bool message_settings) {
    write(std::to_string(acknowledgement) + " OK RECEIVING " + kind + "SETTINGS\n");
    std::vector<std::string> lines;
    if (!read_block(lines)) return;
    bool server_audio = !(kind == "AUDIO ");
    for (const std::string & line : lines) {
        const size_t equals = line.find('=');
        if (equals == std::string::npos) continue;
        const std::string key = line.substr(0, equals);
        std::string value = line.substr(equals + 1);
        if (value == "NULL") value.clear();
        if (key == "audio_output_method" && value == "server") server_audio = true;
        if (!message_settings) continue;
        if (key == "rate") settings_.rate = clamp_setting(value, 0);
        else if (key == "volume") settings_.volume = clamp_setting(value, 100);
        else if (key == "language") settings_.language = value;
        else if (key == "synthesis_voice") settings_.synthesis_voice = value;
        else if (key == "voice") settings_.voice_type = value;
        // Pitch has no counterpart in the service; punctuation and spelling are the server's work.
    }
    if (!server_audio) {
        // Only the server plays: a Speech Dispatcher older than 0.11 asks the module to.
        write("300-Universal Local TTS sends its audio to the server, which needs Speech Dispatcher 0.11 or later\n300 MODULE ERROR\n");
        return;
    }
    write(done + "\n");
}

void Module::command_list_voices() {
    if (connected_) {
        // As they are now: a model installed since the module started has its voices listed.
        std::vector<Voice> now = synthesizer_.voices();
        if (!now.empty()) voices_ = std::move(now);
    }
    if (voices_.empty()) {
        write("304 CANT LIST VOICES\n");
        return;
    }
    std::string lines;
    for (const Voice & voice : voices_) {
        const std::string language = normalize_language(voice.language);
        lines += "200-" + voice.id + "\t" + (language.empty() ? "none" : language) + "\tnone\n";
    }
    write(lines + "200 OK VOICE LIST SENT\n");
}

void Module::command_speak(const std::string & kind) {
    write("202 OK RECEIVING MESSAGE\n");
    std::vector<std::string> lines;
    if (!read_block(lines)) return;
    if (!connected_ || speaking_.load()) {
        write("301 ERROR CANT SPEAK\n");
        return;
    }
    finish_message();
    std::string message;
    for (const std::string & line : lines) message += (message.empty() ? "" : "\n") + line;

    std::vector<Step> steps;
    if (kind == "SPEAK") {
        steps = parse_ssml(message);
    } else if (kind == "CHAR") {
        // One character; the server names the space.
        steps.push_back({Step::Kind::Text, message == "space" ? std::string("space") : plain_text(message)});
    } else if (kind == "KEY") {
        steps.push_back({Step::Kind::Text, spoken_key(plain_text(message))});
    }
    // A sound icon has no sound here: it begins and ends, which is what the server waits for.

    speaking_.store(true);
    ending_.store(static_cast<int>(Ending::None));
    write("200 OK SPEAKING\n");
    worker_ = std::thread([this, steps = std::move(steps), settings = settings_]() mutable { speak(std::move(steps), settings); });
}

void Module::interrupt(Ending ending) {
    if (!speaking_.load()) return;
    int none = static_cast<int>(Ending::None);
    // The first request decides how the message ends.
    ending_.compare_exchange_strong(none, static_cast<int>(ending));
    synthesizer_.cancel();
}

void Module::finish_message() {
    if (worker_.joinable()) worker_.join();
}

void Module::speak(std::vector<Step> steps, MessageSettings settings) {
    write("701 BEGIN\n");
    Synthesizer::Request request;
    request.voice = choose_voice(voices_, settings);
    request.language = request.voice.empty() ? spoken_language(voices_, settings.language) : std::string();
    request.speed = speed_of_rate(settings.rate);
    const float gain = gain_of_volume(settings.volume);
    const auto interrupted = [this] { return ending_.load() != static_cast<int>(Ending::None); };

    for (const Step & step : steps) {
        if (interrupted()) break;
        if (step.kind == Step::Kind::Mark) {
            write("700-" + step.text + "\n700 INDEX MARK\n");
            continue;
        }
        request.text = step.text;
        std::string error;
        const bool spoken = synthesizer_.speak(
            request,
            [&](const int16_t * samples, size_t count, int sample_rate) {
                if (interrupted()) return false;
                send_audio(samples, count, sample_rate, gain);
                return !interrupted();
            },
            error);
        // A text that cannot be spoken is skipped: the message goes on, and ends, as the server
        // expects of every message it was told is being spoken.
        static_cast<void>(spoken);
    }

    const Ending ending = static_cast<Ending>(ending_.load());
    // Cleared before the last event: the server may send the next message as soon as it reads it.
    speaking_.store(false);
    write(ending == Ending::Stop ? "703 STOP\n" : ending == Ending::Pause ? "704 PAUSE\n" : "702 END\n");
}

void Module::send_audio(const int16_t * samples, size_t count, int sample_rate, float gain) {
    for (size_t at = 0; at < count; at += kSamplesPerEvent) {
        const size_t take = std::min(kSamplesPerEvent, count - at);
        std::string event = "705-bits=16\n705-num_channels=1\n705-sample_rate=" + std::to_string(sample_rate) +
                            "\n705-num_samples=" + std::to_string(take) + "\n705-big_endian=0\n705-AUDIO";
        event += '\0';
        event.reserve(event.size() + take * 2 + 64);
        for (size_t i = 0; i < take; ++i) {
            const float scaled = static_cast<float>(samples[at + i]) * gain;
            const auto sample = static_cast<int16_t>(std::clamp(scaled, -32768.0f, 32767.0f));
            const unsigned char bytes[2] = {static_cast<unsigned char>(sample & 0xFF), static_cast<unsigned char>((sample >> 8) & 0xFF)};
            for (const unsigned char byte : bytes) {
                // A line end would end the event, so it and the escape itself are escaped.
                if (byte == 0x0A || byte == 0x7D) {
                    event += static_cast<char>(0x7D);
                    event += static_cast<char>(byte ^ 0x20);
                } else {
                    event += static_cast<char>(byte);
                }
            }
        }
        event += "\n705 AUDIO\n";
        write(event);
    }
}

}  // namespace utts::speechd
