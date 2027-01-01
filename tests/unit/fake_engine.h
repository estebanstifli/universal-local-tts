#pragma once

// Test-only engine. It exists so scheduler behaviour (ordering, cancellation, residency) can be
// asserted deterministically and without model weights. It is never linked into a shipped binary;
// real audio is covered by tests/integration against audio.cpp.

#include <functional>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "utts/core/error.h"
#include "utts/core/inference/engine.h"

namespace utts::test {

// How a family of models behaves, for the tests of what the service finds out when it prepares
// a model. A family that is not described takes any request.
struct FakeFamily {
    std::vector<std::string> voices;     // not empty: a request names one of these, or brings a recording
    std::vector<std::string> languages;  // not empty: a request that names another language is refused
    bool refuses_language = false;       // a request that names a language at all is refused
    bool clones = false;                 // speaks with the voice of a recording
    bool own_voice = true;               // speaks when the request names no voice and brings no recording
    bool wants_words = false;            // a recording must come with what is said in it
    bool clon_task_only = false;         // speaks under the task "clon" and no other
    std::string entry;                   // not empty: the one file of the package that loads
    bool silent = false;                 // returns silence
    std::string broken_backend;          // a session on this backend cannot be made
    int sample_rate = 0;                 // 0: the fake engine's usual one
    size_t cut_after_frames = 0;         // not 0: stops speaking there, whatever the text
};

struct FakeEngineState {
    static constexpr int kSampleRate = 16000;
    static constexpr int kFramesPerByte = 160;  // 10 ms of audio per byte of text

    std::mutex mutex;
    std::condition_variable changed;

    // Configuration.
    bool native_speed = false;
    int channels = 1;
    std::chrono::milliseconds synth_delay{0};
    // Run on the thread that synthesizes, each time, when a test sets it.
    std::function<void()> while_synthesizing;
    std::chrono::milliseconds load_delay{0};
    std::string fail_on_text;       // synthesize throws when the text contains this
    std::string fail_load_family;   // load_model throws for this family
    size_t max_text_bytes = 0;      // synthesize rejects longer text at once, like a fixed-size model; 0 = no limit
    bool gate_closed = false;       // synthesize blocks while true
    size_t lead_silence_frames = 0; // silence before and after the tone, as real models produce
    size_t tail_silence_frames = 0;
    std::map<std::string, FakeFamily> families;  // by family name
    std::vector<EngineDevice> devices;           // what the engine says it can run on

    // Observations.
    std::vector<std::string> session_tasks;      // the task of each session made, in order
    std::vector<EngineSessionSpec> sessions;     // and all it was made with
    std::vector<std::string> loaded_files;       // the name of the file each load was given

    std::vector<EngineRequest> calls;
    std::vector<std::string> loads;
    int live_models = 0;
    int max_live_models = 0;
    int in_synthesis = 0;
    int max_in_synthesis = 0;
    int waiting_at_gate = 0;

    void close_gate() {
        std::lock_guard lock(mutex);
        gate_closed = true;
    }
    void open_gate() {
        {
            std::lock_guard lock(mutex);
            gate_closed = false;
        }
        changed.notify_all();
    }
    // Blocks until a synthesize call is parked at the gate.
    bool wait_until_blocked(std::chrono::milliseconds timeout = std::chrono::seconds(5)) {
        std::unique_lock lock(mutex);
        return changed.wait_for(lock, timeout, [this] { return waiting_at_gate > 0; });
    }
    size_t call_count() {
        std::lock_guard lock(mutex);
        return calls.size();
    }
    std::vector<EngineRequest> snapshot_calls() {
        std::lock_guard lock(mutex);
        return calls;
    }
    size_t load_count() {
        std::lock_guard lock(mutex);
        return loads.size();
    }
};

class FakeSession final : public IEngineSession {
public:
    FakeSession(std::shared_ptr<FakeEngineState> state, std::string backend, std::string family = {})
        : state_(std::move(state)), backend_(std::move(backend)), family_(std::move(family)) {}

