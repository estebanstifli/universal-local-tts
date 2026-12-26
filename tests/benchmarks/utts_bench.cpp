// Measures the real inference path of the service: model load, time to first audio, real-time
// factor, memory and cancellation. Every number it prints was measured in this run; nothing is
// estimated. Results go to stdout as Markdown so they can be pasted into BENCHMARKS.md.
//
//   utts_bench --models-dir <dir> [--model kokoro-82m] [--voice af_heart] [--backend cpu]
//              [--threads 1,2,4,8] [--runs 3] [--catalog <models.json>]
//              [--session-option key=value]...

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "utts/core/audio/pcm.h"
#include "utts/core/config.h"
#include "utts/core/inference/engine.h"
#include "utts/core/log.h"
#include "utts/core/models/catalog.h"
#include "utts/core/platform/platform.h"
#include "utts/core/service/tts_service.h"

using namespace utts;
using Clock = std::chrono::steady_clock;

namespace {

struct Options {
    std::string models_dir;
    std::string catalog;
    std::string model;
    std::string voice;
    std::string backend = "cpu";
    std::vector<int> threads;
    int runs = 3;
    std::map<std::string, std::string> session_options;  // override the catalog's, for tuning
};

const char * kShort = "The meeting starts at nine tomorrow.";
const char * kLong =
    "The meeting starts at nine tomorrow morning, so please bring the printed report with you. We will go through "
    "the budget first, then the schedule for the next quarter, and finally the open questions from last week.";

double ms_since(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

double median(std::vector<double> values) {
    if (values.empty()) return 0;
    std::sort(values.begin(), values.end());
    const size_t mid = values.size() / 2;
    return values.size() % 2 ? values[mid] : (values[mid - 1] + values[mid]) / 2;
}

struct Run {
    double first_audio_ms = 0;  // submit -> first PCM in the consumer's hands
    double total_ms = 0;
    double audio_ms = 0;
    double synth_ms = 0;
    double load_ms = 0;
    double stall_ms = 0;  // silence a listener would sit through after playback started
    uint32_t segments = 0;
    bool ok = false;
    std::string error;
};

// `streaming` is what a player asks for: audio as early as possible. Without it the service plans
// the fewest, longest segments, which is what a file export wants.
Run speak(TtsService & service, const Options & options, const std::string & text, bool streaming) {
    SynthesisRequest request;
    request.text = text;
    request.model = options.model;
    request.voice = options.voice;
    request.streaming = streaming;
    request.seed = 1234;
    Run run;
    const auto start = Clock::now();
    auto job = service.submit(request);
    SynthesisJob::Item item;
    int sample_rate = 0;
    double playhead_ms = 0;  // when a player that started at the first audio runs out of it
    while (job->next(item)) {
        if (item.kind == SynthesisJob::Kind::Start) sample_rate = item.format.sample_rate;
        if (item.kind == SynthesisJob::Kind::Audio) {
            const double now = ms_since(start);
            if (run.first_audio_ms == 0) {
                run.first_audio_ms = now;
                playhead_ms = now;
            }
            if (now > playhead_ms) {
                run.stall_ms += now - playhead_ms;
                playhead_ms = now;
            }
            playhead_ms += audio::frames_to_ms(item.pcm.size(), sample_rate);
        }
        if (item.kind == SynthesisJob::Kind::End) {
            run.total_ms = ms_since(start);
            run.audio_ms = item.stats.audio_ms;
            run.synth_ms = item.stats.synth_ms;
            run.load_ms = item.stats.load_ms;
            run.segments = item.stats.segments;
            run.ok = true;
            break;
        }
        if (item.kind == SynthesisJob::Kind::Error) {
            run.error = item.message;
            break;
        }
    }
    return run;
}

std::vector<int> parse_int_list(const std::string & text) {
    std::vector<int> values;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t comma = text.find(',', pos);
        if (comma == std::string::npos) comma = text.size();
        const int value = std::atoi(text.substr(pos, comma - pos).c_str());
        if (value > 0) values.push_back(value);
        pos = comma + 1;
    }
    return values;
}

bool parse(int argc, char ** argv, Options & options) {
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        const auto value = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (arg == "--models-dir") options.models_dir = value();
        else if (arg == "--catalog") options.catalog = value();
        else if (arg == "--model") options.model = value();
        else if (arg == "--voice") options.voice = value();
        else if (arg == "--backend") options.backend = value();
        else if (arg == "--threads") options.threads = parse_int_list(value());
        else if (arg == "--runs") options.runs = std::max(1, std::atoi(value().c_str()));
        else if (arg == "--session-option") {
            const std::string pair = value();
            const size_t equals = pair.find('=');
            if (equals == std::string::npos) return false;
            options.session_options[pair.substr(0, equals)] = pair.substr(equals + 1);
        }
        else {
            std::fprintf(stderr, "unknown argument: %s\n", arg.c_str());
            return false;
        }
    }
    if (options.models_dir.empty()) {
        if (const char * env = std::getenv("UTTS_TEST_MODELS_DIR")) options.models_dir = env;
    }
    return !options.models_dir.empty();
}

