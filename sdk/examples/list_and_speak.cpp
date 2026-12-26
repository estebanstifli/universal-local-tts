// Minimal C++ client: lists what the service offers, then synthesizes a sentence and reports how
// long the first audio took.
//
//   list_and_speak [language] [text]        e.g.  list_and_speak es "Hola desde C++."
//
// Uses the header-only wrapper utts.hpp over the C API.
#include <chrono>
#include <cstdio>
#include <exception>
#include <string>

#include "utts.hpp"

int main(int argc, char ** argv) {
    const std::string language = argc > 1 ? argv[1] : "en";
    const std::string text = argc > 2 ? argv[2] : "Hello from the C++ SDK.";
    try {
        utts::sdk::ConnectOptions connect;
        connect.client_name = "cpp-example";
        utts::sdk::Client client(connect);  // starts the service if needed
        std::printf("service %s\n", client.service_version().c_str());

        for (const utts::sdk::Model & model : client.models()) {
            std::printf("model %-16s %-12s %s%s%s\n", model.id.c_str(), model.family.c_str(), model.languages.c_str(),
                        model.installed ? "" : "  (not installed)", model.loaded ? "  (loaded)" : "");
        }
        const auto voices = client.voices({}, language);
        std::printf("%zu voices for '%s'\n", voices.size(), language.c_str());
        for (const utts::sdk::Voice & voice : voices) {
            std::printf("  %-14s %-6s %s\n", voice.id.c_str(), voice.language.c_str(), voice.gender.c_str());
        }

        utts::sdk::SpeakOptions options;
        options.language = language;
        options.priority = UTTS_PRIORITY_INTERACTIVE;

        std::size_t samples = 0;
        utts::sdk::Callbacks callbacks;
        callbacks.on_segment = [](const utts::sdk::Segment & segment) {
            std::printf("  segment %u/%u: %s\n", segment.index + 1, segment.count, segment.text.c_str());
        };
        callbacks.on_audio = [&samples](const std::int16_t *, std::size_t count) {
            samples += count;  // a real application hands these to its audio device
            return true;       // false would cancel
        };

        const utts::sdk::Stats stats = client.speak(text, options, callbacks);
        std::printf("%zu samples at %d Hz with voice %s: first audio after %.0f ms, RTF %.3f\n", samples, stats.sample_rate,
                    stats.voice.c_str(), stats.first_audio_ms, stats.rtf);
        return 0;
    } catch (const utts::sdk::Error & e) {
        std::fprintf(stderr, "error (%s): %s\n", utts_status_string(e.status()), e.what());
    } catch (const std::exception & e) {
        std::fprintf(stderr, "error: %s\n", e.what());
    }
    return 1;
}
