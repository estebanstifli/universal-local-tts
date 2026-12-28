// utts: command-line client of the TTS service.

#include <algorithm>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "../common/args.h"
#include "../common/interrupt.h"
#include "utts/audio_out/player.h"
#include "utts/core/audio/mp3.h"
#include "utts/core/error.h"
#include "utts/ipc/client.h"

#ifdef _WIN32
#include <io.h>
#define UTTS_ISATTY _isatty
#define UTTS_FILENO _fileno
#else
#include <cerrno>
#include <csignal>
#include <unistd.h>
#define UTTS_ISATTY isatty
#define UTTS_FILENO fileno
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

using namespace utts;
using ipc::json;

namespace {

constexpr int kExitOk = 0;
constexpr int kExitFailure = 1;
constexpr int kExitUsage = 2;
constexpr int kExitOtherCopy = 3;
constexpr int kExitInterrupted = 130;

struct Options {
    std::string command;
    std::vector<std::string> positional;
    std::string endpoint;
    std::string model, voice, language, priority, file, out;
    std::string speed, volume, seed;
    bool autostart = true;
    bool as_json = false;
    bool no_play = false;
    bool markdown = false;
    bool stats = false;
    bool own = false;
    bool cancel = false;
    bool all = false;
    std::string status_file;
};

void print_usage() {
    std::puts(
        "utts " UTTS_VERSION_STRING " - Universal Local TTS command line\n"
        "\n"
        "Usage: utts <command> [options]\n"
        "\n"
        "Speaking\n"
        "  speak [text]        Speak the text, a file (-f) or standard input\n"
        "    -v, --voice <id>      Voice, e.g. af_heart or kokoro-82m/ef_dora\n"
        "    -m, --model <id>      Model (default: the service's default model)\n"
        "    -l, --language <tag>  Language, e.g. es; picks a matching voice when no voice is given\n"
        "    -s, --speed <x>       Speed multiplier, 0.25 to 4 (default 1)\n"
        "        --volume <x>      Volume multiplier, 0 to 2 (default 1)\n"
        "    -f, --file <path>     Read the text from a file\n"
        "    -o, --out <file>      Also save the audio, as MP3 when the name ends in .mp3 and as\n"
        "                          WAV otherwise\n"
        "        --no-play         Do not play, only save\n"
        "        --markdown        Treat the text as Markdown\n"
        "        --seed <n>        Fixed random seed, for repeatable output\n"
        "        --priority <p>    interactive, normal or batch\n"
        "        --stats           Print timing figures when done\n"
        "\n"
        "Information (add --json for machine-readable output)\n"
        "  voices [--model <id>] [--language <tag>]\n"
        "  models | languages | devices | memory | metrics | status\n"
        "\n"
        "Models\n"
        "  pull [model...]     Download and install models of the catalog (default: the default model)\n"
        "        --status-file <file>  Also keep the progress in a file, as name=value lines, for a\n"
        "                          program that shows it\n"
        "  pull --cancel       Stop every download; what was received is kept\n"
        "  rm <model>          Delete an installed model, or what an interrupted download left\n"
        "  rm --all            Delete every model this service installed\n"
        "\n"
        "Service control\n"
        "  load [model] | unload [model] | cancel | refresh | start\n"
        "  stop [--own]        Stop the service and wait until it is gone. With --own, only when\n"
        "                      it is the one of this copy of the program\n"
        "  config              Show the settings that can change while the service runs\n"
        "  config <setting>    Print the value of one of them, and nothing else\n"
        "  config <setting> <value> ...\n"
        "                      Change them, and keep the change for the next start. Settings:\n"
        "                      default_model, backend, device, threads (0: automatic),\n"
        "                      max_loaded_models, idle_unload_seconds, min_free_memory_mb,\n"
        "                      models_dir (the folder models are installed in, on any drive;\n"
        "                      the models that are installed move to it)\n"
        "\n"
        "Global options\n"
        "  --endpoint <name>   Talk to a service on a non-default endpoint\n"
        "  --no-autostart      Fail instead of starting the service when it is not running\n"
        "  --own               Only with the service of this copy of the program: when the one\n"
        "                      that runs was started from another folder, do nothing and end\n"
        "                      with exit code 3. What an installer passes\n"
        "  --version, --help");
}

// The folder this program is in: where the service to start is looked for, and what tells this
// copy of the program from another. The service says where it is by the same rules
// (platform::executable_dir).
std::filesystem::path executable_directory() {
#if defined(_WIN32)
    wchar_t buffer[32768];
    const DWORD length = GetModuleFileNameW(nullptr, buffer, 32768);
    return std::filesystem::path(std::wstring(buffer, length)).parent_path();
#elif defined(__APPLE__)
    // macOS has no /proc: the loader is asked, and what it gives may go through links.
    char buffer[4096];
    uint32_t size = sizeof(buffer);
    if (_NSGetExecutablePath(buffer, &size) == 0) {
        std::error_code ec;
        const auto resolved = std::filesystem::canonical(buffer, ec);
        if (!ec) return resolved.parent_path();
    }
    return std::filesystem::current_path();
#else
    std::error_code ec;
    const auto self = std::filesystem::read_symlink("/proc/self/exe", ec);
    return ec ? std::filesystem::current_path() : self.parent_path();
#endif
}

std::string utf8_of(const std::filesystem::path & path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

bool same_folder(const std::filesystem::path & a, const std::filesystem::path & b) {
    std::error_code ec;
    if (std::filesystem::equivalent(a, b, ec) && !ec) return true;
    return a.lexically_normal() == b.lexically_normal();
}

// Tells when a process is gone. It is taken hold of while it runs, so that another process that
// is later given the same number is not mistaken for it.
class ProcessWatch {
public:
    explicit ProcessWatch(int pid) : pid_(pid) {
#ifdef _WIN32
        if (pid > 0) handle_ = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
#endif
    }
    ~ProcessWatch() {
#ifdef _WIN32
        if (handle_) CloseHandle(handle_);
#endif
    }
    ProcessWatch(const ProcessWatch &) = delete;
    ProcessWatch & operator=(const ProcessWatch &) = delete;

    bool gone_within(int timeout_ms) {
#ifdef _WIN32
        if (!handle_) {
            // It could not be watched: give it the time a service takes to stop.
            std::this_thread::sleep_for(std::chrono::milliseconds(std::min(timeout_ms, 1500)));
            return true;
        }
        return WaitForSingleObject(handle_, static_cast<DWORD>(timeout_ms)) == WAIT_OBJECT_0;
#else
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        while (pid_ > 0 && !(kill(pid_, 0) == -1 && errno == ESRCH)) {
            if (std::chrono::steady_clock::now() >= until) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        return true;
#endif
    }

private:
    int pid_ = 0;
#ifdef _WIN32
    HANDLE handle_ = nullptr;
#endif
};

std::filesystem::path service_executable() {
    if (const char * override_path = std::getenv("UTTS_SERVICE_PATH"); override_path && *override_path) {
        return apps::utf8_path(override_path);
    }
    return executable_directory() / ipc::service_executable_name();
}

// The service that answers was started from another folder than this program: under --own, a
// reason to leave it alone.
class OtherCopy : public Error {
public:
    explicit OtherCopy(const std::string & folder)
        : Error(ErrorCode::Busy, "the service that is running belongs to another copy of the program" +
                                     (folder.empty() ? std::string() : ", in " + folder)) {}
};

// The folder of the service that answers, when that is not the folder of this program.
std::optional<std::string> other_copy(ipc::Client & client) {
    std::string folder = client.call("status").value("program_dir", "");
    // A service of version 0.1.0 answered before it knew where it was, for an instant after it
    // started: one that does not say is asked again before it is taken for another copy.
    for (int attempt = 0; folder.empty() && attempt < 20; ++attempt) {
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        folder = client.call("status").value("program_dir", "");
    }
    if (!folder.empty() && same_folder(apps::utf8_path(folder), executable_directory())) return std::nullopt;
    return folder;
}

std::unique_ptr<ipc::Client> connect(const Options & options) {
    ipc::ConnectOptions connect_options;
    connect_options.endpoint = options.endpoint;
    connect_options.client_name = "utts-cli";
    auto client = ipc::connect_or_start(connect_options, options.autostart ? service_executable() : std::filesystem::path());
    // An installer downloads, moves and deletes models through this program. It must do that to
    // the copy it installs or removes, and never to one that somebody runs from another folder
    // and that happens to be the service that answers.
    if (options.own && options.command != "stop") {
        if (const auto folder = other_copy(*client)) throw OtherCopy(*folder);
    }
    return client;
}

std::string pad(const std::string & text, size_t width) {
    // Width counts code points so accented names stay aligned.
    size_t count = 0;
    for (const char c : text) count += (static_cast<unsigned char>(c) & 0xC0) != 0x80 ? 1 : 0;
    return count >= width ? text + " " : text + std::string(width - count + 1, ' ');
}

std::string megabytes(double mb) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.0f MB", mb);
    return buffer;
}

std::string join(const json & array) {
    std::string out;
    for (const auto & value : array) {
        if (!out.empty()) out += ", ";
        out += value.is_string() ? value.get<std::string>() : value.dump();
    }
    return out;
}

void print_voices(const json & result) {
    std::printf("%s%s%s%s%s\n", pad("VOICE", 16).c_str(), pad("MODEL", 14).c_str(), pad("LANGUAGE", 9).c_str(),
                pad("GENDER", 7).c_str(), "NAME");
    for (const auto & voice : result["voices"]) {
        std::printf("%s%s%s%s%s%s\n", pad(voice.value("id", ""), 16).c_str(), pad(voice.value("model", ""), 14).c_str(),
                    pad(voice.value("language", ""), 9).c_str(), pad(voice.value("gender", ""), 7).c_str(),
                    voice.value("name", "").c_str(), voice.value("default", false) ? "  (default)" : "");
    }
}

void print_models(const json & result) {
    std::printf("%s%s%s%s%s%s\n", pad("MODEL", 16).c_str(), pad("STATE", 14).c_str(), pad("SIZE", 9).c_str(),
                pad("VOICES", 7).c_str(), pad("LICENSE", 23).c_str(), "NAME");
    for (const auto & model : result["models"]) {
        const std::string state = model.value("loaded", false)      ? "loaded"
                                  : model.value("installed", false) ? "installed"
                                                                    : "not installed";
        std::printf("%s%s%s%s%s%s%s\n", pad(model.value("id", ""), 16).c_str(), pad(state, 14).c_str(),
                    pad(megabytes(model.value("download_bytes", 0.0) / 1e6), 9).c_str(),
                    pad(std::to_string(model.value("voice_count", 0)), 7).c_str(),
                    pad(model["license"].value("spdx", ""), 23).c_str(), model.value("name", "").c_str(),
                    model.value("default", false) ? "  (default)" : "");
    }
}

void print_languages(const json & result) {
    std::printf("%s%s%s\n", pad("LANGUAGE", 9).c_str(), pad("VOICES", 7).c_str(), "MODELS");
    for (const auto & entry : result["languages"]) {
        std::printf("%s%s%s\n", pad(entry.value("language", ""), 9).c_str(),
                    pad(std::to_string(entry.value("voices", 0)), 7).c_str(), join(entry["models"]).c_str());
    }
}

void print_status(const json & status) {
    std::printf("Service        %s %s (pid %d)\n", status.value("service", "").c_str(), status.value("version", "").c_str(),
                status.value("pid", 0));
    std::printf("Engine         %s %s\n", status["engine"].value("name", "").c_str(), status["engine"].value("version", "").c_str());
    std::printf("Backend        %s, %d threads\n", status.value("backend", "").c_str(), status.value("threads", 0));
    std::printf("Default model  %s\n", status.value("default_model", "").c_str());
    std::printf("Loaded         %s\n", status["loaded_models"].empty() ? "(none)" : join(status["loaded_models"]).c_str());
    std::printf("Active jobs    %d\n", status.value("active_jobs", 0));
    std::printf("Endpoint       %s\n", status.value("endpoint", "").c_str());
    if (status.contains("rest")) {
        const json & rest = status["rest"];
        if (rest.value("enabled", false)) {
            std::printf("REST           http://%s:%d\n", rest.value("host", "").c_str(), rest.value("port", 0));
            std::printf("API token      %s\n", rest.value("token_file", "").c_str());
        } else {
            std::printf("REST           off%s%s\n", rest.contains("error") ? ": " : "", rest.value("error", "").c_str());
        }
    }
    if (status.contains("model_dirs")) std::printf("Models in      %s\n", join(status["model_dirs"]).c_str());
}

void print_memory(const json & memory) {
    std::printf("Process        %s resident, %s committed, peak %s\n",
                megabytes(memory["process"].value("resident_mb", 0.0)).c_str(),
                megabytes(memory["process"].value("private_mb", 0.0)).c_str(),
                megabytes(memory["process"].value("peak_resident_mb", 0.0)).c_str());
    std::printf("System         %s free of %s\n", megabytes(memory["system"].value("available_mb", 0.0)).c_str(),
                megabytes(memory["system"].value("total_mb", 0.0)).c_str());
    const json & limits = memory["limits"];
    std::printf("Limits         %d model(s) loaded at most, unload after %d s idle, keep %d MB free\n",
                limits.value("max_loaded_models", 0), limits.value("idle_unload_seconds", 0),
                limits.value("min_free_memory_mb", 0));
    if (memory["loaded_models"].empty()) {
        std::puts("Loaded models  (none)");
        return;
    }
    for (const auto & model : memory["loaded_models"]) {
        std::printf("Loaded         %s on %s, %d threads, +%s, idle %.0f s, %d request(s)\n", model.value("id", "").c_str(),
                    model.value("backend", "").c_str(), model.value("threads", 0),
                    megabytes(model.value("resident_delta_mb", 0.0)).c_str(), model.value("idle_seconds", 0.0),
                    model.value("requests", 0));
    }
}

void print_devices(const json & devices) {
    const json & engine = devices["engine"];
    std::printf("Engine         %s %s\n", engine.value("name", "").c_str(), engine.value("version", "").c_str());
    std::printf("Backends built %s\n", join(engine["backends"]).c_str());
    std::printf("Model families %s\n", join(engine["families"]).c_str());
    std::printf("Configured     %s, device %d, %d threads\n", devices["configured"].value("backend", "").c_str(),
                devices["configured"].value("device", 0), devices["configured"].value("threads", 0));
    std::printf("CPU            %d physical cores\n", devices["cpu"].value("physical_cores", 0));
    if (devices["gpus"].empty()) std::puts("GPU            (none reported by the system)");
    for (const auto & gpu : devices["gpus"]) {
        std::printf("GPU            %s, %s dedicated\n", gpu.value("name", "").c_str(),
                    megabytes(gpu.value("dedicated_memory_mb", 0.0)).c_str());
    }
}

void print_metrics(const json & metrics) {
    const json & requests = metrics["requests"];
    std::printf("Uptime         %.0f s\n", metrics.value("uptime_seconds", 0.0));
    std::printf("Requests       %d total, %d completed, %d cancelled, %d failed, %d active\n", requests.value("total", 0),
                requests.value("completed", 0), requests.value("cancelled", 0), requests.value("failed", 0),
                requests.value("active", 0));
    std::printf("Audio          %.1f s generated in %.1f s of inference (RTF %.3f)\n",
                metrics.value("audio_seconds_total", 0.0), metrics.value("synthesis_seconds_total", 0.0),
                metrics.value("average_rtf", 0.0));
    std::printf("Last request   first audio %.0f ms, RTF %.3f, model load %.0f ms\n",
                metrics["last"].value("first_audio_ms", 0.0), metrics["last"].value("rtf", 0.0),
                metrics["last"].value("load_ms", 0.0));
    std::printf("Models         %d load(s), %d unload(s)\n", metrics["models"].value("loads", 0),
                metrics["models"].value("unloads", 0));
}

std::string read_text(const Options & options) {
    if (!options.file.empty()) {
        std::ifstream file(apps::utf8_path(options.file), std::ios::binary);
        if (!file) throw Error(ErrorCode::IoError, "cannot read " + options.file);
        return std::string(std::istreambuf_iterator<char>(file), {});
    }
    if (!options.positional.empty()) {
        std::string text;
        for (const std::string & part : options.positional) {
            if (!text.empty()) text.push_back(' ');
            text += part;
        }
        return text;
    }
    if (!UTTS_ISATTY(UTTS_FILENO(stdin))) {
        return std::string(std::istreambuf_iterator<char>(std::cin), {});
    }
    throw Error(ErrorCode::InvalidArgument, "nothing to speak: pass text, --file, or pipe text in");
}

bool ends_with(const std::string & text, const char * suffix) {
    const std::string tail(suffix);
    return text.size() >= tail.size() && text.compare(text.size() - tail.size(), tail.size(), tail) == 0;
}

int speak(const Options & options) {
    json params = {{"text", read_text(options)}, {"client", "utts-cli"}};
    if (!options.model.empty()) params["model"] = options.model;
    if (!options.voice.empty()) params["voice"] = options.voice;
    if (!options.language.empty()) params["language"] = options.language;
    if (!options.speed.empty()) params["speed"] = std::atof(options.speed.c_str());
    if (!options.volume.empty()) params["volume"] = std::atof(options.volume.c_str());
    if (!options.seed.empty()) params["seed"] = std::atoll(options.seed.c_str());
    // Someone is waiting to hear this, unless it only goes to a file.
    params["priority"] = !options.priority.empty() ? options.priority : (options.no_play ? "normal" : "interactive");
    if (options.markdown || ends_with(options.file, ".md")) params["input_format"] = "markdown";
    if (options.no_play) params["streaming"] = false;  // only the file matters: fewer, longer segments

    const bool play = !options.no_play;
    const bool save = !options.out.empty();
    if (!play && !save) throw Error(ErrorCode::InvalidArgument, "--no-play needs --out <file>");

    auto client = connect(options);
    audio_out::Player player;
    std::vector<int16_t> recorded;
    int sample_rate = 0;
    int channel_count = 1;
    std::atomic<bool> interrupted{false};
    apps::on_interrupt([&] {
        interrupted.store(true);
        player.stop();     // silence now
        client->cancel();  // and stop the service working on it
    });

    ipc::Client::Handlers handlers;
    handlers.on_start = [&](int rate, int channels) {
        sample_rate = rate;
        channel_count = channels;
        if (play) player.open(rate, channels);
    };
    handlers.on_audio = [&](const int16_t * samples, size_t count) {
        if (save) recorded.insert(recorded.end(), samples, samples + count);
        if (play && !player.write(samples, count)) return false;
        return !interrupted.load();
    };
    const json stats = client->synthesize(params, handlers);
    if (play && !interrupted.load()) player.drain();
    player.close();

    std::string extension = options.out.size() >= 4 ? options.out.substr(options.out.size() - 4) : std::string();
    for (char & c : extension) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (save && !recorded.empty() && extension == ".mp3") {
        const std::vector<uint8_t> mp3 = audio::make_mp3(sample_rate, channel_count, recorded.data(),
                                                         recorded.size() / static_cast<size_t>(std::max(channel_count, 1)));
        std::ofstream file(apps::utf8_path(options.out), std::ios::binary | std::ios::trunc);
        if (!file) throw Error(ErrorCode::IoError, "cannot write " + options.out);
        file.write(reinterpret_cast<const char *>(mp3.data()), static_cast<std::streamsize>(mp3.size()));
        if (!file.flush()) throw Error(ErrorCode::IoError, "cannot write " + options.out);
    } else if (save && !recorded.empty()) {
        // 44-byte PCM16 WAV header, then the samples.
        const uint32_t data_bytes = static_cast<uint32_t>(recorded.size() * sizeof(int16_t));
        const uint32_t rate = static_cast<uint32_t>(sample_rate);
        std::ofstream file(apps::utf8_path(options.out), std::ios::binary | std::ios::trunc);
        if (!file) throw Error(ErrorCode::IoError, "cannot write " + options.out);
        const auto u32 = [&file](uint32_t value) { file.write(reinterpret_cast<const char *>(&value), 4); };
        const auto u16 = [&file](uint16_t value) { file.write(reinterpret_cast<const char *>(&value), 2); };
        file.write("RIFF", 4);
        u32(data_bytes + 36);
        file.write("WAVEfmt ", 8);
        u32(16);
        u16(1);
        u16(1);
        u32(rate);
        u32(rate * 2);
        u16(2);
        u16(16);
        file.write("data", 4);
        u32(data_bytes);
        file.write(reinterpret_cast<const char *>(recorded.data()), data_bytes);
    }
    if (options.stats) {
        std::fprintf(stderr,
                     "model %s, voice %s, backend %s\n%.1f s of audio in %d segment(s); first audio after %.0f ms "
                     "(model load %.0f ms); inference %.0f ms, RTF %.3f\n",
                     stats.value("model", "").c_str(), stats.value("voice", "").c_str(), stats.value("backend", "").c_str(),
                     stats.value("audio_ms", 0.0) / 1000.0, stats.value("segments", 0), stats.value("first_audio_ms", 0.0),
                     stats.value("load_ms", 0.0), stats.value("synth_ms", 0.0), stats.value("rtf", 0.0));
    }
    if (interrupted.load() || stats.value("cancelled", false)) return kExitInterrupted;
    return kExitOk;
}

// What a download is doing, for a program that started `utts pull` and shows its progress, an
// installer for one: lines of name=value in a file that is replaced whole each time.
void write_status(const std::filesystem::path & file, const std::vector<std::pair<std::string, std::string>> & values) {
    if (file.empty()) return;
    std::filesystem::path fresh = file;
    fresh += ".new";
    {
        std::ofstream out(fresh, std::ios::binary | std::ios::trunc);
        for (const auto & [name, value] : values) {
            std::string line = value;
            std::replace(line.begin(), line.end(), '\n', ' ');
            std::replace(line.begin(), line.end(), '\r', ' ');
            out << name << '=' << line << '\n';
        }
    }
    // Whoever reads it may have it open at this moment: the next change gets there.
    std::error_code ec;
    std::filesystem::rename(fresh, file, ec);
}

// Asks the service to download models and follows each one to its end. Ctrl+C stops the
// download; what was received is kept, and the next pull goes on from there.
int pull(const Options & options) {
    if (options.cancel) {
        // Every download, whoever started it: another `utts pull` that is waiting ends with it.
        const json result = connect(options)->call("cancel_download");
        std::printf("stopped %d download(s)\n", result.value("cancelled", 0));
        return kExitOk;
    }
    std::vector<std::string> wanted = options.positional;
    if (wanted.empty()) wanted.push_back(options.model);  // none named: the default model
    const std::filesystem::path status_file = options.status_file.empty() ? std::filesystem::path() : apps::utf8_path(options.status_file);
    std::unique_ptr<ipc::Client> client;
    try {
        client = connect(options);
    } catch (const Error & e) {
        // Whoever follows the file is told how it ended also when the service was never reached.
        write_status(status_file, {{"state", "failed"}, {"error", e.what()}});
        throw;
    }
    const bool show = !options.as_json;
    std::atomic<bool> interrupted{false};
    apps::on_interrupt([&] { interrupted.store(true); });

    for (size_t index = 0; index < wanted.size(); ++index) {
        const auto report = [&](const json & status, const std::string & state, const std::string & error = {}) {
            write_status(status_file, {{"state", state},
                                       {"model", status.value("model", wanted[index])},
                                       {"index", std::to_string(index + 1)},
                                       {"count", std::to_string(wanted.size())},
                                       {"bytes_done", std::to_string(static_cast<uint64_t>(status.value("bytes_done", 0.0)))},
                                       {"bytes_total", std::to_string(static_cast<uint64_t>(status.value("bytes_total", 0.0)))},
                                       {"bytes_per_second", std::to_string(static_cast<uint64_t>(status.value("bytes_per_second", 0.0)))},
                                       {"error", error}});
        };
        json params = json::object();
        if (!wanted[index].empty()) params["model"] = wanted[index];
        json status;
        try {
            status = client->call("download", params);
        } catch (const Error & e) {
            report(json::object(), "failed", e.what());
            throw;
        }
        const std::string id = status.value("model", "");
        if (status.value("state", "") == "done") {
            if (options.as_json) {
                std::puts(status.dump(2).c_str());
            } else {
                std::printf("%s is already installed\n", id.c_str());
            }
            report(status, index + 1 == wanted.size() ? "done" : "downloading");
            continue;
        }

        if (show) {
            // Where it comes from and under which license, before the first byte arrives.
            std::string source;
            std::string license;
            const json listed = client->call("models");
            for (const json & entry : listed.value("models", json::array())) {
                if (entry.value("id", "") != id) continue;
                source = entry.value("source", "");
                const json terms = entry.value("license", json::object());
                license = terms.value("spdx", "");
                // A license that is not simply permissive says so here, with where to read it.
                const std::string commercial = terms.value("commercial_use", "");
                if (!license.empty() && commercial != "yes") {
                    license += commercial == "no" ? ", no commercial use" : commercial == "conditional" ? ", commercial use with conditions" : "";
                    if (!terms.value("url", "").empty()) license += ": " + terms.value("url", "");
                }
            }
            std::printf("downloading %s (%s)%s%s\n", id.c_str(), megabytes(status.value("bytes_total", 0.0) / 1e6).c_str(),
                        source.empty() ? "" : " from ", source.c_str());
            if (!license.empty()) std::printf("license: %s\n", license.c_str());
        }
        bool cancel_sent = false;
        for (;;) {
            const std::string state = status.value("state", "");
            const double done = status.value("bytes_done", 0.0);
            const double total = status.value("bytes_total", 0.0);
            if (show) {
                std::fprintf(stderr, "\r  %3.0f %%  %7.1f / %.1f MB  %5.1f MB/s  %-12s", total > 0 ? 100.0 * done / total : 0.0,
                             done / 1e6, total / 1e6, status.value("bytes_per_second", 0.0) / 1e6, state.c_str());
                std::fflush(stderr);
            }
            if (state != "queued" && state != "downloading" && state != "verifying") break;
            report(status, state);
            if (interrupted.load() && !cancel_sent) {
                client->call("cancel_download", {{"model", id}});
                cancel_sent = true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            status = json();
            for (const json & entry : client->call("downloads").value("downloads", json::array())) {
                if (entry.value("model", "") == id) status = entry;
            }
            if (status.is_null()) throw Error(ErrorCode::Internal, "the service lost track of the download");
        }
        if (show) std::fputc('\n', stderr);
        if (options.as_json) std::puts(status.dump(2).c_str());
        const std::string state = status.value("state", "");
        if (state == "done") {
            if (show) std::printf("%s is installed\n", id.c_str());
            report(status, index + 1 == wanted.size() ? "done" : "downloading");
            continue;
        }
        if (state == "cancelled") {
            if (show) std::puts("cancelled; 'utts pull' goes on from where it stopped");
            report(status, "cancelled");
            return kExitInterrupted;
        }
        const std::string error = status.value("error", json::object()).value("message", "the download failed");
        report(status, "failed", error);
        std::fprintf(stderr, "utts: %s\n", error.c_str());
        return kExitFailure;
    }
    return kExitOk;
}

void print_config(const json & settings) {
    const std::string backend = settings.value("backend", "");
    const json engine_backends = settings.value("engine_backends", json::array());
    std::printf("default_model        %s\n", settings.value("default_model", "").c_str());
    std::printf("models_dir           %s\n", settings.value("models_dir", "").c_str());
    // Other folders models are looked for in; nothing is installed into those.
    const json dirs = settings.value("model_dirs", json::array());
    for (size_t i = 1; i < dirs.size(); ++i) std::printf("                     also looked for in %s\n", dirs[i].get<std::string>().c_str());
    std::printf("backend              %s\n", backend.c_str());
    // Asking for a backend the engine library was not built with is not an error: models are
    // then loaded on the CPU. Say so here, where the setting is read.
    if (backend != "best" && std::find(engine_backends.begin(), engine_backends.end(), backend) == engine_backends.end()) {
        std::printf("                     this engine library has %s only: models are loaded on the cpu\n", join(engine_backends).c_str());
    }
    std::printf("device               %d\n", settings.value("device", 0));
    if (settings.value("threads", 0) == 0) {
        std::printf("threads              0 (automatic: %d)\n", settings.value("effective_threads", 0));
    } else {
        std::printf("threads              %d\n", settings.value("threads", 0));
    }
    std::printf("max_loaded_models    %d%s\n", settings.value("max_loaded_models", 0),
                settings.value("max_loaded_models", 0) == 0 ? " (no limit)" : "");
    std::printf("idle_unload_seconds  %d%s\n", settings.value("idle_unload_seconds", 0),
                settings.value("idle_unload_seconds", 0) == 0 ? " (models stay loaded)" : "");
    std::printf("min_free_memory_mb   %d\n", settings.value("min_free_memory_mb", 0));
    const std::string file = settings.value("file", "");
    std::printf("\nKept in %s\n", file.empty() ? "no file: changes last until the service stops" : file.c_str());

    // What a change of the models folder did with the models.
    if (!settings.contains("models_moved")) return;
    const json & moved = settings["models_moved"];
    if (!moved.value("changed", false)) {
        std::puts("\nThat was the models folder already.");
        return;
    }
    const json ids = moved.value("moved", json::array());
    if (ids.empty()) {
        std::printf("\nModels are installed in %s from now on.\n", moved.value("to", "").c_str());
    } else {
        std::printf("\nMoved to %s: %s (%s)\n", moved.value("to", "").c_str(), join(ids).c_str(),
                    megabytes(moved.value("bytes", 0.0) / 1e6).c_str());
    }
    for (const auto & left : moved.value("left", json::array())) {
        std::printf("Left in %s: %s (%s)\n", moved.value("from", "").c_str(), left.value("model", "").c_str(),
                    left.value("reason", "").c_str());
    }
}

// utts config [<setting> <value> | <setting>=<value>]...
int config(const Options & options) {
    enum Kind { Text, Number, Folder };
    static const std::pair<const char *, Kind> kSettings[] = {
        {"default_model", Text},       {"backend", Text},               {"device", Number},
        {"threads", Number},           {"max_loaded_models", Number},   {"idle_unload_seconds", Number},
        {"min_free_memory_mb", Number}, {"models_dir", Folder},
    };
    bool moves_models = false;
    json changes = json::object();
    const std::vector<std::string> & words = options.positional;
    // One setting and no value: what it is, on a line of its own, for a script to read.
    if (words.size() == 1 && words[0].find('=') == std::string::npos) {
        std::string key = words[0];
        std::replace(key.begin(), key.end(), '-', '_');
        const json settings = connect(options)->call("config");
        const auto value = settings.find(key);
        if (value == settings.end() || value->is_structured()) {
            std::fprintf(stderr, "utts config: there is no setting '%s'\n", key.c_str());
            return kExitUsage;
        }
        std::puts(value->is_string() ? value->get<std::string>().c_str() : value->dump().c_str());
        return kExitOk;
    }
    for (size_t i = 0; i < words.size(); ++i) {
        std::string key = words[i];
        std::string value;
        if (const size_t equals = key.find('='); equals != std::string::npos) {
            value = key.substr(equals + 1);
            key.resize(equals);
        } else if (i + 1 < words.size()) {
            value = words[++i];
        } else {
            std::fprintf(stderr, "utts config: %s needs a value\n", key.c_str());
            return kExitUsage;
        }
        std::replace(key.begin(), key.end(), '-', '_');
        const auto setting = std::find_if(std::begin(kSettings), std::end(kSettings), [&](const auto & known) { return key == known.first; });
        if (setting == std::end(kSettings)) {
            std::string names;
            for (const auto & known : kSettings) names += std::string(names.empty() ? "" : ", ") + known.first;
            std::fprintf(stderr, "utts config: there is no setting '%s'. The settings are: %s\n", key.c_str(), names.c_str());
            return kExitUsage;
        }
        if (setting->second == Folder) {
            // A folder named from where this command was typed means that folder, not one the
            // service would have to guess at.
            std::error_code ec;
            const std::filesystem::path folder = std::filesystem::absolute(apps::utf8_path(value), ec);
            if (ec || value.empty()) {
                std::fprintf(stderr, "utts config: %s needs a folder, not '%s'\n", key.c_str(), value.c_str());
                return kExitUsage;
            }
            changes[key] = utf8_of(folder.lexically_normal());
            moves_models = true;
        } else if (setting->second == Number) {
            int number = 0;
            const auto parsed = std::from_chars(value.data(), value.data() + value.size(), number);
            if (parsed.ec != std::errc() || parsed.ptr != value.data() + value.size()) {
                std::fprintf(stderr, "utts config: %s needs a whole number, not '%s'\n", key.c_str(), value.c_str());
                return kExitUsage;
            }
            changes[key] = number;
        } else {
            changes[key] = value;
        }
    }
    auto client = connect(options);
    // Moving the models to another drive lasts as long as copying them.
    const json settings =
        changes.empty() ? client->call("config") : client->call("set_config", changes, moves_models ? 4 * 3600 * 1000 : 30000);
    if (options.as_json) {
        std::puts(settings.dump(2).c_str());
    } else {
        print_config(settings);
    }
    return kExitOk;
}

int run(const Options & options) {
    const std::string & command = options.command;
    if (command == "speak" || command == "say") return speak(options);
    if (command == "pull") return pull(options);
    if (command == "config") return config(options);

    if (command == "start") {
        auto client = connect(options);
        std::printf("service running (pid %d)\n", client->server_info().value("pid", 0));
        return kExitOk;
    }
    if (command == "stop") {
        Options no_start = options;
        no_start.autostart = false;
        try {
            auto client = connect(no_start);
            const json status = client->call("status");
            if (options.own) {
                // An installer that replaces or removes this copy of the program stops its
                // service, and leaves alone one that somebody runs from another folder. That
                // is all it wanted, so it is not told of a failure.
                if (const auto folder = other_copy(*client)) {
                    std::printf("the service that is running belongs to another copy of the program%s%s; it was left alone\n",
                                folder->empty() ? "" : ", in ", folder->c_str());
                    return kExitOk;
                }
            }
            ProcessWatch process(status.value("pid", 0));
            client->call("shutdown");
            client.reset();
            if (!process.gone_within(20000)) {
                std::fprintf(stderr, "utts: the service was told to stop and is still running\n");
                return kExitFailure;
            }
            std::puts("service stopped");
        } catch (const Error & e) {
            if (e.code() != ErrorCode::NotConnected) throw;
            std::puts("service is not running");
        }
        return kExitOk;
    }

    json params = json::object();
    std::string method = command;
    if (command == "voices") {
        if (!options.model.empty()) params["model"] = options.model;
        if (!options.language.empty()) params["language"] = options.language;
    } else if (command == "load" || command == "unload") {
        const std::string model = !options.positional.empty() ? options.positional.front() : options.model;
        if (!model.empty()) params["model"] = model;
    } else if (command == "rm" && options.all) {
        // Each model is asked of the service by name, as one would be: it deletes what it
        // installed in its own folder and nothing else.
        auto client = connect(options);
        double freed = 0;
        int deleted = 0;
        for (const json & model : client->call("models").value("models", json::array())) {
            const std::string id = model.value("id", "");
            try {
                const double bytes = client->call("remove", {{"model", id}}).value("bytes_freed", 0.0);
                if (bytes > 0) ++deleted;
                freed += bytes;
            } catch (const Error & e) {
                std::fprintf(stderr, "utts: %s was not deleted: %s\n", id.c_str(), e.what());
            }
        }
        std::printf("deleted %d model(s) (%s freed)\n", deleted, megabytes(freed / 1e6).c_str());
        return kExitOk;
    } else if (command == "rm") {
        const std::string model = !options.positional.empty() ? options.positional.front() : options.model;
        if (model.empty()) {
            std::fprintf(stderr, "utts rm needs the model to delete; 'utts models' lists them\n");
            return kExitUsage;
        }
        method = "remove";
        params["model"] = model;
    } else if (command != "models" && command != "languages" && command != "devices" && command != "memory" &&
               command != "metrics" && command != "status" && command != "cancel" && command != "refresh") {
        std::fprintf(stderr, "unknown command: %s\n\n", command.c_str());
        print_usage();
        return kExitUsage;
    }

    auto client = connect(options);
    // Loading a large model can take a while.
    const json result = client->call(method, params, command == "load" ? 600000 : 30000);
    if (options.as_json) {
        std::puts(result.dump(2).c_str());
    } else if (command == "voices") {
        print_voices(result);
    } else if (command == "models") {
        print_models(result);
    } else if (command == "languages") {
        print_languages(result);
    } else if (command == "status") {
        print_status(result);
    } else if (command == "memory") {
        print_memory(result);
    } else if (command == "devices") {
        print_devices(result);
    } else if (command == "metrics") {
        print_metrics(result);
    } else if (command == "load") {
        std::printf("loaded %s on %s in %.0f ms\n", result.value("loaded", "").c_str(), result.value("backend", "").c_str(),
                    result.value("load_ms", 0.0));
    } else if (command == "unload") {
        std::printf("unloaded %d model(s)\n", result.value("unloaded", 0));
    } else if (command == "cancel") {
        std::printf("cancelled %d request(s)\n", result.value("cancelled", 0));
    } else if (command == "refresh") {
        std::printf("%d model(s) installed\n", result.value("installed", 0));
    } else if (command == "rm") {
        std::printf("deleted %s (%s freed)\n", result.value("model", "").c_str(),
                    megabytes(result.value("bytes_freed", 0.0) / 1e6).c_str());
    }
    return kExitOk;
}

}  // namespace

int main(int argc, char ** argv) {
    Options options;
    apps::ArgReader args(apps::utf8_args(argc, argv));
    bool ok = true;
    while (!args.done() && ok) {
        const std::string arg = args.next();
        if (arg == "--help" || arg == "-h") {
            print_usage();
            return kExitOk;
        } else if (arg == "--version") {
            std::puts(UTTS_VERSION_STRING);
            return kExitOk;
        } else if (arg == "--endpoint") options.endpoint = args.value(ok);
        else if (arg == "--no-autostart") options.autostart = false;
        else if (arg == "--json") options.as_json = true;
        else if (arg == "-m" || arg == "--model") options.model = args.value(ok);
        else if (arg == "-v" || arg == "--voice") options.voice = args.value(ok);
        else if (arg == "-l" || arg == "--language") options.language = args.value(ok);
        else if (arg == "-s" || arg == "--speed") options.speed = args.value(ok);
        else if (arg == "--volume") options.volume = args.value(ok);
        else if (arg == "--seed") options.seed = args.value(ok);
        else if (arg == "--priority") options.priority = args.value(ok);
        else if (arg == "-f" || arg == "--file") options.file = args.value(ok);
        else if (arg == "-o" || arg == "--out") options.out = args.value(ok);
        else if (arg == "--no-play") options.no_play = true;
        else if (arg == "--markdown") options.markdown = true;
        else if (arg == "--stats") options.stats = true;
        else if (arg == "--own") options.own = true;
        else if (arg == "--cancel") options.cancel = true;
        else if (arg == "--all") options.all = true;
        else if (arg == "--status-file") options.status_file = args.value(ok);
        else if (arg.size() > 1 && arg[0] == '-' && arg != "-") {
            std::fprintf(stderr, "unknown option: %s\n", arg.c_str());
            ok = false;
        } else if (options.command.empty()) options.command = arg;
        else options.positional.push_back(arg);
    }
    if (!ok || options.command.empty()) {
        print_usage();
        return kExitUsage;
    }

    try {
        return run(options);
    } catch (const OtherCopy & e) {
        std::fprintf(stderr, "utts: %s; nothing was done\n", e.what());
        return kExitOtherCopy;
    } catch (const Error & e) {
        std::fprintf(stderr, "utts: %s\n", e.what());
        if (e.code() == ErrorCode::NotConnected) {
            std::fprintf(stderr, "      start it with 'utts start', or run utts-service.\n");
        } else if (e.code() == ErrorCode::ModelNotInstalled) {
            std::fprintf(stderr, "      'utts models' shows what is installed and where models are looked for.\n");
        }
        return kExitFailure;
    } catch (const std::exception & e) {
        std::fprintf(stderr, "utts: %s\n", e.what());
        return kExitFailure;
    }
}