    EngineAudio synthesize(const EngineRequest & request) override {
        std::chrono::milliseconds delay{0};
        {
            std::unique_lock lock(state_->mutex);
            state_->calls.push_back(request);
            state_->in_synthesis += 1;
            state_->max_in_synthesis = std::max(state_->max_in_synthesis, state_->in_synthesis);
            if (state_->gate_closed) {
                state_->waiting_at_gate += 1;
                state_->changed.notify_all();
                state_->changed.wait(lock, [this] { return !state_->gate_closed; });
                state_->waiting_at_gate -= 1;
            }
            delay = state_->synth_delay;
        }
        if (delay.count() > 0) std::this_thread::sleep_for(delay);
        std::function<void()> meanwhile;
        {
            std::lock_guard lock(state_->mutex);
            meanwhile = state_->while_synthesizing;
        }
        if (meanwhile) meanwhile();
        bool fail = false;
        bool too_long = false;
        int channels = 1;
        size_t lead = 0, tail = 0;
        FakeFamily family;
        bool described = false;
        {
            std::lock_guard lock(state_->mutex);
            state_->in_synthesis -= 1;
            if (const auto it = state_->families.find(family_); it != state_->families.end()) {
                family = it->second;
                described = true;
            }
            lead = state_->lead_silence_frames;
            tail = state_->tail_silence_frames;
            fail = !state_->fail_on_text.empty() && request.text.find(state_->fail_on_text) != std::string::npos;
            too_long = state_->max_text_bytes > 0 && request.text.size() > state_->max_text_bytes;
            channels = state_->channels;
        }
        if (too_long) throw Error(ErrorCode::EngineError, "fake engine: input too long");
        if (fail) throw Error(ErrorCode::EngineError, "fake engine failure");
        // What a family refuses, in the order a real one finds it out.
        if (!request.language.empty()) {
            if (family.refuses_language) throw Error(ErrorCode::InvalidArgument, "fake engine: unknown request option: language");
            if (!family.languages.empty() &&
                std::find(family.languages.begin(), family.languages.end(), request.language) == family.languages.end()) {
                throw Error(ErrorCode::EngineError, "fake engine: this voice does not speak '" + request.language + "'");
            }
        }
        if (request.voice_audio) {
            if (!family.clones) throw Error(ErrorCode::EngineError, "fake engine: this family takes no recording");
            if (family.wants_words && request.options.count("reference_text") == 0) {
                throw Error(ErrorCode::EngineError, "fake engine: the recording needs its words");
            }
        } else if (!request.voice.empty()) {
            if (described &&
                std::find(family.voices.begin(), family.voices.end(), request.voice) == family.voices.end()) {
                throw Error(ErrorCode::EngineError, "fake engine: unknown voice '" + request.voice + "'");
            }
        } else if (!family.own_voice) {
            throw Error(ErrorCode::EngineError, "fake engine: a reference voice is required");
        }

        EngineAudio audio;
        audio.sample_rate = family.sample_rate > 0 ? family.sample_rate : FakeEngineState::kSampleRate;
        audio.channels = channels;
        size_t frames = request.text.size() * FakeEngineState::kFramesPerByte;
        if (family.cut_after_frames > 0) frames = std::min(frames, family.cut_after_frames);
        audio.samples.assign((lead + frames + tail) * static_cast<size_t>(channels), 0.0f);
        if (family.silent) return audio;
        // A 220 Hz tone, so time-stretching has a periodic signal to work on.
        for (size_t i = 0; i < frames; ++i) {
            const float value = 0.5f * static_cast<float>(std::sin(2.0 * 3.14159265358979 * 220.0 * static_cast<double>(i) /
                                                                   FakeEngineState::kSampleRate));
            for (int c = 0; c < channels; ++c) {
                audio.samples[(lead + i) * static_cast<size_t>(channels) + static_cast<size_t>(c)] = value;
            }
        }
        return audio;
    }

    std::string backend() const override { return backend_; }
    bool supports_native_speed() const override {
        std::lock_guard lock(state_->mutex);
        return state_->native_speed;
    }

private:
    std::shared_ptr<FakeEngineState> state_;
    std::string backend_;
    std::string family_;
};

class FakeModel final : public IEngineModel {
public:
    FakeModel(std::shared_ptr<FakeEngineState> state, std::string family)
        : state_(std::move(state)), family_(std::move(family)) {
        std::lock_guard lock(state_->mutex);
        state_->live_models += 1;
        state_->max_live_models = std::max(state_->max_live_models, state_->live_models);
    }
    ~FakeModel() override {
        std::lock_guard lock(state_->mutex);
        state_->live_models -= 1;
    }
    std::string family() const override { return family_; }
    std::vector<std::string> languages() const override { return {"en"}; }
    bool supports(const std::string & task) const override {
        return task == (described().clon_task_only ? "clon" : "tts");
    }
    bool takes_voice_audio() const override { return described().clones; }
    std::unique_ptr<IEngineSession> create_session(const EngineSessionSpec & spec) override {
        const FakeFamily family = described();
        if (spec.backend == "broken-gpu" || (!family.broken_backend.empty() && spec.backend == family.broken_backend)) {
            throw Error(ErrorCode::ModelLoadFailed, "fake backend unavailable");
        }
        if (!supports(spec.task)) throw Error(ErrorCode::InvalidArgument, "fake engine: no task '" + spec.task + "'");
        {
            std::lock_guard lock(state_->mutex);
            state_->session_tasks.push_back(spec.task);
            state_->sessions.push_back(spec);
        }
        return std::make_unique<FakeSession>(state_, spec.backend, family_);
    }

private:
    FakeFamily described() const {
        std::lock_guard lock(state_->mutex);
        const auto it = state_->families.find(family_);
        return it == state_->families.end() ? FakeFamily() : it->second;
    }

    std::shared_ptr<FakeEngineState> state_;
    std::string family_;
};

class FakeEngine final : public IEngine {
public:
    explicit FakeEngine(std::shared_ptr<FakeEngineState> state) : state_(std::move(state)) {}
    std::string name() const override { return "fake"; }
    std::string version() const override { return "0"; }
    std::vector<std::string> families() const override { return {"fake_tts"}; }
    std::vector<EngineDevice> devices() const override {
        std::lock_guard lock(state_->mutex);
        return state_->devices;
    }
    std::unique_ptr<IEngineModel> load_model(const EngineModelSpec & spec) override {
        std::chrono::milliseconds delay{0};
        {
            std::lock_guard lock(state_->mutex);
            if (!state_->fail_load_family.empty() && spec.family == state_->fail_load_family) {
                throw Error(ErrorCode::ModelLoadFailed, "fake load failure");
            }
            const std::string file = spec.path.filename().string();
            if (const auto it = state_->families.find(spec.family);
                it != state_->families.end() && !it->second.entry.empty() && it->second.entry != file) {
                throw Error(ErrorCode::ModelLoadFailed, "fake engine: '" + file + "' is not what this family opens");
            }
            state_->loaded_files.push_back(file);
            state_->loads.push_back(spec.family);
            delay = state_->load_delay;
        }
        if (delay.count() > 0) std::this_thread::sleep_for(delay);
        return std::make_unique<FakeModel>(state_, spec.family);
    }

private:
    std::shared_ptr<FakeEngineState> state_;
};

}  // namespace utts::test
