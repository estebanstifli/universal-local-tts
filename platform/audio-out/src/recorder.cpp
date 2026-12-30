#include "utts/audio_out/recorder.h"

#include <atomic>
#include <cstdlib>
#include <mutex>
#include <string>

#include "utts/core/error.h"

// The same miniaudio as player.cpp, which holds its implementation.
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <miniaudio.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace utts::audio_out {

struct Recorder::Impl {
    ma_context context{};
    bool has_context = false;  // only when a backend was asked for by name
    ma_device device{};
    std::atomic<bool> opened{false};
    int sample_rate = 0;
    size_t max_samples = 0;

    std::mutex mutex;
    std::vector<int16_t> samples;
    std::atomic<size_t> count{0};
    std::atomic<float> level{0.0f};
    // The meter falls back slowly, so that a word is seen and not only its loudest instant.
    float held = 0.0f;

    static void callback(ma_device * device, void *, const void * input, ma_uint32 frame_count) {
        auto * self = static_cast<Impl *>(device->pUserData);
        const auto * in = static_cast<const int16_t *>(input);
        if (!in || frame_count == 0) return;
        int peak = 0;
        for (ma_uint32 i = 0; i < frame_count; ++i) {
            const int value = in[i] < 0 ? -static_cast<int>(in[i]) : in[i];
            if (value > peak) peak = value;
        }
        const float heard = static_cast<float>(peak) / 32768.0f;
        const float seconds = static_cast<float>(frame_count) / static_cast<float>(self->sample_rate);
        self->held = heard > self->held ? heard : self->held * (1.0f - (seconds / 0.3f > 1.0f ? 1.0f : seconds / 0.3f));
        self->level.store(self->held, std::memory_order_relaxed);

        std::lock_guard lock(self->mutex);
        const size_t room = self->max_samples > self->samples.size() ? self->max_samples - self->samples.size() : 0;
        const size_t take = frame_count < room ? frame_count : room;
        self->samples.insert(self->samples.end(), in, in + take);
        self->count.store(self->samples.size(), std::memory_order_relaxed);
    }

    void close() {
        if (opened.exchange(false)) ma_device_uninit(&device);  // waits for the callback to end
        if (has_context) ma_context_uninit(&context);
        has_context = false;
    }
};

Recorder::Recorder() : impl_(std::make_unique<Impl>()) {}

Recorder::~Recorder() { impl_->close(); }

void Recorder::start(int sample_rate, double max_seconds) {
    Impl & impl = *impl_;
    impl.close();
    impl.sample_rate = sample_rate;
    impl.max_samples = static_cast<size_t>(static_cast<double>(sample_rate) * (max_seconds < 1.0 ? 1.0 : max_seconds));
    {
        std::lock_guard lock(impl.mutex);
        impl.samples.clear();
        impl.samples.reserve(impl.max_samples);
    }
    impl.count.store(0);
    impl.level.store(0.0f);
    impl.held = 0.0f;

    // UTTS_AUDIO_BACKEND=null records miniaudio's null device, which hears nothing: for tests,
    // and for machines without a sound card.
    ma_context * context = nullptr;
    const char * const backend = std::getenv("UTTS_AUDIO_BACKEND");
    if (backend && std::string(backend) == "null") {
        const ma_backend backends[] = {ma_backend_null};
        if (ma_context_init(backends, 1, nullptr, &impl.context) != MA_SUCCESS) {
            throw Error(ErrorCode::IoError, "cannot open the null audio backend");
        }
        impl.has_context = true;
        context = &impl.context;
    }
    const auto drop_context = [&impl] {
        if (impl.has_context) ma_context_uninit(&impl.context);
        impl.has_context = false;
    };

    // miniaudio converts what the device gives to one channel at the rate asked for.
    ma_device_config config = ma_device_config_init(ma_device_type_capture);
    config.capture.format = ma_format_s16;
    config.capture.channels = 1;
    config.sampleRate = static_cast<ma_uint32>(sample_rate);
    config.dataCallback = &Impl::callback;
    config.pUserData = &impl;
    if (ma_device_init(context, &config, &impl.device) != MA_SUCCESS) {
        drop_context();
        throw Error(ErrorCode::IoError, "cannot open a microphone");
    }
    if (ma_device_start(&impl.device) != MA_SUCCESS) {
        ma_device_uninit(&impl.device);
        drop_context();
        throw Error(ErrorCode::IoError, "cannot start recording from the microphone");
    }
    impl.opened = true;
}

bool Recorder::recording() const noexcept { return impl_->opened; }

std::vector<int16_t> Recorder::stop() {
    Impl & impl = *impl_;
    impl.close();
    impl.level.store(0.0f);
    std::lock_guard lock(impl.mutex);
    std::vector<int16_t> recorded;
    recorded.swap(impl.samples);
    return recorded;
}

double Recorder::seconds() const noexcept {
    const Impl & impl = *impl_;
    return impl.sample_rate > 0 ? static_cast<double>(impl.count.load(std::memory_order_relaxed)) / impl.sample_rate : 0.0;
}

bool Recorder::full() const noexcept {
    const Impl & impl = *impl_;
    return impl.max_samples > 0 && impl.count.load(std::memory_order_relaxed) >= impl.max_samples;
}

float Recorder::level() const noexcept { return impl_->level.load(std::memory_order_relaxed); }

int Recorder::sample_rate() const noexcept { return impl_->sample_rate; }

}  // namespace utts::audio_out
