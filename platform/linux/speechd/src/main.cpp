// sd_utts: the Speech Dispatcher output module of Universal Local TTS.
//
// Speech Dispatcher starts it as "sd_utts <configuration file>" and talks to it over its
// standard input and output (module.h). The speaking is done by the user's utts-service, which
// this program reaches through the client library and starts when it is not running: the model
// is loaded once, in the service, whatever number of programs speak through Speech Dispatcher.
//
// The configuration file is optional. Its lines are "key = value":
//
//   service_path = /opt/universal-tts/utts-service   the service to start when none is running;
//                                                    without it, the one next to this program
//                                                    (the module is usually installed as a link
//                                                    to the program's folder, and that is found)
//   endpoint = name                                  a service on another endpoint than the user's
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <string>

#include "module.h"
#include "utts.h"

namespace {

using utts::speechd::Synthesizer;
using utts::speechd::Voice;

std::string trim(const std::string & text) {
    const size_t first = text.find_first_not_of(" \t\r\n\"");
    if (first == std::string::npos) return {};
    const size_t last = text.find_last_not_of(" \t\r\n\"");
    return text.substr(first, last - first + 1);
}

struct Configuration {
    std::string service_path;
    std::string endpoint;
};

Configuration read_configuration(const char * path) {
    Configuration configuration;
    if (!path) return configuration;
    std::ifstream file(path);
    std::string line;
    while (std::getline(file, line)) {
        const size_t comment = line.find('#');
        if (comment != std::string::npos) line.erase(comment);
        const size_t equals = line.find('=');
        if (equals == std::string::npos) continue;
        const std::string key = trim(line.substr(0, equals));
        const std::string value = trim(line.substr(equals + 1));
        if (key == "service_path") configuration.service_path = value;
        else if (key == "endpoint") configuration.endpoint = value;
    }
    return configuration;
}

// The service next to the real file of this program. Speech Dispatcher runs the module from its
// own folder of modules, where it is a link: the link is followed to the program's folder.
std::string service_next_to_this_program() {
    std::error_code ec;
    const std::filesystem::path self = std::filesystem::canonical("/proc/self/exe", ec);
    if (ec) return {};
    const std::filesystem::path service = self.parent_path() / "utts-service";
    return std::filesystem::is_regular_file(service, ec) ? service.string() : std::string();
}

class ServiceSynthesizer : public Synthesizer {
public:
    explicit ServiceSynthesizer(Configuration configuration) : configuration_(std::move(configuration)) {}
    ~ServiceSynthesizer() override {
        if (speaker_) utts_disconnect(speaker_);
        if (lister_) utts_disconnect(lister_);
    }

    bool connect(std::string & error) override {
        // Two connections: one speaks, and the other answers the questions that arrive meanwhile.
        return open(speaker_, error) && open(lister_, error);
    }

    std::vector<Voice> voices() override {
        std::vector<Voice> result;
        utts_voice_list * list = nullptr;
        if (!lister_ || utts_voices(lister_, nullptr, nullptr, &list) != UTTS_OK || !list) return result;
        std::map<std::string, std::string> models;
        const size_t count = utts_voice_list_count(list);
        for (size_t i = 0; i < count; ++i) {
            const utts_voice * const voice = utts_voice_list_get(list, i);
            if (!voice || !voice->installed || !voice->id) continue;
            // Two models can have a voice of the same name: a recording of the voice store is a
            // voice of every model that reads with recordings. The first keeps the name, and
            // the others are listed as "model/voice", which the service takes as it is.
            const std::string model = voice->model ? voice->model : "";
            std::string name = voice->id;
            if (!models.emplace(name, model).second) {
                name = model + "/" + voice->id;
                models.emplace(name, model);
            }
            result.push_back({name, voice->language ? voice->language : "", voice->gender ? voice->gender : ""});
        }
        utts_voice_list_free(list);
        const std::lock_guard lock(mutex_);
        models_ = std::move(models);
        return result;
    }

    bool speak(const Request & request, const Audio & audio, std::string & error) override {
        utts_speak_options options;
        utts_speak_options_init(&options);
        options.text = request.text.c_str();
        options.voice = request.voice.empty() ? nullptr : request.voice.c_str();
        // The model the voice was listed with: without it the service would look for the name
        // in its default model first, which can have another voice called the same.
        const std::string model = model_of(request.voice);
        if (!model.empty() && request.voice.find('/') == std::string::npos) options.model = model.c_str();
        options.language = request.language.empty() ? nullptr : request.language.c_str();
        options.speed = request.speed;
        // The volume is applied by the module, to the samples it passes on.
        options.priority = UTTS_PRIORITY_INTERACTIVE;

        struct Call {
            const Audio * audio;
            int sample_rate = 0;
        } call{&audio};
        utts_callbacks callbacks{};
        callbacks.user = &call;
        callbacks.on_start = [](void * user, int32_t sample_rate, int32_t) { static_cast<Call *>(user)->sample_rate = sample_rate; };
        callbacks.on_audio = [](void * user, const int16_t * samples, size_t count) -> int32_t {
            auto * const self = static_cast<Call *>(user);
            return (*self->audio)(samples, count, self->sample_rate) ? 0 : 1;
        };
        const utts_status status = utts_speak(speaker_, &options, &callbacks, nullptr);
        if (status == UTTS_OK) return true;
        const char * const reason = utts_last_error(speaker_);
        error = reason && *reason ? reason : utts_status_string(status);
        std::fprintf(stderr, "sd_utts: %s\n", error.c_str());
        return false;
    }

    void cancel() override {
        if (speaker_) utts_cancel(speaker_);
    }

private:
    std::string model_of(const std::string & voice) {
        const std::lock_guard lock(mutex_);
        const auto found = models_.find(voice);
        return found == models_.end() ? std::string() : found->second;
    }

    bool open(utts_client *& client, std::string & error) {
        if (client) return true;
        utts_connect_options options;
        utts_connect_options_init(&options);
        options.client_name = "speech-dispatcher";
        if (!configuration_.endpoint.empty()) options.endpoint = configuration_.endpoint.c_str();
        if (!configuration_.service_path.empty()) options.service_path = configuration_.service_path.c_str();
        const utts_status status = utts_connect(&options, &client);
        if (status == UTTS_OK) return true;
        const char * const reason = client ? utts_last_error(client) : nullptr;
        error = reason && *reason ? reason : utts_status_string(status);
        if (client) utts_disconnect(client);
        client = nullptr;
        return false;
    }

    Configuration configuration_;
    utts_client * speaker_ = nullptr;
    utts_client * lister_ = nullptr;
    std::mutex mutex_;
    std::map<std::string, std::string> models_;  // the model of each voice, by the name it was listed with
};

}  // namespace

int main(int argc, char ** argv) {
#ifdef SIGPIPE
    // A server that went away is noticed by the end of the input, not by a signal on a write.
    std::signal(SIGPIPE, SIG_IGN);
#endif
    std::ios::sync_with_stdio(false);
    Configuration configuration = read_configuration(argc > 1 ? argv[1] : nullptr);
    if (configuration.service_path.empty()) configuration.service_path = service_next_to_this_program();
    ServiceSynthesizer synthesizer(std::move(configuration));
    utts::speechd::Module module(synthesizer, std::cin, std::cout);
    return module.run();
}
