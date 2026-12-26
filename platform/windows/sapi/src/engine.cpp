#include "engine.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <deque>
#include <thread>
#include <vector>

#include "utts/sapi/ids.h"

namespace utts::sapi {

std::atomic<long> g_object_count{0};
std::atomic<long> g_lock_count{0};

namespace {

// How often SAPI is asked whether the application wants to stop, and the most audio handed to
// SAPI in one call: both bound how long an abort can go unnoticed.
constexpr auto kPollInterval = std::chrono::milliseconds(25);
constexpr int kWritePieceMs = 50;
// Audio waiting to be written. The service is paused beyond this, so that it does not run far
// ahead of a listener who may stop at any moment.
constexpr double kQueueSeconds = 4.0;

// The engine runs inside other programs and has no window or log of its own: what goes wrong is
// sent to the debugger channel (DebugView shows it), and also to the program's standard error
// when the UTTS_SAPI_DEBUG environment variable is set.
void debug_log(const std::string & message) {
    OutputDebugStringW((L"utts-sapi: " + wide_from_utf8(message) + L"\n").c_str());
    static const bool to_stderr = GetEnvironmentVariableW(L"UTTS_SAPI_DEBUG", nullptr, 0) != 0;
    if (to_stderr) {
        std::fprintf(stderr, "utts-sapi: %s\n", message.c_str());
        std::fflush(stderr);
    }
}

std::string token_string(ISpObjectToken * token, const wchar_t * name) {
    wchar_t * value = nullptr;
    if (FAILED(token->GetStringValue(name, &value)) || !value) return {};
    std::string text = utf8_from_wide(value);
    CoTaskMemFree(value);
    return text;
}

// What the request thread reports to the thread SAPI called us on.
struct Item {
    enum class Kind { Start, Segment, Audio, End };
    Kind kind = Kind::End;
    int sample_rate = 0;            // Start
    uint64_t text_offset = 0;       // Segment: bytes of the request text
    uint64_t text_length = 0;
    uint64_t audio_offset_frames = 0;
    uint64_t audio_frames = 0;
    std::vector<int16_t> samples;   // Audio
    utts_status status = UTTS_OK;   // End
    std::string error;
};

class Queue {
public:
    explicit Queue(size_t max_samples) : max_samples_(max_samples) {}

    // Blocks while the queue holds too much audio. False once the consumer gave up.
    bool push(Item item) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (item.kind == Item::Kind::Audio) {
            space_.wait(lock, [this] { return stopped_ || samples_ < max_samples_; });
            if (stopped_) return false;
            samples_ += item.samples.size();
        }
        items_.push_back(std::move(item));
        ready_.notify_one();
        return true;
    }

    bool pop(Item & item, std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!ready_.wait_for(lock, timeout, [this] { return !items_.empty(); })) return false;
        item = std::move(items_.front());
        items_.pop_front();
        if (item.kind == Item::Kind::Audio) {
            samples_ -= std::min(samples_, item.samples.size());
            space_.notify_one();
        }
        return true;
    }

    // The consumer no longer wants audio: wakes a producer blocked in push().
    void stop() {
        std::lock_guard<std::mutex> lock(mutex_);
        stopped_ = true;
        space_.notify_all();
    }

private:
    std::mutex mutex_;
    std::condition_variable ready_;
    std::condition_variable space_;
    std::deque<Item> items_;
    size_t samples_ = 0;
    size_t max_samples_;
    bool stopped_ = false;
};

void UTTS_CALL on_start(void * user, int32_t sample_rate, int32_t) {
    Item item;
    item.kind = Item::Kind::Start;
    item.sample_rate = sample_rate;
    static_cast<Queue *>(user)->push(std::move(item));
}

void UTTS_CALL on_segment(void * user, const utts_segment * segment) {
    Item item;
    item.kind = Item::Kind::Segment;
    item.text_offset = segment->text_offset;
    item.text_length = segment->text_length;
    item.audio_offset_frames = segment->audio_offset_frames;
    item.audio_frames = segment->audio_frames;
    static_cast<Queue *>(user)->push(std::move(item));
}

int32_t UTTS_CALL on_audio(void * user, const int16_t * samples, size_t count) {
    Item item;
    item.kind = Item::Kind::Audio;
    item.samples.assign(samples, samples + count);
    return static_cast<Queue *>(user)->push(std::move(item)) ? 0 : 1;
}

