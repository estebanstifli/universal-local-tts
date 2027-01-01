#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace utts {

// Checking the computer. A model is loaded and speaks on everything the engine can run it on
// here, the processor and each graphics card, and what each took is written down: which of them
// is the fastest is not something the names of the parts tell. Each is tried in a process of its
// own (see MeasureJob in config.h), because a driver that does not get on with the engine stops
// the program it is in.

// One way of running a model: settings of the service, with the card they name.
struct CheckTarget {
    std::string backend = "cpu";
    int device = 0;    // of the backend, as the engine counts them; nothing for the processor
    int threads = 0;   // processor threads
    std::string name;  // of the card; empty for the processor
    std::string kind;  // "gpu" or "igpu" (see EngineDevice); empty for the processor

    bool on_processor() const { return backend == "cpu"; }
    bool same_as(const CheckTarget & other) const {
        if (backend != other.backend) return false;
        return on_processor() ? threads == other.threads : device == other.device;
    }
};

struct CheckResult {
    CheckTarget target;
    // Why there are no figures: the engine refused, ran the model somewhere else, or stopped
    // the program.
    std::string error;
    std::string backend;        // what the model really ran on
    double load_ms = 0;
    double first_synth_ms = 0;  // a first sentence, which on a graphics card is the slow one
    double first_audio_ms = 0;  // and how long that sentence lasts
    double synth_ms = 0;        // the text after it
    double audio_ms = 0;
    double memory_mb = 0;       // the most the process held

    bool ok() const { return error.empty() && audio_ms > 0 && synth_ms > 0; }
    // How long a second of speech takes to make once the model has spoken before, in seconds.
    // Under 1 the model is faster than the playback. 0 when there are no figures.
    double rtf() const { return ok() ? synth_ms / audio_ms : 0; }
};

struct CheckReport {
    enum class State { None, Running, Done, Cancelled, Failed };

    State state = State::None;
    std::string error;    // why it failed, or what it gave way to
    std::string model;
    std::string voice;
    std::string at;       // when it ended, UTC, ISO 8601
    std::string engine;   // the engine and the version of this program that did it
    std::string program;
    // The settings it was started with, and which of the results is what they came to.
    std::string backend;
    int device = -1;
    int threads = 0;
    int current = -1;
    size_t steps = 0;     // how many ways there are to try
    CheckTarget running;  // the one that is being tried, while it runs
    std::vector<CheckResult> results;
    int best = -1;        // the fastest of them, see fastest()
};

const char * to_string(CheckReport::State state) noexcept;

// The result to recommend, or -1 when nothing spoke. The fastest, with two reservations. A card
// is chosen over the processor only when it is a fifth faster: the processor needs no driver,
// is there on every start and leaves the card to whatever else uses it. And of two numbers of
// processor threads the one that comes first, which is the service's own choice, stays unless
// the other is a twentieth faster: less than that is not a difference that was measured.
int fastest(const std::vector<CheckResult> & results);

// What one process measured, for the one that started it. load_measurement throws Error for a
// file that is not there or is not one of these.
void save_measurement(const std::filesystem::path & file, const CheckResult & result);
CheckResult load_measurement(const std::filesystem::path & file);
// The last check that ended, kept between runs of the service. An empty report when there is
// none that can be read.
void save_check(const std::filesystem::path & file, const CheckReport & report);
CheckReport load_check(const std::filesystem::path & file);

}  // namespace utts
