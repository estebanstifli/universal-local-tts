#include "utts/audio_out/player.h"

#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

#include "utts/core/error.h"

#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#define MINIAUDIO_IMPLEMENTATION
#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <miniaudio.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace utts::audio_out {

struct Player::Impl {
    ma_context context{};
    bool has_context = false;  // only when a backend was asked for by name
    ma_device device{};
    std::atomic<bool> opened{false};  // read by any thread; opened and closed by one
    int sample_rate = 0;
    int channels = 1;
    size_t max_buffer_samples = 0;

    std::mutex mutex;
    std::condition_variable space;    // the queue shrank
    std::condition_variable drained;  // the queue emptied
    std::deque<std::vector<int16_t>> queue;
    size_t front_offset = 0;      // samples already consumed from queue.front()
    size_t queued_samples = 0;
    bool stopped = false;
    std::atomic<bool> paused{false};
    std::atomic<uint64_t> played_frames{0};

    static void callback(ma_device * device, void * output, const void *, ma_uint32 frame_count) {
        auto * self = static_cast<Impl *>(device->pUserData);
        auto * out = static_cast<int16_t *>(output);
        const size_t wanted = static_cast<size_t>(frame_count) * static_cast<size_t>(self->channels);
        size_t filled = 0;
        if (!self->paused.load(std::memory_order_relaxed)) {
            // The lock is held only while copying; writers hold it just as briefly.
            std::unique_lock lock(self->mutex);
            while (filled < wanted && !self->queue.empty()) {
                std::vector<int16_t> & front = self->queue.front();
                const size_t available = front.size() - self->front_offset;
                const size_t take = available < wanted - filled ? available : wanted - filled;
                std::memcpy(out + filled, front.data() + self->front_offset, take * sizeof(int16_t));
                filled += take;
                self->front_offset += take;
                self->queued_samples -= take;
                if (self->front_offset == front.size()) {
                    self->queue.pop_front();
                    self->front_offset = 0;
                }
            }
            const bool empty = self->queue.empty();
            lock.unlock();
            if (filled > 0) self->space.notify_all();
            if (empty) self->drained.notify_all();
        }
        if (filled < wanted) std::memset(out + filled, 0, (wanted - filled) * sizeof(int16_t));
        self->played_frames.fetch_add(filled / static_cast<size_t>(self->channels), std::memory_order_relaxed);
    }
};

Player::Player() : impl_(std::make_unique<Impl>()) {}

Player::~Player() { close(); }

void Player::open(int sample_rate, int channels, int max_buffer_ms) {
    close();
    Impl & impl = *impl_;
    impl.sample_rate = sample_rate;
    impl.channels = channels < 1 ? 1 : channels;
    impl.max_buffer_samples = static_cast<size_t>(sample_rate) * static_cast<size_t>(impl.channels) *
                              static_cast<size_t>(max_buffer_ms < 500 ? 500 : max_buffer_ms) / 1000;
    impl.stopped = false;
    impl.paused.store(false);
    impl.played_frames.store(0);

    // UTTS_AUDIO_BACKEND=null plays into miniaudio's null device: everything runs at the pace of
    // a real device and nothing is heard. For tests, and for machines without a sound card.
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

    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.format = ma_format_s16;
    config.playback.channels = static_cast<ma_uint32>(impl.channels);
    config.sampleRate = static_cast<ma_uint32>(sample_rate);
    config.dataCallback = &Impl::callback;
    config.pUserData = &impl;
    config.performanceProfile = ma_performance_profile_conservative;  // speech does not need low latency
    if (ma_device_init(context, &config, &impl.device) != MA_SUCCESS) {
        drop_context();
        throw Error(ErrorCode::IoError, "cannot open the default audio output device");
    }
    if (ma_device_start(&impl.device) != MA_SUCCESS) {
        ma_device_uninit(&impl.device);
        drop_context();
        throw Error(ErrorCode::IoError, "cannot start the audio output device");
    }
    impl.opened = true;
}

bool Player::is_open() const noexcept { return impl_->opened; }

bool Player::write(const int16_t * samples, size_t count) {
    Impl & impl = *impl_;
    if (!impl.opened || count == 0) return impl.opened;
    std::unique_lock lock(impl.mutex);
    impl.space.wait(lock, [&] { return impl.stopped || impl.queued_samples < impl.max_buffer_samples; });
    if (impl.stopped) return false;
    impl.queue.emplace_back(samples, samples + count);
    impl.queued_samples += count;
    return true;
}

void Player::pause() { impl_->paused.store(true); }

void Player::resume() { impl_->paused.store(false); }

bool Player::paused() const noexcept { return impl_->paused.load(); }

bool Player::drain() {
    Impl & impl = *impl_;
    if (!impl.opened) return true;
    std::unique_lock lock(impl.mutex);
    impl.drained.wait(lock, [&] { return impl.stopped || impl.queue.empty(); });
    const bool completed = !impl.stopped;
    lock.unlock();
    if (completed) {
        // The last buffer handed to the device is still on its way to the speakers.
        ma_sleep(150);
    }
    return completed;
}

void Player::stop() {
    Impl & impl = *impl_;
    {
        std::lock_guard lock(impl.mutex);
        impl.stopped = true;
        impl.queue.clear();
        impl.front_offset = 0;
        impl.queued_samples = 0;
    }
    impl.space.notify_all();
    impl.drained.notify_all();
}

void Player::resume_after_stop() {
    std::lock_guard lock(impl_->mutex);
    impl_->stopped = false;
}

uint64_t Player::played_frames() const noexcept { return impl_->played_frames.load(); }

double Player::buffered_ms() const noexcept {
    Impl & impl = *impl_;
    std::lock_guard lock(impl.mutex);
    if (impl.sample_rate <= 0) return 0;
    return static_cast<double>(impl.queued_samples) * 1000.0 / (static_cast<double>(impl.sample_rate) * impl.channels);
}

void Player::close() {
    Impl & impl = *impl_;
    if (!impl.opened) return;
    stop();
    ma_device_uninit(&impl.device);
    if (impl.has_context) ma_context_uninit(&impl.context);
    impl.has_context = false;
    impl.opened = false;
}

}  // namespace utts::audio_out