// Linear interpolation between two sample rates. Only used when the service answers at another
// rate than the one the voice token promised to SAPI, which a changed model file can cause.
class Resampler {
public:
    void reset(int from, int to) {
        from_ = from > 0 ? from : to;
        to_ = to;
        primed_ = false;
    }
    bool passthrough() const { return from_ == to_; }
    double ratio() const { return static_cast<double>(to_) / static_cast<double>(from_); }

    void process(const int16_t * in, size_t count, std::vector<int16_t> & out) {
        if (count == 0) return;
        if (!primed_) {
            previous_ = in[0];
            position_ = 1.0;
            primed_ = true;
        }
        const double step = static_cast<double>(from_) / static_cast<double>(to_);
        // Index 0 is the last sample of the previous block, index i + 1 is in[i].
        while (true) {
            const size_t index = static_cast<size_t>(position_);
            if (index + 1 > count) break;
            const double a = index == 0 ? previous_ : in[index - 1];
            const double b = in[index];
            out.push_back(static_cast<int16_t>(a + (b - a) * (position_ - static_cast<double>(index))));
            position_ += step;
        }
        position_ -= static_cast<double>(count);
        previous_ = in[count - 1];
    }

private:
    int from_ = 1;
    int to_ = 1;
    bool primed_ = false;
    double position_ = 0;
    double previous_ = 0;
};

}  // namespace

// The state of one Speak call.
struct Engine::Output {
    ISpTTSEngineSite * site = nullptr;
    ULONGLONG event_interest = 0;
    ULONGLONG bytes_written = 0;
    long voice_rate = 0;        // -10 .. 10
    USHORT voice_volume = 100;  // 0 .. 100
    bool aborted = false;

    // Asks SAPI what the application did since the last time.
    void poll() {
        const DWORD actions = site->GetActions();
        if (actions & SPVES_ABORT) aborted = true;
        if (actions & SPVES_SKIP) {
            // Skipping needs sentence positions ahead of time, which a streaming service does not
            // have. Answering "skipped nothing" keeps the caller of ISpVoice::Skip from hanging.
            SPVSKIPTYPE type = SPVST_SENTENCE;
            long count = 0;
            if (SUCCEEDED(site->GetSkipInfo(&type, &count))) site->CompleteSkip(0);
        }
        if (actions & SPVES_RATE) {
            long rate = 0;
            if (SUCCEEDED(site->GetRate(&rate))) voice_rate = rate;
        }
        if (actions & SPVES_VOLUME) {
            USHORT volume = 100;
            if (SUCCEEDED(site->GetVolume(&volume))) voice_volume = volume;
        }
    }
};

Engine::Engine() { ++g_object_count; }

Engine::~Engine() {
    disconnect();
    if (token_) token_->Release();
    --g_object_count;
}