double mib(uint64_t bytes) { return static_cast<double>(bytes) / (1024.0 * 1024.0); }

}  // namespace

int main(int argc, char ** argv) {
    Options options;
    if (!parse(argc, argv, options)) {
        std::fprintf(stderr, "usage: utts_bench --models-dir <dir> [--model id] [--voice id] [--backend cpu] "
                             "[--threads 1,2,4,8] [--runs 3] [--catalog models.json] "
                             "[--session-option key=value]...\n");
        return 2;
    }
    log::set_level(log::Level::Error);

    const auto catalog_path = options.catalog.empty() ? platform::executable_dir() / "catalog" / "models.json"
                                                      : platform::path_from_utf8(options.catalog);
    std::shared_ptr<Catalog> catalog;
    try {
        if (options.session_options.empty()) {
            catalog = Catalog::from_file(catalog_path);
        } else {
            // Tuning run: same catalog, with the given session options added to every model.
            std::ifstream file(catalog_path, std::ios::binary);
            if (!file) throw Error(ErrorCode::IoError, "cannot open the catalog");
            nlohmann::json root = nlohmann::json::parse(file, nullptr, true, true);
            for (auto & entry : root["models"]) {
                for (const auto & [key, value] : options.session_options) entry["session_options"][key] = value;
            }
            catalog = Catalog::from_text(root.dump());
        }
        catalog->set_model_roots({platform::path_from_utf8(options.models_dir)});
    } catch (const Error & e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
    if (options.model.empty()) options.model = catalog->default_model();
    const auto model = catalog->find_model(options.model);
    if (!model || !model->installed) {
        std::fprintf(stderr, "model '%s' is not installed in %s\n", options.model.c_str(), options.models_dir.c_str());
        return 1;
    }
    if (options.threads.empty()) options.threads = {ServiceConfig{}.effective_threads()};

    const platform::MemoryInfo system = platform::system_memory();
    std::printf("Model `%s` (%s, %s), voice `%s`, backend `%s`, %d run(s) per text.\n", model->id.c_str(),
                model->family.c_str(), model->precision.c_str(),
                options.voice.empty() ? model->default_voice.c_str() : options.voice.c_str(), options.backend.c_str(),
                options.runs);
    for (const auto & [key, value] : options.session_options) std::printf("Session option `%s=%s`.\n", key.c_str(), value.c_str());
    std::printf("Host: %u physical cores, %.0f GiB RAM. Engine: %s.\n\n", platform::physical_core_count(),
                mib(system.total_bytes) / 1024.0, make_audiocpp_engine()->version().c_str());

    const platform::ProcessMemory idle = platform::process_memory();
    std::printf("Process before any model is loaded: %.0f MiB resident, %.0f MiB private.\n\n", mib(idle.resident_bytes),
                mib(idle.private_bytes));

    const std::string paragraph = std::string(kLong) + " " + kLong + " " + kLong;
    std::printf("| Threads | Load ms | Cold first audio ms | First audio ms, short | First audio ms, paragraph | "
                "Stall ms, paragraph | Segments, paragraph | RTF streamed, paragraph | RTF whole, short | RTF whole, long | "
                "Private MiB loaded | Private MiB after unload | Cancel ms |\n");
    std::printf("| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |\n");

    for (const int threads : options.threads) {
        ServiceConfig config;
        config.backend = options.backend;
        config.threads = threads;
        config.idle_unload_seconds = 0;
        TtsService service(make_audiocpp_engine(), catalog, config);

        // Cold: the request pays for loading the model.
        const Run cold = speak(service, options, kShort, true);
        if (!cold.ok) {
            std::fprintf(stderr, "synthesis failed: %s\n", cold.error.c_str());
            return 1;
        }
        const platform::ProcessMemory loaded = platform::process_memory();

        std::vector<double> first_short, first_paragraph, stall, segments, rtf_streamed, rtf_short, rtf_long;
        for (int run = 0; run < options.runs; ++run) {
            const Run a = speak(service, options, kShort, true);
            const Run b = speak(service, options, paragraph, true);
            const Run c = speak(service, options, kShort, false);
            const Run d = speak(service, options, kLong, false);
            if (!a.ok || !b.ok || !c.ok || !d.ok) {
                std::fprintf(stderr, "synthesis failed\n");
                return 1;
            }
            first_short.push_back(a.first_audio_ms);
            first_paragraph.push_back(b.first_audio_ms);
            stall.push_back(b.stall_ms);
            segments.push_back(b.segments);
            rtf_streamed.push_back(b.synth_ms / b.audio_ms);
            rtf_short.push_back(c.synth_ms / c.audio_ms);
            rtf_long.push_back(d.synth_ms / d.audio_ms);
        }

        // Cancellation: how long until the consumer is told, measured from the cancel call made
        // right after the first audio of a long request.
        std::vector<double> cancel_ms;
        for (int run = 0; run < options.runs; ++run) {
            SynthesisRequest request;
            request.text = paragraph;
            request.model = options.model;
            request.voice = options.voice;
            auto job = service.submit(request);
            SynthesisJob::Item item;
            while (job->next(item) && item.kind != SynthesisJob::Kind::Audio) {}
            const auto start = Clock::now();
            job->cancel();
            while (job->next(item) && item.kind != SynthesisJob::Kind::End) {}
            cancel_ms.push_back(ms_since(start));
        }
        // Let the discarded in-flight segment finish before measuring memory.
        while (service.metrics().active_jobs > 0) std::this_thread::sleep_for(std::chrono::milliseconds(20));

        const platform::ProcessMemory peak = platform::process_memory();
        service.unload_all();
        const platform::ProcessMemory unloaded = platform::process_memory();

        std::printf("| %d | %.0f | %.0f | %.0f | %.0f | %.0f | %.0f | %.3f | %.3f | %.3f | %.0f | %.0f | %.2f |\n", threads,
                    cold.load_ms, cold.first_audio_ms, median(first_short), median(first_paragraph), median(stall),
                    median(segments), median(rtf_streamed), median(rtf_short), median(rtf_long),
                    mib(std::max(loaded.private_bytes, peak.private_bytes)), mib(unloaded.private_bytes),
                    median(cancel_ms));
        std::fflush(stdout);
    }
    std::printf("\nRTF = inference time / duration of the audio delivered (lower is faster; below 1 is faster than real "
                "time).\nTexts: short %zu, long %zu, paragraph %zu characters. \"Streamed\" requests are planned for an "
                "early first audio, \"whole\" ones for the fewest inference calls. \"Stall\" is the silence a listener "
                "would sit through after playback of the paragraph started, because the next audio was not ready. "
                "Medians of the runs.\n",
                std::string(kShort).size(), std::string(kLong).size(), paragraph.size());
    return 0;
}
