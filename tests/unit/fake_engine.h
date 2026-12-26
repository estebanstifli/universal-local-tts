#pragma once

// Test-only engine. It exists so scheduler behaviour (ordering, cancellation, residency) can be
// asserted deterministically and without model weights. It is never linked into a shipped binary;
// real audio is covered by tests/integration against audio.cpp.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "utts/core/error.h"
#include "utts/core/inference/engine.h"

namespace utts::test {

struct FakeEngineState {
    static constexpr int kSampleRate = 16000;
    static constexpr int kFramesPerByte = 160;  // 10 ms of audio per byte of text

    std::mutex mutex;
    std::condition_variable changed;

    // Configuration.
    bool native_speed = false;
    int channels = 1;
    std::chrono::milliseconds synth_delay{0};
    std::chrono::milliseconds load_delay{0};
    std::string fail_on_text;       // synthesize throws when the text contains this
    std::string fail_load_family;   // load_model throws for this family
    size_t max_text_bytes = 0;      // synthesize rejects longer text at once, like a fixed-size model; 0 = no limit
    bool gate_closed = false;       // synthesize blocks while true
    size_t lead_silence_frames = 0; // silence before and after the tone, as real models produce
    size_t tail_silence_frames = 0;

    // Observations.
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
    FakeSession(std::shared_ptr<FakeEngineState> state, std::string backend)
        : state_(std::move(state)), backend_(std::move(backend)) {}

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
        bool fail = false;
        bool too_long = false;
        int channels = 1;
        size_t lead = 0, tail = 0;
        {
            std::lock_guard lock(state_->mutex);
            state_->in_synthesis -= 1;
            lead = state_->lead_silence_frames;
            tail = state_->tail_silence_frames;
            fail = !state_->fail_on_text.empty() && request.text.find(state_->fail_on_text) != std::string::npos;
            too_long = state_->max_text_bytes > 0 && request.text.size() > state_->max_text_bytes;
            channels = state_->channels;
        }
        if (too_long) throw Error(ErrorCode::EngineError, "fake engine: input too long");
        if (fail) throw Error(ErrorCode::EngineError, "fake engine failure");

        EngineAudio audio;
        audio.sample_rate = FakeEngineState::kSampleRate;
        audio.channels = channels;
        const size_t frames = request.text.size() * FakeEngineState::kFramesPerByte;
        audio.samples.assign((lead + frames + tail) * static_cast<size_t>(channels), 0.0f);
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
    std::unique_ptr<IEngineSession> create_session(const EngineSessionSpec & spec) override {
        if (spec.backend == "broken-gpu") throw Error(ErrorCode::ModelLoadFailed, "fake backend unavailable");
        return std::make_unique<FakeSession>(state_, spec.backend);
    }

private:
    std::shared_ptr<FakeEngineState> state_;
    std::string family_;
};

class FakeEngine final : public IEngine {
public:
    explicit FakeEngine(std::shared_ptr<FakeEngineState> state) : state_(std::move(state)) {}
    std::string name() const override { return "fake"; }
    std::string version() const override { return "0"; }
    std::vector<std::string> families() const override { return {"fake_tts"}; }
    std::unique_ptr<IEngineModel> load_model(const EngineModelSpec & spec) override {
        std::chrono::milliseconds delay{0};
        {
            std::lock_guard lock(state_->mutex);
            if (!state_->fail_load_family.empty() && spec.family == state_->fail_load_family) {
                throw Error(ErrorCode::ModelLoadFailed, "fake load failure");
            }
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
