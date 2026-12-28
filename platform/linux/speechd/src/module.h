// The Speech Dispatcher output module, sd_utts: the text protocol that the server speaks to its
// modules over their standard input and output, with the speaking done by the local service.
//
// The server starts the module, sends INIT, AUDIO, LOGLEVEL and LIST VOICES, and then, for each
// message, SET and SPEAK (or CHAR, KEY, SOUND_ICON). STOP and PAUSE arrive while a message is
// being spoken. The module answers each command with a numbered line and reports what happens
// to a message with events: 701 BEGIN, 705 AUDIO, 700 INDEX MARK and exactly one of 702 END,
// 703 STOP or 704 PAUSE. The audio goes to the server, which plays it.
//
// The service is behind an interface, and the two streams are parameters, so that the protocol
// is tested without a server and without a service.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <istream>
#include <mutex>
#include <ostream>
#include <string>
#include <thread>
#include <vector>

#include "ssml.h"

namespace utts::speechd {

struct Voice {
    std::string id;
    std::string language;  // BCP 47
    std::string gender;    // "female", "male" or ""
};

// What the module asks of the service.
class Synthesizer {
public:
    struct Request {
        std::string text;
        std::string voice;     // empty: the service chooses, by `language`
        std::string language;  // empty: the voice's
        float speed = 1.0f;
        float volume = 1.0f;
    };
    // Signed 16-bit mono samples, in order. False stops the synthesis.
    using Audio = std::function<bool(const int16_t * samples, size_t count, int sample_rate)>;

    virtual ~Synthesizer() = default;
    virtual bool connect(std::string & error) = 0;
    virtual std::vector<Voice> voices() = 0;
    // Returns when the text has been spoken, the synthesis was stopped or it failed; false with
    // the reason in `error` only for a failure.
    virtual bool speak(const Request & request, const Audio & audio, std::string & error) = 0;
    // Stops the synthesis in progress, from another thread.
    virtual void cancel() = 0;
};

// The settings that precede a message, as the server sends them.
struct MessageSettings {
    int rate = 0;      // -100 .. 100
    int volume = 100;  // -100 .. 100
    std::string language;
    std::string synthesis_voice;  // a name of the voice list, or empty
    std::string voice_type;       // "male1", "female1", "child_male" ...
};

// From the server's scale to the service's: 1.0 at 0, three times faster at 100, three times
// slower at -100.
float speed_of_rate(int rate);
// The server plays at a fixed level, so its volume is applied to the samples: 1.0 at 100.
float gain_of_volume(int volume);
// The voice for a message: the named one when the service has it; else the first of the
// language with the gender the voice type asks for; else none, and the service chooses.
std::string choose_voice(const std::vector<Voice> & voices, const MessageSettings & settings);
// "es-ES" for "es_ES" or "ES-es"; "es" for "es".
std::string normalize_language(const std::string & language);
// The language to ask the service for when no voice was chosen: the one the client set, as far
// as some voice speaks it, and none otherwise, so that the service uses its default voice. A
// client in a session without a language says "C" (Orca does), and a screen reader that stays
// silent because nothing here speaks the user's language is worse than one in the wrong accent.
std::string spoken_language(const std::vector<Voice> & voices, const std::string & language);

class Module {
public:
    Module(Synthesizer & synthesizer, std::istream & in, std::ostream & out);
    ~Module();
    // Reads commands until QUIT or the end of the input. The exit code of the process.
    int run();

private:
    enum class Ending { None, Stop, Pause };

    void write(const std::string & lines);  // whole lines, under the lock, flushed
    bool read_line(std::string & line);
    // The lines of a block, up to the one that is a single dot. False at the end of the input.
    bool read_block(std::vector<std::string> & lines);
    void command_init();
    void command_settings(int acknowledgement, const std::string & kind, const std::string & done, bool message_settings);
    void command_speak(const std::string & kind);
    void command_list_voices();
    void interrupt(Ending ending);
    void finish_message();  // waits for the message being spoken to end
    void speak(std::vector<Step> steps, MessageSettings settings);
    void send_audio(const int16_t * samples, size_t count, int sample_rate, float gain);

    Synthesizer & synthesizer_;
    std::istream & in_;
    std::ostream & out_;
    std::mutex out_mutex_;
    bool connected_ = false;
    std::vector<Voice> voices_;
    MessageSettings settings_;
    std::thread worker_;
    std::atomic<bool> speaking_{false};
    std::atomic<int> ending_{0};  // an Ending: what was asked of the message being spoken
};

}  // namespace utts::speechd