STDMETHODIMP Engine::QueryInterface(REFIID iid, void ** object) {
    if (!object) return E_POINTER;
    if (iid == IID_IUnknown || iid == __uuidof(ISpTTSEngine)) {
        *object = static_cast<ISpTTSEngine *>(this);
    } else if (iid == __uuidof(ISpObjectWithToken)) {
        *object = static_cast<ISpObjectWithToken *>(this);
    } else {
        *object = nullptr;
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG) Engine::AddRef() { return static_cast<ULONG>(++references_); }

STDMETHODIMP_(ULONG) Engine::Release() {
    const long left = --references_;
    if (left == 0) delete this;
    return static_cast<ULONG>(left);
}

// Called once, right after creation. It must stay cheap: applications enumerate voices and create
// engines they never speak with, so nothing here reaches the service.
STDMETHODIMP Engine::SetObjectToken(ISpObjectToken * token) {
    if (!token) return E_INVALIDARG;
    try {
        std::lock_guard<std::mutex> lock(mutex_);
        token->AddRef();
        if (token_) token_->Release();
        token_ = token;
        model_ = token_string(token, kTokenModel);
        voice_ = token_string(token, kTokenVoice);
        const int rate = std::atoi(token_string(token, kTokenSampleRate).c_str());
        sample_rate_ = rate >= 8000 && rate <= 192000 ? rate : 24000;
        return S_OK;
    } catch (...) {
        return E_OUTOFMEMORY;
    }
}

STDMETHODIMP Engine::GetObjectToken(ISpObjectToken ** token) {
    if (!token) return E_POINTER;
    std::lock_guard<std::mutex> lock(mutex_);
    *token = token_;
    if (!token_) return S_FALSE;
    token_->AddRef();
    return S_OK;
}

// One fixed format: 16-bit mono PCM at the model's sample rate. SAPI converts to whatever the
// application or the sound device asked for.
STDMETHODIMP Engine::GetOutputFormat(const GUID *, const WAVEFORMATEX *, GUID * output_format_id,
                                     WAVEFORMATEX ** output_format) {
    if (!output_format_id || !output_format) return E_POINTER;
    auto * format = static_cast<WAVEFORMATEX *>(CoTaskMemAlloc(sizeof(WAVEFORMATEX)));
    if (!format) return E_OUTOFMEMORY;
    format->wFormatTag = WAVE_FORMAT_PCM;
    format->nChannels = 1;
    format->nSamplesPerSec = static_cast<DWORD>(sample_rate_);
    format->wBitsPerSample = 16;
    format->nBlockAlign = 2;
    format->nAvgBytesPerSec = format->nSamplesPerSec * format->nBlockAlign;
    format->cbSize = 0;
    *output_format_id = SPDFID_WaveFormatEx;
    *output_format = format;
    return S_OK;
}

utts_status Engine::connect() {
    if (client_) return UTTS_OK;
    utts_connect_options options;
    utts_connect_options_init(&options);
    options.client_name = "sapi";
    options.autostart = 1;  // the service executable sits next to this DLL
    const utts_status status = utts_connect(&options, &client_);
    if (status != UTTS_OK) debug_log(std::string("cannot reach the TTS service: ") + utts_last_error(nullptr));
    return status;
}

void Engine::disconnect() {
    if (client_) utts_disconnect(client_);
    client_ = nullptr;
}

STDMETHODIMP Engine::Speak(DWORD, REFGUID format_id, const WAVEFORMATEX * format, const SPVTEXTFRAG * fragments,
                           ISpTTSEngineSite * site) {
    if (!site) return E_INVALIDARG;
    if (format_id != SPDFID_WaveFormatEx || !format || format->wFormatTag != WAVE_FORMAT_PCM ||
        format->nChannels != 1 || format->wBitsPerSample != 16 ||
        format->nSamplesPerSec != static_cast<DWORD>(sample_rate_)) {
        debug_log("Speak was called with a format other than the one GetOutputFormat announced");
        return E_INVALIDARG;
    }
    try {
        std::lock_guard<std::mutex> lock(mutex_);

        std::vector<Fragment> list;
        for (const SPVTEXTFRAG * frag = fragments; frag; frag = frag->pNext) {
            Fragment fragment;
            switch (frag->State.eAction) {
            case SPVA_Speak: fragment.action = Fragment::Action::Speak; break;
            case SPVA_Pronounce: fragment.action = Fragment::Action::Pronounce; break;
            case SPVA_SpellOut: fragment.action = Fragment::Action::SpellOut; break;
            case SPVA_Silence: fragment.action = Fragment::Action::Silence; break;
            case SPVA_Bookmark: fragment.action = Fragment::Action::Bookmark; break;
            default: fragment.action = Fragment::Action::Ignore; break;
            }
            if (frag->pTextStart) fragment.text = std::wstring_view(frag->pTextStart, frag->ulTextLen);
            fragment.source_offset = frag->ulTextSrcOffset;
            fragment.rate_adjust = static_cast<int>(frag->State.RateAdj);
            fragment.volume = static_cast<unsigned>(std::min<ULONG>(frag->State.Volume, 100));
            fragment.silence_ms = static_cast<unsigned>(frag->State.SilenceMSecs);
            list.push_back(fragment);
        }
        const std::vector<Step> steps = plan_speech(list);

        Output output;
        output.site = site;
        site->GetEventInterest(&output.event_interest);
        site->GetRate(&output.voice_rate);
        site->GetVolume(&output.voice_volume);

        HRESULT result = S_OK;
        for (const Step & step : steps) {
            output.poll();
            if (output.aborted) break;
            switch (step.kind) {
            case Step::Kind::Bookmark: add_bookmark(step, output); break;
            case Step::Kind::Silence: result = write_silence(step.silence_ms, output); break;
            case Step::Kind::Speak: result = speak_text(step, output); break;
            }
            if (FAILED(result)) break;
        }
        // An application that stopped the voice is not told that speaking failed.
        return output.aborted ? S_OK : result;
    } catch (const std::bad_alloc &) {
        return E_OUTOFMEMORY;
    } catch (const std::exception & e) {
        debug_log(e.what());
        return E_FAIL;
    } catch (...) {
        return E_FAIL;
    }
}

void Engine::add_bookmark(const Step & step, Output & output) {
    if (!(output.event_interest & SPFEI(SPEI_TTS_BOOKMARK))) return;
    SPEVENT event{};
    event.eEventId = SPEI_TTS_BOOKMARK;
    event.elParamType = SPET_LPARAM_IS_STRING;  // SAPI copies the string
    event.ullAudioStreamOffset = output.bytes_written;
    event.lParam = reinterpret_cast<LPARAM>(step.bookmark.c_str());
    event.wParam = static_cast<WPARAM>(std::wcstol(step.bookmark.c_str(), nullptr, 10));
    output.site->AddEvents(&event, 1);
}

HRESULT Engine::write_samples(const int16_t * samples, size_t count, double volume, Output & output) {
    const size_t piece = static_cast<size_t>(sample_rate_) * kWritePieceMs / 1000;
    std::vector<int16_t> scaled;
    for (size_t done = 0; done < count && !output.aborted;) {
        const size_t now = std::min(piece, count - done);
        const int16_t * data = samples + done;
        if (volume < 0.999 || volume > 1.001) {
            scaled.resize(now);
            for (size_t i = 0; i < now; ++i) {
                scaled[i] = static_cast<int16_t>(std::clamp(samples[done + i] * volume, -32768.0, 32767.0));
            }
            data = scaled.data();
        }
        ULONG written = 0;
        const HRESULT result = output.site->Write(data, static_cast<ULONG>(now * sizeof(int16_t)), &written);
        if (FAILED(result)) return result;
        output.bytes_written += now * sizeof(int16_t);
        done += now;
        output.poll();
    }
    return S_OK;
}

HRESULT Engine::write_silence(unsigned milliseconds, Output & output) {
    const std::vector<int16_t> silence(static_cast<size_t>(sample_rate_) * std::min(milliseconds, 60000u) / 1000, 0);
    return write_samples(silence.data(), silence.size(), 1.0, output);
}

HRESULT Engine::speak_text(const Step & step, Output & output) {
    const double speed = speed_from_rate(static_cast<int>(output.voice_rate) + step.rate_adjust);
    const ULONGLONG base_bytes = output.bytes_written;  // where this request's audio starts

    // A dropped connection (the service was stopped, or restarted by an update) is retried once,
    // as long as nothing of this request has been written yet.
    for (int attempt = 0;; ++attempt) {
        if (connect() != UTTS_OK) return HRESULT_FROM_WIN32(ERROR_SERVICE_NOT_ACTIVE);

        utts_speak_options options;
        utts_speak_options_init(&options);
        options.text = step.text.c_str();
        options.model = model_.empty() ? nullptr : model_.c_str();
        options.voice = voice_.empty() ? nullptr : voice_.c_str();
        options.speed = static_cast<float>(speed);
        options.priority = UTTS_PRIORITY_INTERACTIVE;

        Queue queue(static_cast<size_t>(sample_rate_ * kQueueSeconds));
        utts_callbacks callbacks{};
        callbacks.user = &queue;
        callbacks.on_start = on_start;
        callbacks.on_segment = on_segment;
        callbacks.on_audio = on_audio;

        utts_client * const client = client_;
        std::thread request;
        // Whatever happens below, the request thread is stopped and joined before its queue goes.
        struct Joiner {
            std::thread & thread;
            Queue & queue;
            utts_client * client;
            ~Joiner() {
                if (!thread.joinable()) return;
                queue.stop();
                utts_cancel(client);
                thread.join();
            }
        } joiner{request, queue, client};
        request = std::thread([client, &options, &callbacks, &queue] {
            utts_stats stats{};
            stats.struct_size = sizeof(stats);
            Item end;
            end.kind = Item::Kind::End;
            end.status = utts_speak(client, &options, &callbacks, &stats);
            if (end.status != UTTS_OK) end.error = utts_last_error(client);
            queue.push(std::move(end));
        });

        Resampler resampler;
        resampler.reset(sample_rate_, sample_rate_);
        std::vector<int16_t> resampled;
        HRESULT result = S_OK;
        utts_status status = UTTS_OK;
        std::string error;
        bool stopping = false;

        for (bool done = false; !done;) {
            Item item;
            const bool have = queue.pop(item, kPollInterval);
            output.poll();
            if ((output.aborted || FAILED(result)) && !stopping) {
                stopping = true;
                queue.stop();
                utts_cancel(client);
            }
            if (!have) continue;
            switch (item.kind) {
            case Item::Kind::Start:
                resampler.reset(item.sample_rate, sample_rate_);
                break;
            case Item::Kind::Segment: {
                if (stopping) break;
                // Positions inside a segment are estimates: the engine reports where a segment
                // starts and how long it is, not when each of its words is spoken.
                const double ratio = resampler.ratio();
                const ULONGLONG segment_start =
                    base_bytes +
                    static_cast<ULONGLONG>(static_cast<double>(item.audio_offset_frames) * ratio) * sizeof(int16_t);
                const auto position = [&](size_t utf8_offset) {
                    const double fraction =
                        item.text_length == 0 ? 0.0
                                              : (static_cast<double>(utf8_offset) - static_cast<double>(item.text_offset)) /
                                                    static_cast<double>(item.text_length);
                    return segment_start +
                           static_cast<ULONGLONG>(fraction * static_cast<double>(item.audio_frames) * ratio) *
                               sizeof(int16_t);
                };
                const size_t begin = static_cast<size_t>(item.text_offset);
                const size_t length = static_cast<size_t>(item.text_length);
                std::vector<SPEVENT> events;
                const bool want_sentences = (output.event_interest & SPFEI(SPEI_SENTENCE_BOUNDARY)) != 0;
                const bool want_words = (output.event_interest & SPFEI(SPEI_WORD_BOUNDARY)) != 0;
                for (const Word & sentence : sentences_in(step, begin, length)) {
                    if (want_sentences) {
                        const SourceRange range = source_range(step, sentence.utf8_begin, sentence.utf8_length);
                        if (range.length > 0) {
                            SPEVENT event{};
                            event.eEventId = SPEI_SENTENCE_BOUNDARY;
                            event.elParamType = SPET_LPARAM_IS_UNDEFINED;
                            event.ullAudioStreamOffset = position(sentence.utf8_begin);
                            event.lParam = static_cast<LPARAM>(range.offset);
                            event.wParam = static_cast<WPARAM>(range.length);
                            events.push_back(event);
                        }
                    }
                    if (!want_words) continue;
                    for (const Word & word : words_in(step, sentence.utf8_begin, sentence.utf8_length)) {
                        const SourceRange range = source_range(step, word.utf8_begin, word.utf8_length);
                        if (range.length == 0) continue;  // hosts built on System.Speech choke on empty words
                        SPEVENT event{};
                        event.eEventId = SPEI_WORD_BOUNDARY;
                        event.elParamType = SPET_LPARAM_IS_UNDEFINED;
                        event.ullAudioStreamOffset = position(word.utf8_begin);
                        event.lParam = static_cast<LPARAM>(range.offset);
                        event.wParam = static_cast<WPARAM>(range.length);
                        events.push_back(event);
                    }
                }
                if (!events.empty()) output.site->AddEvents(events.data(), static_cast<ULONG>(events.size()));
                break;
            }
            case Item::Kind::Audio: {
                if (stopping) break;
                const double volume = (output.voice_volume / 100.0) * (step.volume / 100.0);
                if (resampler.passthrough()) {
                    result = write_samples(item.samples.data(), item.samples.size(), volume, output);
                } else {
                    resampled.clear();
                    resampler.process(item.samples.data(), item.samples.size(), resampled);
                    result = write_samples(resampled.data(), resampled.size(), volume, output);
                }
                break;
            }
            case Item::Kind::End:
                status = item.status;
                error = std::move(item.error);
                done = true;
                break;
            }
        }
        request.join();

        if (output.aborted) return S_OK;
        if (FAILED(result)) return result;
        if (status == UTTS_OK) return S_OK;

        debug_log("synthesis failed: " + error);
        const bool connection_lost = status == UTTS_NOT_CONNECTED || status == UTTS_IO_ERROR ||
                                     status == UTTS_TIMEOUT || status == UTTS_PROTOCOL_ERROR;
        if (connection_lost) disconnect();
        if (connection_lost && attempt == 0 && output.bytes_written == base_bytes) continue;
        return E_FAIL;
    }
}

}  // namespace utts::sapi
