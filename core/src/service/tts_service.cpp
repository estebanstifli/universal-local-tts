#include "utts/core/service/tts_service.h"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <future>
#include <new>
#include <cstdio>
#include <tuple>
#include <utility>

#include "utts/core/audio/pcm.h"
#include "utts/core/log.h"
#include "utts/core/models/voice_store.h"
#include "utts/core/text/text.h"

namespace utts {

namespace {

constexpr size_t kMaxActiveJobs = 256;
// The stack of the thread that runs the engine. It is address space set aside: memory is taken
// only as far as the stack grows.
constexpr size_t kWorkerStackBytes = 16u * 1024 * 1024;
constexpr float kMinSpeed = 0.25f;
constexpr float kMaxSpeed = 4.0f;
constexpr float kMaxVolume = 2.0f;
// A job whose model is not resident waits behind same-priority jobs that can run without a model
// swap, but only for this long.
constexpr auto kModelSwapPatience = std::chrono::seconds(10);

double ms_between(std::chrono::steady_clock::time_point from, std::chrono::steady_clock::time_point to) {
    return std::chrono::duration<double, std::milli>(to - from).count();
}

std::string lower_ascii(std::string value) {
    for (char & c : value) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return value;
}

// True when BCP 47 tag `candidate` equals `wanted` or is a regional variant of it ("es" ~ "es-ES").
bool language_matches(const std::string & candidate, const std::string & wanted) {
    const std::string a = lower_ascii(candidate);
    const std::string b = lower_ascii(wanted);
    if (a == b) return true;
    const std::string a_primary = a.substr(0, a.find_first_of("-_"));
    const std::string b_primary = b.substr(0, b.find_first_of("-_"));
    if (a_primary != b_primary) return false;
    // One side names only the primary language.
    return a == a_primary || b == b_primary;
}

const VoiceInfo * first_voice_for_language(const ModelInfo & model, const std::string & language) {
    // Prefer an exact tag, then any regional variant.
    for (const VoiceInfo & voice : model.voices) {
        if (lower_ascii(voice.language) == lower_ascii(language)) return &voice;
    }
    for (const VoiceInfo & voice : model.voices) {
        if (language_matches(voice.language, language)) return &voice;
    }
    return nullptr;
}

std::string utc_now() {
    const std::time_t now = std::time(nullptr);
    std::tm parts{};
#if defined(_WIN32)
    gmtime_s(&parts, &now);
#else
    gmtime_r(&now, &parts);
#endif
    char text[32];
    std::strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%SZ", &parts);
    return text;
}

// The least a model takes to say a character of the sentence it is prepared with, in
// milliseconds of audio. Under it the sentence was cut.
constexpr double kLeastSpeechMsPerCharacter = 8.0;

// What a model says when it is prepared: a sentence of its own language, so that a model of one
// language is not asked for another. English for the languages that have none here.
const char * sentence_for(const std::string & language) {
    static const std::pair<const char *, const char *> sentences[] = {
        {"en", "This is a short sentence to check that the voice works."},
        {"es", "Esta es una frase corta para comprobar que la voz funciona."},
        {"fr", "Ceci est une courte phrase pour vérifier que la voix fonctionne."},
        {"de", "Dies ist ein kurzer Satz, um zu prüfen, ob die Stimme funktioniert."},
        {"it", "Questa è una breve frase per verificare che la voce funzioni."},
        {"pt", "Esta é uma frase curta para verificar se a voz funciona."},
        {"nl", "Dit is een korte zin om te controleren of de stem werkt."},
        {"pl", "To jest krótkie zdanie, aby sprawdzić, czy głos działa."},
        {"ru", "Это короткая фраза, чтобы проверить, что голос работает."},
        {"uk", "Це коротке речення, щоб перевірити, що голос працює."},
        {"cs", "Toto je krátká věta pro ověření, že hlas funguje."},
        {"da", "Dette er en kort sætning for at kontrollere, at stemmen virker."},
        {"sv", "Det här är en kort mening för att kontrollera att rösten fungerar."},
        {"no", "Dette er en kort setning for å sjekke at stemmen virker."},
        {"fi", "Tämä on lyhyt lause, jolla tarkistetaan, että ääni toimii."},
        {"el", "Αυτή είναι μια σύντομη πρόταση για να ελεγχθεί ότι η φωνή λειτουργεί."},
        {"tr", "Bu, sesin çalıştığını kontrol etmek için kısa bir cümledir."},
        {"vi", "Đây là một câu ngắn để kiểm tra giọng nói có hoạt động không."},
        {"id", "Ini adalah kalimat pendek untuk memeriksa apakah suaranya berfungsi."},
        {"ar", "هذه جملة قصيرة للتأكد من أن الصوت يعمل."},
        {"hi", "यह एक छोटा वाक्य है जिससे पता चले कि आवाज़ काम करती है।"},
        {"zh", "这是一个简短的句子，用来检查语音是否正常。"},
        {"yue", "呢句係一句好短嘅說話，用嚟試下把聲得唔得。"},
        {"ja", "これは音声が正しく動くか確かめるための短い文です。"},
        {"ko", "이것은 음성이 잘 작동하는지 확인하기 위한 짧은 문장입니다."},
    };
    const std::string primary = lower_ascii(language.substr(0, language.find_first_of("-_")));
    for (const auto & [tag, text] : sentences) {
        if (primary == tag) return text;
    }
    return sentences[0].second;
}

bool ends_with_gguf(const std::string & path) {
    return path.size() > 5 && lower_ascii(path.substr(path.size() - 5)) == ".gguf";
}

// Audio in which nothing can be heard is not a voice that works.
bool audible(const EngineAudio & audio) {
    return std::any_of(audio.samples.begin(), audio.samples.end(), [](float sample) { return std::fabs(sample) > 0.005f; });
}

// How many times a rejected segment may be halved (2^5 parts at most), and how quickly a failure
// must come to count as "the engine refused this input" rather than "inference went wrong".
// Silence kept around a segment once the model's own padding is trimmed. A sentence pause inside
// one Kokoro utterance measures about 350 ms; untrimmed, two segments meet with about 850 ms.
constexpr double kLeadKeepMs = 15;
constexpr double kPauseAfterSentenceMs = 320;
constexpr double kPauseAfterClauseMs = 130;
constexpr double kPauseAfterWordMs = 25;
constexpr double kPauseAtEndMs = 150;
// Weight of the newest segment in what is known about a model's speed.
constexpr double kMeasureSmoothing = 0.3;
constexpr int kMaxSegmentSplits = 5;
constexpr auto kRejectionWindow = std::chrono::milliseconds(750);

// Runs one engine request. Models with a fixed input size reject text that expands into too many
// sounds, and how many that is cannot be known before the model's own phonemizer has run. When
// that happens the text is halved and each half synthesized on its own, so one dense paragraph
// (a table of figures, a list of prices) does not fail the whole reading. The listener still gets
// the audio as one segment.
EngineAudio synthesize_resilient(IEngineSession & session, const EngineRequest & request, const SynthesisJob & job,
                                 int depth = 0) {
    const auto started = std::chrono::steady_clock::now();
    try {
        return session.synthesize(request);
    } catch (const Error & e) {
        std::string first, second;
        if (e.code() != ErrorCode::EngineError || depth >= kMaxSegmentSplits ||
            std::chrono::steady_clock::now() - started > kRejectionWindow ||
            !text::split_in_two(request.text, first, second)) {
            throw;
        }
        log::info("the engine rejected a segment of ", request.text.size(), " bytes (", e.what(), "); retrying it in two parts");
        EngineRequest part = request;
        part.text = std::move(first);
        EngineAudio audio_out = synthesize_resilient(session, part, job, depth + 1);
        if (job.cancelled()) return audio_out;
        part.text = std::move(second);
        const EngineAudio rest = synthesize_resilient(session, part, job, depth + 1);
        if (rest.sample_rate != audio_out.sample_rate || rest.channels != audio_out.channels) {
            throw Error(ErrorCode::EngineError, "the engine changed audio format between parts of a segment");
        }
        audio_out.samples.insert(audio_out.samples.end(), rest.samples.begin(), rest.samples.end());
        return audio_out;
    }
}

}  // namespace

// ---- SynthesisJob ----------------------------------------------------------

double SynthesisJob::elapsed_ms() const { return ms_between(submitted_at_, Clock::now()); }

bool SynthesisJob::next(Item & out, std::chrono::milliseconds timeout) {
    bool unparked = false;
    {
        std::unique_lock lock(mutex_);
        if (terminal_delivered_) return false;
        const auto ready = [this] { return !queue_.empty(); };
        if (timeout == std::chrono::milliseconds::max()) {
            ready_.wait(lock, ready);
        } else if (!ready_.wait_for(lock, timeout, ready)) {
            return false;
        }
        out = std::move(queue_.front());
        queue_.pop_front();
        last_read_ = Clock::now();
        if (out.kind == Kind::Audio) {
            buffered_frames_ -= std::min<uint64_t>(buffered_frames_, out.pcm.size());
            if (parked_ && audio::frames_to_ms(buffered_frames_, sample_rate_) <= low_water_ms_) {
                parked_ = false;
                unparked = true;
            }
        } else if (out.kind == Kind::End || out.kind == Kind::Error) {
            terminal_delivered_ = true;
        }
    }
    if (unparked && notify_service_) notify_service_();
    return true;
}

void SynthesisJob::cancel() {
    if (cancelled_.exchange(true, std::memory_order_acq_rel)) return;
    {
        std::lock_guard lock(mutex_);
        if (terminal_delivered_) return;
        // Whatever was synthesized but not yet consumed is stale the moment the user says stop.
        std::erase_if(queue_, [](const Item & item) { return item.kind == Kind::Audio || item.kind == Kind::Segment; });
        buffered_frames_ = 0;
        parked_ = false;
        stats_.cancelled = true;
        if (terminal_pushed_) {
            for (Item & item : queue_) {
                if (item.kind == Kind::End) item.stats.cancelled = true;
            }
        } else {
            stats_.total_ms = elapsed_ms();
            stats_.audio_ms = audio::frames_to_ms(stats_.audio_frames, sample_rate_);
            stats_.rtf = stats_.audio_ms > 0 ? stats_.synth_ms / stats_.audio_ms : 0;
            Item end;
            end.kind = Kind::End;
            end.stats = stats_;
            queue_.push_back(std::move(end));
            terminal_pushed_ = true;
            outcome_ = Outcome::Cancelled;
        }
    }
    ready_.notify_all();
    if (notify_service_) notify_service_();
}

SynthesisJob::RunState SynthesisJob::run_state() const {
    std::lock_guard lock(mutex_);
    if (terminal_pushed_) return RunState::Done;
    return parked_ ? RunState::Parked : RunState::Runnable;
}

SynthesisJob::Outcome SynthesisJob::outcome() const {
    std::lock_guard lock(mutex_);
    return outcome_;
}

std::optional<SynthesisJob::Clock::time_point> SynthesisJob::parked_since() const {
    std::lock_guard lock(mutex_);
    if (!parked_ || terminal_pushed_) return std::nullopt;
    return last_read_;
}

void SynthesisJob::commit_segment(const SegmentInfo & info_in, std::vector<int16_t> pcm, int sample_rate,
                                  double synth_ms, double load_ms, const std::string & backend) {
    {
        std::lock_guard lock(mutex_);
        if (terminal_pushed_) return;  // cancelled while this segment was being synthesized
        if (!started_) {
            started_ = true;
            sample_rate_ = sample_rate;
            stats_.sample_rate = sample_rate;
            stats_.backend = backend;
            stats_.first_audio_ms = elapsed_ms();
            Item start;
            start.kind = Kind::Start;
            start.format = AudioFormat{sample_rate, 1};
            queue_.push_back(std::move(start));
        }
        SegmentInfo info = info_in;
        info.audio_offset_frames = stats_.audio_frames;
        info.audio_frames = pcm.size();
        stats_.audio_frames += pcm.size();
        stats_.segments += 1;
        stats_.synth_ms += synth_ms;
        stats_.load_ms += load_ms;
        const bool last = info.index + 1 >= info.count;

        Item segment;
        segment.kind = Kind::Segment;
        segment.segment = std::move(info);
        queue_.push_back(std::move(segment));
        if (!pcm.empty()) {
            buffered_frames_ += pcm.size();
            Item audio_item;
            audio_item.kind = Kind::Audio;
            audio_item.pcm = std::move(pcm);
            queue_.push_back(std::move(audio_item));
        }
        if (last) {
            stats_.total_ms = elapsed_ms();
            stats_.audio_ms = audio::frames_to_ms(stats_.audio_frames, sample_rate_);
            stats_.rtf = stats_.audio_ms > 0 ? stats_.synth_ms / stats_.audio_ms : 0;
            Item end;
            end.kind = Kind::End;
            end.stats = stats_;
            queue_.push_back(std::move(end));
            terminal_pushed_ = true;
            outcome_ = Outcome::Completed;
        } else if (high_water_ms_ > 0 && audio::frames_to_ms(buffered_frames_, sample_rate_) >= high_water_ms_) {
            // The consumer is far behind. Stop spending inference time on audio nobody has asked
            // for yet; the abandonment timer starts now.
            parked_ = true;
            last_read_ = Clock::now();
        }
    }
    ready_.notify_all();
}

void SynthesisJob::complete_empty(int sample_rate) {
    {
        std::lock_guard lock(mutex_);
        if (terminal_pushed_) return;
        started_ = true;
        sample_rate_ = sample_rate;
        stats_.sample_rate = sample_rate;
        stats_.total_ms = elapsed_ms();
        Item start;
        start.kind = Kind::Start;
        start.format = AudioFormat{sample_rate, 1};
        queue_.push_back(std::move(start));
        Item end;
        end.kind = Kind::End;
        end.stats = stats_;
        queue_.push_back(std::move(end));
        terminal_pushed_ = true;
        outcome_ = Outcome::Completed;
    }
    ready_.notify_all();
}

void SynthesisJob::fail(ErrorCode code, const std::string & message) {
    {
        std::lock_guard lock(mutex_);
        if (terminal_pushed_) return;
        parked_ = false;
        Item error;
        error.kind = Kind::Error;
        error.code = code;
        error.message = message;
        queue_.push_back(std::move(error));
        terminal_pushed_ = true;
        outcome_ = Outcome::Failed;
    }
    ready_.notify_all();
}

// ---- TtsService ------------------------------------------------------------

struct TtsService::ControlTask {
    std::function<void()> run;
    std::promise<void> done;
};

// Jobs can outlive the service. They reach it through this link, which the destructor severs.
struct TtsService::Link {
    std::mutex mutex;
    TtsService * service = nullptr;
};

TtsService::TtsService(std::unique_ptr<IEngine> engine, std::shared_ptr<Catalog> catalog, ServiceConfig config,
                       std::unique_ptr<platform::HttpFetcher> fetcher)
    : engine_(std::move(engine)),
      catalog_(std::move(catalog)),
      config_(std::move(config)),
      started_at_(Clock::now()),
      link_(std::make_shared<Link>()) {
    if (!engine_ || !catalog_) throw Error(ErrorCode::InvalidArgument, "TtsService needs an engine and a catalog");
    ModelDownloader::Options download_options;
    download_options.base_url = config_.download_base_url;
    downloader_ = std::make_unique<ModelDownloader>(catalog_, fetcher ? std::move(fetcher) : platform::make_http_fetcher(),
                                                    std::move(download_options));
    link_->service = this;
    // What the engine library has no code for could only be downloaded, never spoken with.
    catalog_->keep_families(engine_->families());
    catalog_->set_reference_voices(read_voice_store(config_.voices_dir, config_.shipped_voices_dir));
    if (!config_.state_dir.empty()) prepared_ = load_preparations(config_.state_dir / "prepared.json");
    if (!config_.state_dir.empty()) {
        // What another engine measured says nothing of this one.
        check_ = load_check(config_.state_dir / "check.json");
        if (check_.engine != engine_->version()) check_ = CheckReport();
    }
    for (auto it = prepared_.begin(); it != prepared_.end();) {
        const auto model = catalog_->find_model(it->first);
        // Found with other files than the catalog names now, or by another engine, or with the
        // catalog of another version of the program: it says nothing of what is here.
        if (!model || model->revision != it->second.revision || it->second.engine != engine_->version() ||
            it->second.program != UTTS_VERSION_STRING) {
            it = prepared_.erase(it);
            continue;
        }
        catalog_->set_preparation(it->first, it->second);
        ++it;
    }
    if (config_.auto_prepare) {
        // A model nobody of this project has tried, installed and never prepared: its files came
        // by other means, or what was known of it is gone.
        // And, with the service set to a graphics card, any model never tried on it.
        const std::string backend = config_.backend.empty() ? "cpu" : config_.backend;
        for (const auto & model : catalog_->models()) {
            if (!model->installed || model->built_in) continue;
            const bool unknown = model->derived_voices && model->preparation.state == Preparation::State::None;
            if (unknown || (backend != "cpu" && model->preparation.asked_backend != backend)) {
                prepare_queue_.push_back(model->id);
                Preparation pending;
                pending.state = Preparation::State::Pending;
                catalog_->set_preparation(model->id, pending);
            }
        }
        // Through the link: a download may end while the service is being taken down.
        // A model this project tried is as its catalog entry says, on the processor: it is
        // ready the moment its files are. On a graphics card it is tried like any other.
        downloader_->on_installed([link = link_](const std::string & id) {
            std::lock_guard lock(link->mutex);
            if (!link->service) return;
            const auto model = link->service->catalog_->find_model(id);
            bool on_processor = false;
            {
                std::lock_guard settings(link->service->mutex_);
                on_processor = link->service->config_.backend.empty() || link->service->config_.backend == "cpu";
            }
            if (model && (model->derived_voices || !on_processor)) link->service->queue_preparation(id);
        });
    }
    if (!config_.default_model.empty()) {
        try {
            catalog_->set_default_model(config_.default_model);
        } catch (const Error & e) {
            log::warn("configured default model ignored: ", e.what());
        }
    }
    // The engine builds the graph of a model by recursion, which gets deeper with the text it is
    // given: on the stack the system gives a thread by itself, half a megabyte on macOS, a long
    // sentence ended the program. The main thread of a program has eight times that or more.
    worker_ = platform::Thread([this] { worker_loop(); }, kWorkerStackBytes);

    if (config_.preload_default_model) {
        const auto model = catalog_->find_model(catalog_->default_model());
        if (model && model->installed) {
            auto task = std::make_shared<ControlTask>();
            task->run = [this, model] {
                double load_ms = 0;
                ensure_loaded(model, load_ms);
            };
            {
                std::lock_guard lock(mutex_);
                control_.push_back(std::move(task));
            }
            wake_.notify_all();
        } else {
            log::warn("preload skipped: the default model is not installed");
        }
    }
}

TtsService::~TtsService() {
    {
        std::lock_guard lock(link_->mutex);
        link_->service = nullptr;
    }
    std::vector<std::shared_ptr<SynthesisJob>> pending;
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
        pending = jobs_;
    }
    wake_.notify_all();
    // Releases consumers blocked in next(); the worker drops the segment it is on, if any.
    for (const auto & job : pending) job->cancel();
    if (worker_.joinable()) worker_.join();
}

void TtsService::wake() {
    // Taking the mutex orders this notification after the worker's last look at the job states.
    { std::lock_guard lock(mutex_); }
    wake_.notify_all();
}

std::shared_ptr<SynthesisJob> TtsService::submit(SynthesisRequest request) {
    const auto max_chars = static_cast<size_t>(std::max(1, config_.max_text_chars));
    if (request.text.size() > max_chars && text::count_code_points(request.text) > max_chars) {
        throw Error(ErrorCode::InvalidArgument,
                    "text is longer than the configured limit of " + std::to_string(max_chars) + " characters");
    }
    if (!std::isfinite(request.speed) || request.speed <= 0) {
        throw Error(ErrorCode::InvalidArgument, "speed must be a positive number");
    }
    if (!std::isfinite(request.volume) || request.volume < 0) {
        throw Error(ErrorCode::InvalidArgument, "volume must be zero or a positive number");
    }
    request.speed = std::clamp(request.speed, kMinSpeed, kMaxSpeed);
    request.volume = std::min(request.volume, kMaxVolume);

    std::string speakable = text::sanitize_utf8(request.text);
    if (request.input_format == InputFormat::Markdown) speakable = text::strip_markdown(speakable);

    ResolvedVoice resolved = catalog_->resolve(request.model, request.voice);
    const ModelInfo & model = *resolved.model;
    if (model.voices.empty()) {
        // Only an entry taken from audio.cpp's specs can be without a voice.
        throw Error(ErrorCode::NotFound,
                    model.preparation.state == Preparation::State::Failed
                        ? "model '" + model.id + "' could not be prepared: " + model.preparation.error
                        : "model '" + model.id + "' speaks with the voice of a recording, and the voice store has none it can use");
    }
    if (request.voice.empty() && !request.language.empty()) {
        // Only a language was given: use the model's first voice for it rather than reading, say,
        // Spanish text with the default English voice.
        if (const VoiceInfo * match = first_voice_for_language(model, request.language)) resolved.voice = *match;
    }

    std::string engine_language = resolved.voice.engine_language;
    if (!request.language.empty() && !language_matches(resolved.voice.language, request.language)) {
        // An explicit language that differs from the voice's wins; translate it to the engine's
        // spelling when another voice of the model documents it.
        const VoiceInfo * match = first_voice_for_language(model, request.language);
        engine_language = match && !match->engine_language.empty() ? match->engine_language
                                                                   : lower_ascii(request.language);
    }
    // A model whose catalog entry names no engine language for any voice speaks one language and
    // takes no language option: its engine would refuse the request for carrying one.
    if (std::none_of(model.voices.begin(), model.voices.end(), [](const VoiceInfo & voice) { return !voice.engine_language.empty(); })) {
        engine_language.clear();
    }

    text::SegmenterOptions options;
    options.first_chunk_chars = static_cast<size_t>(std::max(16, config_.first_chunk_chars));
    int max_chunk = model.max_chunk_chars > 0 ? model.max_chunk_chars : 240;
    if (const auto it = model.max_chunk_chars_by_language.find(engine_language);
        it != model.max_chunk_chars_by_language.end() && it->second > 0) {
        max_chunk = it->second;
    }
    options.max_chunk_chars = static_cast<size_t>(max_chunk);
    options.first_chunk_chars = std::min(options.first_chunk_chars, options.max_chunk_chars);
    options.quick_start_chars = static_cast<size_t>(std::max(0, config_.quick_start_chars));
    if (!request.streaming || request.priority == Priority::Batch) {
        // Nobody listens while it is produced, so there is no first audio to hurry.
        options.first_chunk_chars = options.max_chunk_chars;
        options.quick_start_chars = 0;
    }
    {
        // Plan for the speed this model has actually shown on this machine, once that is known.
        std::lock_guard lock(mutex_);
        if (const auto it = measured_.find(model.id); it != measured_.end()) {
            // Audio that the service speeds up itself plays out that much sooner.
            options.expected_rtf = it->second.rtf * (it->second.native_speed ? 1.0 : static_cast<double>(request.speed));
            options.call_overhead_chars = it->second.overhead_chars;
        } else if (const double checked = checked_rtf_locked(model.id); checked > 0) {
            // Not since the service started, but the check of the computer measured it.
            options.expected_rtf = checked;
        }
        // A check of the computer gives way to what somebody wants to hear.
        if (check_.state == CheckReport::State::Running) check_yields_ = true;
    }

    std::shared_ptr<SynthesisJob> job(new SynthesisJob());
    job->request_ = std::move(request);
    job->model_ = resolved.model;
    job->voice_ = resolved.voice;
    job->engine_language_ = std::move(engine_language);
    job->text_ = std::move(speakable);
    job->segments_ = text::segment_text(job->text_, options);
    const double planned_rtf = options.expected_rtf;
    job->submitted_at_ = Clock::now();
    job->waiting_since_ = job->submitted_at_;
    job->last_read_ = job->submitted_at_;
    job->high_water_ms_ = config_.output_high_water_ms;
    job->low_water_ms_ = std::min(config_.output_low_water_ms, config_.output_high_water_ms);
    job->stats_.model = model.id;
    job->stats_.voice = job->voice_.id;
    job->notify_service_ = [link = link_] {
        std::lock_guard lock(link->mutex);
        if (link->service) link->service->wake();
    };

    const bool nothing_to_say = job->segments_.empty();
    {
        std::lock_guard lock(mutex_);
        if (stopping_) throw Error(ErrorCode::Internal, "the service is shutting down");
        if (!nothing_to_say && jobs_.size() >= kMaxActiveJobs) {
            throw Error(ErrorCode::Busy, "too many queued synthesis requests");
        }
        job->id_ = next_job_id_++;
        metrics_.requests_total += 1;
        if (nothing_to_say) {
            metrics_.requests_completed += 1;
        } else {
            jobs_.push_back(job);
        }
    }
    if (nothing_to_say) {
        // Whitespace or punctuation only. Speech APIs expect this to succeed silently.
        job->complete_empty(model.sample_rate > 0 ? model.sample_rate : 24000);
    } else {
        if (log::level() <= log::Level::Debug) {
            // How the text was divided, for whoever is told that the reading halts: the length
            // of each segment and the break it ends at (sentence, clause, word).
            std::string plan;
            for (const text::Segment & segment : job->segments_) {
                if (plan.size() > 400) {
                    plan += " ...";
                    break;
                }
                plan += ' ' + std::to_string(segment.cost) +
                        (segment.ends_at == text::Break::Sentence ? 's' : segment.ends_at == text::Break::Clause ? 'c' : 'w');
            }
            char speed[32];
            std::snprintf(speed, sizeof(speed), "%.2f", planned_rtf);
            log::debug("job ", job->id_, ": ", job->segments_.size(), " segments planned for an engine that takes ", speed,
                       " of the time its audio lasts", planned_rtf >= text::kKeepsUpRtf ? " (it does not keep up: whole sentences)" : "",
                       ":", plan);
        }
        wake_.notify_all();
    }
    return job;
}

bool TtsService::cancel(uint64_t job_id) {
    std::shared_ptr<SynthesisJob> target;
    {
        std::lock_guard lock(mutex_);
        for (const auto & job : jobs_) {
            if (job->id_ == job_id) {
                target = job;
                break;
            }
        }
    }
    if (!target) return false;
    target->cancel();  // outside the lock: cancel() calls back into wake()
    return true;
}

size_t TtsService::cancel_all(const std::string & client) {
    std::vector<std::shared_ptr<SynthesisJob>> targets;
    {
        std::lock_guard lock(mutex_);
        for (const auto & job : jobs_) {
            if (client.empty() || job->request_.client == client) targets.push_back(job);
        }
    }
    size_t cancelled = 0;
    for (const auto & job : targets) {
        if (!job->cancelled()) {
            job->cancel();
            ++cancelled;
        }
    }
    return cancelled;
}

void TtsService::run_on_worker(std::function<void()> task) {
    if (worker_.is_current()) {
        task();
        return;
    }
    auto control = std::make_shared<ControlTask>();
    control->run = std::move(task);
    std::future<void> done = control->done.get_future();
    {
        std::lock_guard lock(mutex_);
        if (stopping_) throw Error(ErrorCode::Internal, "the service is shutting down");
        control_.push_back(std::move(control));
    }
    wake_.notify_all();
    done.get();
}

void TtsService::load_model(const std::string & model_id) {
    const std::string id = model_id.empty() ? catalog_->default_model() : model_id;
    const auto info = catalog_->find_model(id);
    if (!info) throw Error(ErrorCode::NotFound, "unknown model '" + id + "'");
    if (!info->installed) throw Error(ErrorCode::ModelNotInstalled, "model '" + id + "' is not installed");
    run_on_worker([this, info] {
        double load_ms = 0;
        ensure_loaded(info, load_ms);
    });
}

void TtsService::queue_preparation(const std::string & model_id) {
    {
        std::lock_guard lock(mutex_);
        if (stopping_) return;
        if (std::find(prepare_queue_.begin(), prepare_queue_.end(), model_id) != prepare_queue_.end()) return;
        prepare_queue_.push_back(model_id);
    }
    Preparation pending;
    pending.state = Preparation::State::Pending;
    catalog_->set_preparation(model_id, pending);
    wake_.notify_all();
}

void TtsService::prepare_model(const std::string & model_id) {
    const auto info = catalog_->named_model(model_id);
    if (!info->installed) throw Error(ErrorCode::ModelNotInstalled, "model '" + info->id + "' is not installed");
    if (info->built_in) return;  // the voices of the system: there is nothing to find out by trying
    if (info->preparation.state == Preparation::State::Pending || info->preparation.state == Preparation::State::Running) return;
    queue_preparation(info->id);
}

size_t TtsService::refresh_voices() {
    std::filesystem::path users;
    std::filesystem::path shipped;
    {
        std::lock_guard lock(mutex_);
        users = config_.voices_dir;
        shipped = config_.shipped_voices_dir;
    }
    std::vector<ReferenceVoice> voices = read_voice_store(users, shipped);
    const size_t count = voices.size();
    catalog_->set_reference_voices(std::move(voices));
    return count;
}

ServiceConfig TtsService::config() const {
    std::lock_guard lock(mutex_);
    return config_;
}

Relocation TtsService::move_models(const std::filesystem::path & folder) {
    Relocation result;
    if (downloader_->installs_into(folder)) {
        result.from = result.to = folder;
        result.roots = catalog_->model_roots();
        return result;
    }
    const auto refuse_while_busy = [this] {
        for (const DownloadStatus & download : downloader_->list()) {
            if (download.active()) {
                throw Error(ErrorCode::Busy, "'" + download.model +
                                                 "' is being downloaded; wait for it, or cancel it, before changing the models folder");
            }
        }
        std::lock_guard lock(mutex_);
        for (const auto & job : jobs_) {
            if (job->run_state() != SynthesisJob::RunState::Done) {
                throw Error(ErrorCode::Busy, "something is being read; stop it before changing the models folder");
            }
        }
    };
    // Said at once, not when the sentence that is being read has ended.
    refuse_while_busy();
    // On the inference thread: no model is loaded and nothing is read while they move.
    run_on_worker([this, &folder, &result, &refuse_while_busy] {
        refuse_while_busy();
        std::filesystem::path file;
        {
            std::lock_guard lock(mutex_);
            file = config_.file;
        }
        std::vector<std::filesystem::path> both{folder};
        for (const auto & root : catalog_->model_roots()) both.push_back(root);
        result = downloader_->relocate(
            folder,
            [this] {
                std::lock_guard lock(mutex_);
                return stopping_;
            },
            [&] {
                // The new folder is known to be good, and nothing has moved yet. First the
                // configuration names both folders, so that a service that is stopped half way
                // finds every model when it starts again.
                if (!file.empty()) save_model_dirs(file, both);
                // Then the models are let go of: the engine keeps the file of a loaded one open.
                while (!loaded_.empty()) unload_now(loaded_.begin()->first);
            });
        if (!file.empty()) {
            try {
                save_model_dirs(file, result.roots);
            } catch (const Error & e) {
                log::warn("the models moved, but the configuration still names their old folder too: ", e.what());
            }
        }
        std::lock_guard lock(mutex_);
        config_.model_dirs = result.roots;
    });
    return result;
}

ServiceConfig TtsService::change_settings(const SettingsChange & change, Relocation * relocation) {
    validate(change);
    if (change.default_model && !catalog_->find_model(*change.default_model)) {
        throw Error(ErrorCode::NotFound, "unknown model '" + *change.default_model + "'");
    }
    // The models folder first: it is the one change the service may be too busy for.
    if (change.models_dir) {
        Relocation moved = move_models(models_dir_from_setting(*change.models_dir));
        if (relocation) *relocation = std::move(moved);
    }
    std::filesystem::path file;
    {
        std::lock_guard lock(mutex_);
        file = config_.file;
    }
    SettingsChange others = change;
    others.models_dir.reset();
    // The file first: a setting that cannot be kept is not applied either.
    if (!file.empty() && !others.empty()) save_settings(file, others);

    // The worker reads these settings without a lock, so it is the one that writes them.
    run_on_worker([this, &change] {
        bool reload = false;
        size_t limit = 0;
        {
            std::lock_guard lock(mutex_);
            reload = (change.backend && *change.backend != config_.backend) || (change.device && *change.device != config_.device) ||
                     (change.threads && *change.threads != config_.threads);
            if (change.default_model) config_.default_model = *change.default_model;
            if (change.backend) config_.backend = *change.backend;
            if (change.device) config_.device = *change.device;
            if (change.threads) config_.threads = *change.threads;
            if (change.max_loaded_models) config_.max_loaded_models = *change.max_loaded_models;
            if (change.idle_unload_seconds) config_.idle_unload_seconds = *change.idle_unload_seconds;
            if (change.min_free_memory_mb) config_.min_free_memory_mb = *change.min_free_memory_mb;
            limit = config_.max_loaded_models > 0 ? static_cast<size_t>(config_.max_loaded_models) : 0;
        }
        if (change.default_model) catalog_->set_default_model(*change.default_model);
        if (reload) {
            while (!loaded_.empty()) unload_now(loaded_.begin()->first);
            {
                // How fast the models were is how fast they were on what they ran on then.
                std::lock_guard lock(mutex_);
                measured_.clear();
            }
            // On a graphics card the first run of a model is the slow one, and some models do not
            // run there at all: better found now than in the middle of a text.
            if (config_.auto_prepare && change.backend && config_.backend != "cpu") {
                for (const auto & model : catalog_->models()) {
                    if (model->installed && !model->built_in && model->preparation.asked_backend != config_.backend) {
                        queue_preparation(model->id);
                    }
                }
            }
        } else if (limit > 0) {
            while (models_in_memory() > limit && evict_least_recent({})) {}
        }
    });
    return config();
}

bool TtsService::unload_model(const std::string & model_id) {
    bool unloaded = false;
    run_on_worker([this, &model_id, &unloaded] { unloaded = unload_now(model_id); });
    return unloaded;
}

uint64_t TtsService::remove_model(const std::string & name) {
    const std::string id = catalog_->named_model(name)->id;
    {
        std::lock_guard lock(mutex_);
        if (model_has_jobs_locked(id)) throw Error(ErrorCode::Busy, "'" + id + "' is in use; cancel what is being read first");
    }
    unload_model(id);  // the engine keeps the file open while the model is loaded
    const uint64_t freed = downloader_->remove(id);
    // What was found of it was found of those files.
    run_on_worker([this, &id] {
        std::filesystem::path file;
        {
            std::lock_guard lock(mutex_);
            if (!config_.state_dir.empty()) file = config_.state_dir / "prepared.json";
            std::erase(prepare_queue_, id);
        }
        catalog_->set_preparation(id, Preparation{});
        if (prepared_.erase(id) == 0 || file.empty()) return;
        try {
            save_preparations(file, prepared_);
        } catch (const Error & e) {
            log::warn("what preparing the models found is not kept: ", e.what());
        }
    });
    return freed;
}

size_t TtsService::unload_all() {
    size_t count = 0;
    run_on_worker([this, &count] {
        while (!loaded_.empty()) {
            const std::string id = loaded_.begin()->first;
            if (unload_now(id)) ++count;
        }
    });
    return count;
}

std::vector<LoadedModelStatus> TtsService::loaded_models() const {
    std::lock_guard lock(mutex_);
    std::vector<LoadedModelStatus> result = loaded_status_;
    const auto now = Clock::now();
    for (size_t i = 0; i < result.size() && i < loaded_last_used_.size(); ++i) {
        result[i].idle_seconds = std::chrono::duration<double>(now - loaded_last_used_[i]).count();
    }
    return result;
}

ServiceMetrics TtsService::metrics() {
    ServiceMetrics result;
    {
        std::lock_guard lock(mutex_);
        reap_locked();
        result = metrics_;
        result.active_jobs = static_cast<uint32_t>(jobs_.size());
    }
    result.uptime_seconds = std::chrono::duration<double>(Clock::now() - started_at_).count();
    result.process_memory = platform::process_memory();
    result.system_memory = platform::system_memory();
    return result;
}

// Removes finished jobs from the run list and folds their numbers into the service metrics.
void TtsService::reap_locked() {
    std::erase_if(jobs_, [this](const std::shared_ptr<SynthesisJob> & job) {
        std::lock_guard job_lock(job->mutex_);
        if (!job->terminal_pushed_) return false;
        const SynthesisStats & stats = job->stats_;
        metrics_.segments_total += stats.segments;
        metrics_.synth_ms_total += stats.synth_ms;
        metrics_.audio_ms_total += audio::frames_to_ms(stats.audio_frames, job->sample_rate_);
        switch (job->outcome_) {
            case SynthesisJob::Outcome::Completed:
                metrics_.requests_completed += 1;
                metrics_.last_first_audio_ms = stats.first_audio_ms;
                metrics_.last_rtf = stats.rtf;
                break;
            case SynthesisJob::Outcome::Cancelled:
                metrics_.requests_cancelled += 1;
                break;
            case SynthesisJob::Outcome::Failed:
                metrics_.requests_failed += 1;
                break;
            case SynthesisJob::Outcome::Pending:
                break;
        }
        return true;
    });
}

std::shared_ptr<SynthesisJob> TtsService::pick_job_locked() {
    std::shared_ptr<SynthesisJob> best;
    std::tuple<int, int, uint64_t> best_key{};
    const auto now = Clock::now();
    for (const auto & job : jobs_) {
        if (job->run_state() != SynthesisJob::RunState::Runnable) continue;
        const bool resident = loaded_.find(job->model_->id) != loaded_.end();
        const bool waited_enough = now - job->waiting_since_ >= kModelSwapPatience;
        const std::tuple<int, int, uint64_t> key{static_cast<int>(job->request_.priority),
                                                 resident || waited_enough ? 0 : 1, job->served_seq_};
        if (!best || key < best_key) {
            best = job;
            best_key = key;
        }
    }
    return best;
}

bool TtsService::model_has_jobs_locked(const std::string & model_id) const {
    for (const auto & job : jobs_) {
        if (job->model_->id == model_id && job->run_state() != SynthesisJob::RunState::Done) return true;
    }
    return false;
}

std::optional<TtsService::Clock::time_point> TtsService::next_deadline_locked() const {
    std::optional<Clock::time_point> deadline;
    const auto consider = [&deadline](Clock::time_point candidate) {
        if (!deadline || candidate < *deadline) deadline = candidate;
    };
    if (config_.idle_unload_seconds > 0) {
        for (const auto & [id, model] : loaded_) {
            if (!model_has_jobs_locked(id)) {
                consider(model.last_used + std::chrono::seconds(config_.idle_unload_seconds));
            }
        }
    }
    if (config_.abandoned_job_seconds > 0) {
        for (const auto & job : jobs_) {
            if (const auto since = job->parked_since()) {
                consider(*since + std::chrono::seconds(config_.abandoned_job_seconds));
            }
        }
    }
    return deadline;
}

bool TtsService::maintenance(std::unique_lock<std::mutex> & lock) {
    const auto now = Clock::now();
    std::vector<std::string> idle_models;
    if (config_.idle_unload_seconds > 0) {
        for (const auto & [id, model] : loaded_) {
            if (now - model.last_used >= std::chrono::seconds(config_.idle_unload_seconds) &&
                !model_has_jobs_locked(id)) {
                idle_models.push_back(id);
            }
        }
    }
    std::vector<std::shared_ptr<SynthesisJob>> abandoned;
    if (config_.abandoned_job_seconds > 0) {
        for (const auto & job : jobs_) {
            const auto since = job->parked_since();
            if (since && now - *since >= std::chrono::seconds(config_.abandoned_job_seconds)) abandoned.push_back(job);
        }
    }
    if (idle_models.empty() && abandoned.empty()) return false;

    lock.unlock();
    for (const auto & job : abandoned) {
        log::warn("job ", job->id_, " cancelled: its audio was not read for ", config_.abandoned_job_seconds, " s");
        job->cancel();
    }
    for (const std::string & id : idle_models) {
        log::info("unloading idle model ", id);
        unload_now(id);
    }
    lock.lock();
    return true;
}

void TtsService::publish_loaded() {
    std::vector<LoadedModelStatus> status;
    std::vector<Clock::time_point> last_used;
    for (const auto & [id, model] : loaded_) {
        LoadedModelStatus entry;
        entry.id = id;
        entry.family = model.info->family;
        entry.backend = model.backend;
        entry.threads = model.threads;
        entry.load_ms = model.load_ms;
        entry.requests = model.requests;
        entry.resident_delta_bytes = model.resident_delta_bytes;
        status.push_back(std::move(entry));
        last_used.push_back(model.last_used);
    }
    std::lock_guard lock(mutex_);
    loaded_status_ = std::move(status);
    loaded_last_used_ = std::move(last_used);
}

bool TtsService::unload_now(const std::string & model_id) {
    const auto it = loaded_.find(model_id);
    if (it == loaded_.end()) return false;
    // The session references the model, so it goes first.
    it->second.session.reset();
    it->second.model.reset();
    loaded_.erase(it);
    platform::trim_process_memory();
    {
        std::lock_guard lock(mutex_);
        metrics_.model_unloads += 1;
    }
    publish_loaded();
    return true;
}

bool TtsService::evict_least_recent(const std::string & keep) {
    const LoadedModel * victim = nullptr;
    for (const auto & [id, model] : loaded_) {
        // The voices of the system hold no memory worth the name: sending them away makes no room.
        if (id == keep || model.info->built_in) continue;
        if (!victim || model.last_used < victim->last_used) victim = &model;
    }
    if (!victim) return false;
    const std::string id = victim->info->id;
    log::info("unloading model ", id, " to make room");
    return unload_now(id);
}

TtsService::LoadedModel & TtsService::ensure_loaded(const std::shared_ptr<const ModelInfo> & info, double & load_ms) {
    load_ms = 0;
    if (const auto it = loaded_.find(info->id); it != loaded_.end()) return it->second;

    make_room(*info);
    const Preparation & prepared = info->preparation;
    const bool known = prepared.state == Preparation::State::Ready;

    const platform::ProcessMemory before = platform::process_memory();
    const auto started = Clock::now();

    LoadedModel loaded;
    loaded.info = info;
    try {
        EngineModelSpec model_spec;
        model_spec.path = info->entry_path;
        model_spec.family = info->family;
        model_spec.load_options = info->load_options;
        loaded.model = engine_->load_model(model_spec);

        EngineSessionSpec session_spec;
        const std::string configured = config_.backend.empty() ? "cpu" : config_.backend;
        const EngineTarget target = target_for(*info, configured, config_.device);
        session_spec.backend = target.backend;
        session_spec.device = target.device;
        // What preparing the model found: the task it speaks under, and that the backend the
        // service is set to does not run it.
        if (known && !prepared.task.empty()) session_spec.task = prepared.task;
        if (known && prepared.asked_backend == configured && prepared.backend == "cpu") {
            session_spec.backend = "cpu";
            session_spec.device = 0;
        }
        session_spec.threads = config_.effective_threads();
        session_spec.session_options = info->session_options;
        try {
            loaded.session = loaded.model->create_session(session_spec);
        } catch (const Error & e) {
            if (session_spec.backend == "cpu") throw;
            log::warn("backend ", session_spec.backend, " failed for ", info->id, " (", e.what(), "); using cpu");
            session_spec.backend = "cpu";
            loaded.session = loaded.model->create_session(session_spec);
        }
        loaded.backend = loaded.session->backend();
        loaded.threads = session_spec.threads;
    } catch (const Error &) {
        throw;
    } catch (const std::bad_alloc &) {
        throw Error(ErrorCode::OutOfMemory, "out of memory while loading '" + info->id + "'");
    } catch (const std::exception & e) {
        throw Error(ErrorCode::ModelLoadFailed, "loading '" + info->id + "' failed: " + e.what());
    }

    const auto finished = Clock::now();
    const platform::ProcessMemory after = platform::process_memory();
    loaded.load_ms = ms_between(started, finished);
    loaded.last_used = finished;
    loaded.resident_delta_bytes =
        after.resident_bytes > before.resident_bytes ? after.resident_bytes - before.resident_bytes : 0;
    load_ms = loaded.load_ms;
    log::info("loaded model ", info->id, " on ", loaded.backend, " with ", loaded.threads, " threads in ",
              static_cast<long long>(loaded.load_ms), " ms");

    const auto [it, inserted] = loaded_.emplace(info->id, std::move(loaded));
    (void)inserted;
    {
        std::lock_guard lock(mutex_);
        metrics_.model_loads += 1;
        metrics_.last_load_ms = load_ms;
    }
    publish_loaded();
    return it->second;
}

EngineTarget TtsService::target_for(const ModelInfo & info, const std::string & backend, int device) {
    if (backend.empty() || backend == "cpu") return {};
    const EngineTarget target = choose_target(backend, device, engine_->devices());
    if (target.backend != "cpu" && target.backend != "best" && !info.backends.empty() &&
        std::find(info.backends.begin(), info.backends.end(), target.backend) == info.backends.end()) {
        log::warn("model ", info.id, " does not list backend ", target.backend, "; using cpu");
        return {};
    }
    return target;
}

std::vector<EngineDevice> TtsService::engine_devices() {
    {
        std::lock_guard lock(mutex_);
        if (devices_known_) return devices_;
    }
    // On the inference thread, as everything else the engine is asked: a backend sets itself up
    // the first time its devices are counted, and a session may be doing the same.
    std::vector<EngineDevice> found;
    run_on_worker([this, &found] { found = engine_->devices(); });
    std::lock_guard lock(mutex_);
    devices_ = found;
    devices_known_ = true;
    return found;
}

// ---- The check of the computer ----------------------------------------------------------------

// How fast the check found a model with the settings as they are now, or 0: nothing is known.
double TtsService::checked_rtf_locked(const std::string & model_id) const {
    if (check_.state != CheckReport::State::Done || check_.model != model_id) return 0;
    const std::string backend = config_.backend.empty() ? "cpu" : config_.backend;
    // The settings the check was started with: what they came to was written down then.
    if (check_.current >= 0 && backend == check_.backend && config_.device == check_.device && config_.threads == check_.threads) {
        return check_.results[static_cast<size_t>(check_.current)].rtf();
    }
    CheckTarget now;
    now.backend = backend;
    now.device = config_.device;
    now.threads = config_.effective_threads();
    for (const CheckResult & result : check_.results) {
        if (result.target.same_as(now)) return result.rtf();
    }
    return 0;
}

CheckReport TtsService::check_report() const {
    std::lock_guard lock(mutex_);
    return check_;
}

bool TtsService::cancel_check() {
    {
        std::lock_guard lock(mutex_);
        if (check_.state != CheckReport::State::Running) return false;
        check_cancel_ = true;
    }
    wake_.notify_all();
    return true;
}

CheckReport TtsService::start_check(const std::string & model, const std::string & voice) {
    const ResolvedVoice resolved = catalog_->resolve(model, voice);
    if (!resolved.model->installed) throw Error(ErrorCode::ModelNotInstalled, "model '" + resolved.model->id + "' is not installed");
    const auto refuse_when_busy_locked = [this] {
        if (stopping_) throw Error(ErrorCode::Internal, "the service is shutting down");
        if (check_.state == CheckReport::State::Running) throw Error(ErrorCode::Busy, "this computer is being checked already");
        const bool reading = std::any_of(jobs_.begin(), jobs_.end(), [](const std::shared_ptr<SynthesisJob> & job) {
            return job->run_state() != SynthesisJob::RunState::Done;
        });
        if (reading) throw Error(ErrorCode::Busy, "a text is being read: check the computer when it has ended");
    };
    {
        // Before the engine is asked for its devices: that waits for the segment that is
        // being made, and the answer here does not need it.
        std::lock_guard lock(mutex_);
        refuse_when_busy_locked();
    }
    const std::vector<EngineDevice> devices = engine_devices();

    CheckReport report;
    {
        std::lock_guard lock(mutex_);
        refuse_when_busy_locked();

        // The processor first, with the threads the settings come to and with half of them:
        // where some cores are slower than others, or two threads share one, fewer can be more.
        std::vector<CheckTarget> targets;
        CheckTarget processor;
        processor.threads = config_.effective_threads();
        targets.push_back(processor);
        // The voices of the system are the system's business: they are measured as they are,
        // and no setting of this service makes them faster or slower.
        const bool settings_matter = !resolved.model->built_in;
        if (settings_matter && processor.threads >= 4) {
            processor.threads /= 2;
            targets.push_back(processor);
        }
        for (const EngineDevice & device : devices) {
            if (!settings_matter) break;
            CheckTarget card;
            card.backend = device.backend;
            card.device = device.index;
            card.threads = config_.effective_threads();
            card.name = device.name;
            card.kind = device.kind;
            targets.push_back(card);
        }
        // What the settings come to now. An engine that lists no devices may still have the one
        // the settings name.
        const std::string backend = config_.backend.empty() ? "cpu" : config_.backend;
        const EngineTarget chosen = choose_target(backend, config_.device, devices);
        CheckTarget current;
        current.backend = chosen.backend;
        current.device = chosen.device;
        current.threads = config_.effective_threads();
        report.current = -1;
        for (size_t i = 0; i < targets.size(); ++i) {
            if (targets[i].same_as(current)) report.current = static_cast<int>(i);
        }
        if (!settings_matter) {
            report.current = 0;
        } else if (report.current < 0 && chosen.backend != "best") {
            report.current = static_cast<int>(targets.size());
            targets.push_back(current);
        }

        report.state = CheckReport::State::Running;
        report.model = resolved.model->id;
        report.voice = resolved.voice.id;
        report.engine = engine_->version();
        report.program = UTTS_VERSION_STRING;
        report.backend = backend;
        report.device = config_.device;
        report.threads = config_.threads;
        report.steps = targets.size();
        report.running = targets.front();
        check_ = report;
        check_targets_ = std::move(targets);
        check_waiting_ = true;
        check_cancel_ = false;
        check_yields_ = false;
    }
    wake_.notify_all();
    return report;
}

CheckResult TtsService::measure_here(const std::string & model, const std::string & voice) {
    const ResolvedVoice resolved = catalog_->resolve(model, voice);
    if (!resolved.model->installed) throw Error(ErrorCode::ModelNotInstalled, "model '" + resolved.model->id + "' is not installed");
    CheckResult result;
    run_on_worker([&] { result = measure_now(resolved.model, resolved.voice); });
    return result;
}

CheckResult TtsService::measure_now(const std::shared_ptr<const ModelInfo> & info, const VoiceInfo & voice) {
    CheckResult result;
    result.target.backend = config_.backend.empty() ? "cpu" : config_.backend;
    result.target.device = std::max(config_.device, 0);
    result.target.threads = config_.effective_threads();
    try {
        // A copy that is in memory says nothing of how long the model takes to load.
        unload_now(info->id);
        double load_ms = 0;
        LoadedModel & model = ensure_loaded(info, load_ms);
        result.load_ms = load_ms;
        result.backend = model.backend;

        EngineRequest request;
        request.voice = voice.engine_voice();
        request.options = info->request_options;
        // As a request is given its language: none for a model whose catalog entry names none.
        if (std::any_of(info->voices.begin(), info->voices.end(), [](const VoiceInfo & other) { return !other.engine_language.empty(); })) {
            request.language = voice.engine_language;
        }
        if (!voice.reference_audio.empty()) {
            request.voice_audio = recording(voice.reference_audio);
            if (!voice.reference_text.empty() && !info->reference_text.empty()) request.options["reference_text"] = voice.reference_text;
        }
        const auto say = [&](const std::string & text, double & synth_ms, double & audio_ms) {
            request.text = text;
            const auto started = Clock::now();
            const EngineAudio audio = model.session->synthesize(request);
            synth_ms = ms_between(started, Clock::now());
            if (audio.sample_rate <= 0 || audio.channels <= 0 || audio.samples.empty()) {
                throw Error(ErrorCode::EngineError, "the engine returned no audio");
            }
            audio_ms = audio::frames_to_ms(audio.samples.size() / static_cast<size_t>(audio.channels), audio.sample_rate);
        };
        // A sentence in the language of the voice. The first time is the slow one, most of all
        // on a graphics card: it is what somebody waits for after the model has left the memory.
        const std::string sentence = sentence_for(voice.language);
        say(sentence, result.first_synth_ms, result.first_audio_ms);
        // And then what reading a text is like: as much as a segment of this model holds, three
        // sentences at the most.
        size_t limit = info->max_chunk_chars > 0 ? static_cast<size_t>(info->max_chunk_chars) : 240;
        if (const auto it = info->max_chunk_chars_by_language.find(voice.engine_language);
            it != info->max_chunk_chars_by_language.end() && it->second > 0) {
            limit = static_cast<size_t>(it->second);
        }
        std::string longer = sentence;
        for (int i = 0; i < 2; ++i) {
            if (text::count_code_points(longer) + 1 + text::count_code_points(sentence) > limit) break;
            longer += ' ' + sentence;
        }
        say(longer, result.synth_ms, result.audio_ms);
        model.last_used = Clock::now();
        result.memory_mb = static_cast<double>(platform::process_memory().peak_resident_bytes) / (1024.0 * 1024.0);
    } catch (const Error & e) {
        result.error = e.what();
    } catch (const std::bad_alloc &) {
        result.error = "out of memory";
    } catch (const std::exception & e) {
        result.error = e.what();
    }
    publish_loaded();
    return result;
}

void TtsService::check_now() {
    std::vector<CheckTarget> targets;
    std::string model_id, voice_id;
    std::function<MeasureOutcome(const MeasureJob &)> elsewhere;
    std::filesystem::path file;
    {
        std::lock_guard lock(mutex_);
        if (check_.state != CheckReport::State::Running) return;
        targets = check_targets_;
        model_id = check_.model;
        voice_id = check_.voice;
        elsewhere = config_.measure_elsewhere;
        if (!config_.state_dir.empty()) file = config_.state_dir / "check.json";
    }
    // Stopped by whoever asked for it, by the service going down, or by a text to read.
    const auto reading_locked = [this] {
        return std::any_of(jobs_.begin(), jobs_.end(), [](const std::shared_ptr<SynthesisJob> & job) {
            return job->run_state() != SynthesisJob::RunState::Done;
        });
    };
    const auto cancelled = [this, &reading_locked] {
        std::lock_guard lock(mutex_);
        return stopping_ || check_cancel_ || check_yields_ || reading_locked();
    };
    const auto end = [&](CheckReport::State state, const std::string & why) {
        CheckReport ended;
        {
            std::lock_guard lock(mutex_);
            check_.state = state;
            check_.error = why;
            check_.running = CheckTarget();
            check_.best = fastest(check_.results);
            check_.at = utc_now();
            ended = check_;
        }
        if (state != CheckReport::State::Done) return;
        try {
            save_check(file, ended);
        } catch (const Error & e) {
            log::warn("what the check of the computer found is not kept: ", e.what());
        }
    };

    std::shared_ptr<const ModelInfo> info;
    VoiceInfo voice;
    try {
        const ResolvedVoice resolved = catalog_->resolve(model_id, voice_id);
        info = resolved.model;
        voice = resolved.voice;
        if (!info->installed) throw Error(ErrorCode::ModelNotInstalled, "model '" + info->id + "' is not installed");
    } catch (const Error & e) {
        end(CheckReport::State::Failed, e.what());
        return;
    }
    log::info("checking this computer with model ", info->id, ": ", targets.size(), " ways to run it");

    for (const CheckTarget & target : targets) {
        if (cancelled()) break;
        {
            std::lock_guard lock(mutex_);
            check_.running = target;
        }
        // The other process needs the memory this one holds for its models, and the card.
        while (!loaded_.empty()) unload_now(loaded_.begin()->first);
        platform::trim_process_memory();

        CheckResult result;
        if (elsewhere) {
            MeasureJob job;
            job.model = info->id;
            job.voice = voice.id;
            job.target = target;
            job.model_dirs = catalog_->model_roots();
            job.cancelled = cancelled;
            const MeasureOutcome outcome = elsewhere(job);
            if (cancelled()) break;
            if (outcome.ended) {
                result = outcome.found;
            } else {
                result.error = "the engine did not get through it: " + outcome.problem;
            }
        } else {
            // In this process: the settings are the target's for as long as it takes. The
            // worker is the one that writes them, and it is here.
            std::string backend;
            int device = 0, threads = 0;
            {
                std::lock_guard lock(mutex_);
                backend = std::exchange(config_.backend, target.backend);
                device = std::exchange(config_.device, target.device);
                threads = std::exchange(config_.threads, target.threads);
            }
            result = measure_now(info, voice);
            unload_now(info->id);
            std::lock_guard lock(mutex_);
            config_.backend = backend;
            config_.device = device;
            config_.threads = threads;
        }
        result.target = target;
        // The service does not leave somebody without speech because a card failed, and here
        // that kindness would pass the processor's figures off as the card's.
        if (result.error.empty() && !target.on_processor() && result.backend != target.backend) {
            result.error = "the model does not run on it: the engine used " +
                           std::string(result.backend == "cpu" || result.backend.empty() ? "the processor" : result.backend.c_str()) + " instead";
        }
        if (result.ok()) {
            log::info("check: ", target.on_processor() ? "the processor, " + std::to_string(target.threads) + " threads" : target.backend + " " + std::to_string(target.device) + " " + target.name,
                      ": ", static_cast<long long>(result.synth_ms), " ms for ", static_cast<long long>(result.audio_ms), " ms of speech");
        } else {
            log::info("check: ", target.on_processor() ? "the processor" : target.backend + " " + std::to_string(target.device), ": ", result.error);
        }
        std::lock_guard lock(mutex_);
        check_.results.push_back(std::move(result));
    }
    platform::trim_process_memory();

    bool stopped = false, by_reading = false;
    {
        std::lock_guard lock(mutex_);
        stopped = check_.results.size() < targets.size();
        by_reading = !check_cancel_ && (check_yields_ || reading_locked());
        check_cancel_ = false;
        check_yields_ = false;
    }
    if (stopped) {
        end(CheckReport::State::Cancelled, by_reading ? "a text was read while the computer was being checked" : "it was stopped");
    } else {
        end(CheckReport::State::Done, {});
    }
}

// The models that count for the limit of models in memory: the voices of the system are not
// among them, and no model leaves the memory for them to speak.
size_t TtsService::models_in_memory() const {
    size_t count = 0;
    for (const auto & [id, model] : loaded_) count += model.info->built_in ? 0 : 1;
    return count;
}

void TtsService::make_room(const ModelInfo & info) {
    if (info.built_in) return;
    if (config_.max_loaded_models > 0) {
        while (models_in_memory() >= static_cast<size_t>(config_.max_loaded_models)) {
            if (!evict_least_recent(info.id)) break;
        }
    }
    if (config_.min_free_memory_mb > 0) {
        // Measured resident size when the catalog has one, otherwise a guess from the file sizes.
        const uint64_t estimate = info.ram_mb > 0 ? info.ram_mb * 1024ull * 1024ull : info.download_bytes + info.download_bytes / 4;
        const uint64_t headroom = static_cast<uint64_t>(config_.min_free_memory_mb) * 1024ull * 1024ull;
        platform::MemoryInfo memory = platform::system_memory();
        while (memory.total_bytes > 0 && memory.available_bytes < estimate + headroom) {
            if (!evict_least_recent(info.id)) break;
            memory = platform::system_memory();
        }
        if (memory.total_bytes > 0 && memory.available_bytes < estimate + headroom) {
            throw Error(ErrorCode::OutOfMemory,
                        "not enough free memory to load '" + info.id + "': about " +
                            std::to_string((estimate + headroom) >> 20) + " MiB needed, " +
                            std::to_string(memory.available_bytes >> 20) + " MiB available");
        }
    }
}

std::shared_ptr<const EngineAudio> TtsService::recording(const std::filesystem::path & path) {
    std::error_code ec;
    const auto written = std::filesystem::last_write_time(path, ec);
    if (ec) throw Error(ErrorCode::NotFound, "the recording of the voice is gone: " + platform::utf8_from_path(path));
    if (const auto it = recordings_.find(path); it != recordings_.end() && it->second.written == written) return it->second.audio;
    audio::WavAudio wav = audio::read_wav_file(path, 120.0);
    auto audio = std::make_shared<EngineAudio>();
    audio->samples = std::move(wav.samples);
    audio->sample_rate = wav.sample_rate;
    audio->channels = wav.channels;
    // A handful of voices are in use at a time; the rest need not stay in memory.
    if (recordings_.size() >= 8) recordings_.clear();
    recordings_[path] = Recording{written, audio};
    return audio;
}

Preparation TtsService::probe_or_say_why(const std::shared_ptr<const ModelInfo> & info) {
    Preparation result;
    try {
        result = probe(info);
    } catch (const Error & e) {
        result.error = e.what();
    } catch (const std::bad_alloc &) {
        result.error = "out of memory";
    } catch (const std::exception & e) {
        result.error = e.what();
    }
    if (result.state != Preparation::State::Ready) {
        result.state = Preparation::State::Failed;
        if (result.error.empty()) result.error = "the model did not speak";
    }
    return result;
}

Preparation TtsService::prepare_here(const std::string & model_id) {
    const auto info = catalog_->named_model(model_id);
    if (!info->installed) throw Error(ErrorCode::ModelNotInstalled, "model '" + info->id + "' is not installed");
    Preparation result;
    run_on_worker([&] { result = probe_or_say_why(info); });
    return result;
}

void TtsService::prepare_now(const std::string & model_id) {
    const auto info = catalog_->find_model(model_id);
    if (!info) return;
    std::filesystem::path file;
    PrepareJob job;
    std::function<PrepareOutcome(const PrepareJob &)> elsewhere;
    {
        std::lock_guard lock(mutex_);
        if (!config_.state_dir.empty()) file = config_.state_dir / "prepared.json";
        job.backend = config_.backend.empty() ? "cpu" : config_.backend;
        job.device = config_.device;
        job.threads = config_.effective_threads();
        elsewhere = config_.prepare_elsewhere;
    }
    const std::string backend = job.backend;
    Preparation result;
    if (!info->installed) {
        // Deleted while it waited. Nothing is known of a model that is not there.
        prepared_.erase(model_id);
        catalog_->set_preparation(model_id, result);
    } else {
        Preparation running;
        running.state = Preparation::State::Running;
        catalog_->set_preparation(model_id, running);
        log::info("preparing model ", model_id);
        if (elsewhere) {
            // The other process needs the memory this one holds for the model, and more.
            unload_now(info->id);
            make_room(*info);
            platform::trim_process_memory();
            job.model = info->id;
            job.model_dirs = catalog_->model_roots();
            job.cancelled = [this] {
                std::lock_guard lock(mutex_);
                return stopping_;
            };
            PrepareOutcome outcome = elsewhere(job);
            if (!outcome.ended && !job.cancelled() && job.backend != "cpu") {
                // The engine stopped the program, or never came back. The processor is what
                // every family is written for first.
                log::warn("preparing model ", model_id, " on ", job.backend, " did not end (", outcome.problem,
                          "); trying it on the processor");
                job.backend = "cpu";
                outcome = elsewhere(job);
            }
            if (job.cancelled()) {
                // The service is being taken down: nothing was found out, and nothing is said.
                Preparation waiting;
                waiting.state = Preparation::State::Pending;
                catalog_->set_preparation(model_id, waiting);
                return;
            }
            if (outcome.ended) {
                result = outcome.found;
                if (result.state != Preparation::State::Ready) {
                    result.state = Preparation::State::Failed;
                    if (result.error.empty()) result.error = "the model did not speak";
                }
            } else {
                result.state = Preparation::State::Failed;
                result.error = "the engine did not get through a sentence with this model: " + outcome.problem;
            }
        } else {
            result = probe_or_say_why(info);
        }
        result.asked_backend = backend;
        result.engine = engine_->version();
        result.program = UTTS_VERSION_STRING;
        result.revision = info->revision;
        result.at = utc_now();
        platform::trim_process_memory();
        if (result.state == Preparation::State::Ready) {
            log::info("model ", model_id, " is prepared: ", result.backend, ", ", result.sample_rate, " Hz, ",
                      static_cast<long long>(result.load_ms), " ms to load, ", static_cast<long long>(result.synth_ms), " ms for ",
                      static_cast<long long>(result.audio_ms), " ms of speech", result.cut_short ? ", which is too little for the sentence" : "");
        } else {
            log::warn("model ", model_id, " could not be prepared: ", result.error);
        }
        prepared_[model_id] = result;
        catalog_->set_preparation(model_id, result);
    }
    if (!file.empty()) {
        try {
            save_preparations(file, prepared_);
        } catch (const Error & e) {
            log::warn("what preparing the models found is not kept: ", e.what());
        }
    }
}

Preparation TtsService::probe(const std::shared_ptr<const ModelInfo> & info) {
    // A loaded copy was opened with what was known before.
    unload_now(info->id);
    make_room(*info);

    std::filesystem::path root;
    for (const auto & candidate : catalog_->model_roots()) {
        std::error_code ec;
        if (std::filesystem::exists(candidate / platform::path_from_utf8(info->entry), ec)) {
            root = candidate;
            break;
        }
    }
    if (root.empty()) throw Error(ErrorCode::ModelNotInstalled, "model '" + info->id + "' is not installed");

    // The file the engine is given: the one the catalog names, which for the entries taken from
    // audio.cpp's specs is the first of the package. A few families open another of their files,
    // and nothing outside the engine says which.
    std::vector<std::string> entries{info->entry};
    if (info->derived_voices) {
        for (const ModelFile & file : info->files) {
            if (entries.size() >= 8) break;
            if (ends_with_gguf(file.path) && file.path != info->entry) entries.push_back(file.path);
        }
    }

    std::string configured;
    int device = 0;
    int threads = 1;
    {
        std::lock_guard lock(mutex_);
        configured = config_.backend.empty() ? "cpu" : config_.backend;
        device = config_.device;
        threads = config_.effective_threads();
    }
    const EngineTarget target = target_for(*info, configured, device);
    device = target.device;
    std::vector<std::string> backends{target.backend};
    if (target.backend != "cpu") backends.push_back("cpu");

    // The language it is asked to speak, and the voice of the catalog when the entry lists them.
    const VoiceInfo * listed = info->derived_voices ? nullptr : info->find_voice(info->default_voice);
    std::string language;
    std::string engine_language;
    if (listed) {
        language = listed->language;
        engine_language = listed->engine_language;
    } else if (!info->languages.empty()) {
        language = info->languages.front();
        for (const std::string & spoken : info->languages) {
            if (language_matches(spoken, "en")) {
                language = spoken;
                break;
            }
        }
        if (const auto code = info->language_codes.find(language); code != info->language_codes.end()) engine_language = code->second;
    }
    const std::string text = sentence_for(language);

    // A recording to clone, for the models that do: one in that language when there is one.
    const std::vector<ReferenceVoice> references = catalog_->reference_voices();
    const ReferenceVoice * recorded = nullptr;
    for (const ReferenceVoice & reference : references) {
        if (info->reference_text == "required" && reference.text.empty()) continue;
        const bool fits = !language.empty() && language_matches(reference.language, language);
        if (!recorded || (fits && !language_matches(recorded->language, language))) recorded = &reference;
    }

    Preparation result;
    std::string first_error;
    // Most of what is tried here is expected not to work: a model has voices of its own or it
    // clones one, and saying which is what this is for. The first refusal is the one about what
    // the specs point at, so it is the one to tell when nothing works.
    const auto failed = [&](const std::string & what) {
        log::debug("preparing ", info->id, ": ", what);
        if (first_error.empty()) first_error = what;
    };

    for (const std::string & entry : entries) {
        std::unique_ptr<IEngineModel> model;
        const auto load_started = Clock::now();
        try {
            EngineModelSpec spec;
            spec.path = root / platform::path_from_utf8(entry);
            spec.family = info->family;
            spec.load_options = info->load_options;
            model = engine_->load_model(spec);
        } catch (const Error & e) {
            if (e.code() == ErrorCode::OutOfMemory) throw;
            failed(e.what());
            continue;
        }
        const double load_ms = ms_between(load_started, Clock::now());

        for (const std::string & backend : backends) {
            // Whether the engine takes a language with this model is known once it has spoken.
            std::optional<bool> takes_language;
            bool measured = false;
            const auto say = [&](IEngineSession & session, const std::string & voice,
                                 const std::shared_ptr<const EngineAudio> & voice_audio, const std::string & words) {
                std::vector<bool> ways;
                if (engine_language.empty()) ways = {false};
                else if (takes_language) ways = {*takes_language};
                else ways = {true, false};
                for (const bool with_language : ways) {
                    EngineRequest request;
                    request.text = text;
                    request.voice = voice;
                    request.voice_audio = voice_audio;
                    request.options = info->request_options;
                    if (voice_audio && !words.empty() && !info->reference_text.empty()) request.options["reference_text"] = words;
                    if (with_language) request.language = engine_language;
                    try {
                        const auto started = Clock::now();
                        const EngineAudio audio = session.synthesize(request);
                        if (audio.sample_rate <= 0 || audio.channels <= 0 || audio.samples.empty()) {
                            throw Error(ErrorCode::EngineError, "the engine returned no audio");
                        }
                        if (!audible(audio)) throw Error(ErrorCode::EngineError, "the engine returned silence");
                        if (!engine_language.empty()) takes_language = with_language;
                        if (!measured) {
                            measured = true;
                            result.synth_ms = ms_between(started, Clock::now());
                            result.sample_rate = audio.sample_rate;
                            result.channels = audio.channels;
                            result.audio_ms = audio::frames_to_ms(audio.samples.size() / static_cast<size_t>(audio.channels), audio.sample_rate);
                            // Speech takes some 60 ms a letter, and more in the scripts of few
                            // characters. A sixth of that is a sentence that was not said whole.
                            size_t characters = 0;
                            for (const char byte : text) characters += (static_cast<unsigned char>(byte) & 0xC0) != 0x80 ? 1 : 0;
                            result.cut_short = result.audio_ms < kLeastSpeechMsPerCharacter * static_cast<double>(characters);
                        }
                        return true;
                    } catch (const Error & e) {
                        if (e.code() == ErrorCode::OutOfMemory) throw;
                        failed(e.what());
                    }
                }
                return false;
            };
            const auto open = [&](const std::string & task) -> std::unique_ptr<IEngineSession> {
                EngineSessionSpec spec;
                spec.task = task;
                spec.backend = backend;
                spec.device = device;
                spec.threads = threads;
                spec.session_options = info->session_options;
                try {
                    return model->create_session(spec);
                } catch (const Error & e) {
                    if (e.code() == ErrorCode::OutOfMemory) throw;
                    failed(e.what());
                    return nullptr;
                }
            };

            std::string mode;
            bool reference = false;
            std::string task = "tts";
            std::string ran_on;
            std::unique_ptr<IEngineSession> session = model->supports("tts") ? open("tts") : nullptr;
            if (session) {
                ran_on = session->backend();
                if (listed) {
                    if (say(*session, listed->engine_voice(), nullptr, {})) mode = "preset";
                } else {
                    if (!info->presets.empty() && say(*session, info->presets.front(), nullptr, {})) mode = "preset";
                    else if (say(*session, {}, nullptr, {})) mode = "default";
                }
            }
            if (!listed && recorded && (info->voice_cloning || model->takes_voice_audio())) {
                std::shared_ptr<const EngineAudio> voice_audio;
                try {
                    voice_audio = recording(recorded->audio);
                } catch (const Error & e) {
                    failed(e.what());
                }
                if (voice_audio && session && say(*session, {}, voice_audio, recorded->text)) {
                    reference = true;
                } else if (voice_audio && mode.empty() && model->supports("clon")) {
                    // Some families speak with a recorded voice only under the task of cloning.
                    session.reset();
                    session = open("clon");
                    if (session && say(*session, {}, voice_audio, recorded->text)) {
                        reference = true;
                        task = "clon";
                        ran_on = session->backend();
                    }
                }
            }
            if (mode.empty() && !reference) continue;

            result.state = Preparation::State::Ready;
            result.entry = entry == info->entry ? std::string() : entry;
            result.backend = ran_on;
            result.voice_mode = mode;
            result.reference = reference;
            result.task = task;
            result.takes_language = takes_language.value_or(true);
            result.load_ms = load_ms;

            // A family names the languages and the voices of all its packages, and this one may
            // have a part of them: it is asked for a sentence in each, for as long as that is
            // quick. What it refuses is not listed; what there was no time to try is.
            if (!listed && !mode.empty() && session && takes_language.value_or(false)) {
                const std::vector<std::string> voices = mode == "preset" ? info->presets : std::vector<std::string>{std::string()};
                const std::string spoken_voice = voices.front();
                const auto deadline = Clock::now() + std::chrono::seconds(15);
                const auto accepts = [&](const std::string & tag, const std::string & voice) {
                    const auto code = info->language_codes.find(tag);
                    if (code == info->language_codes.end()) return true;
                    EngineRequest request;
                    request.text = sentence_for(tag);
                    request.voice = voice;
                    request.options = info->request_options;
                    request.language = code->second;
                    try {
                        const EngineAudio audio = session->synthesize(request);
                        return !audio.samples.empty();
                    } catch (const Error & e) {
                        if (e.code() == ErrorCode::OutOfMemory) throw;
                        log::debug("preparing ", info->id, ": '", voice, "' in ", tag, ": ", e.what());
                        return false;
                    }
                };
                // Every language with the first voice, then the other voices.
                bool in_time = true;
                for (size_t pass = 0; pass < 2 && in_time; ++pass) {
                    for (const std::string & voice : voices) {
                        if ((pass == 0) != (voice == spoken_voice)) continue;
                        for (const std::string & tag : info->languages) {
                            if (pass == 0 && tag == language) continue;
                            if (Clock::now() >= deadline) {
                                in_time = false;
                                break;
                            }
                            if (!accepts(tag, voice)) result.refused.push_back(tag + "|" + voice);
                        }
                        if (!in_time) break;
                    }
                }
                if (!result.refused.empty()) {
                    log::info("model ", info->id, " refused ", result.refused.size(), " of the voices and languages its family lists");
                }
            }
            return result;
        }
    }
    if (first_error.empty() && !recorded && info->voice_cloning) {
        first_error = "the model speaks with the voice of a recording, and the voice store has none it can use";
    }
    result.error = first_error;
    return result;
}

void TtsService::run_segment(const std::shared_ptr<SynthesisJob> & job) {
    if (job->cancelled()) return;
    const size_t index = job->next_segment_;
    if (index >= job->segments_.size()) {
        job->fail(ErrorCode::Internal, "segment index out of range");
        return;
    }
    const text::Segment & segment = job->segments_[index];
    const SynthesisRequest & request = job->request_;
    if (index == 0) {
        std::lock_guard job_lock(job->mutex_);
        job->stats_.queue_ms = job->elapsed_ms();
    }

    try {
        double load_ms = 0;
        LoadedModel & model = ensure_loaded(job->model_, load_ms);
        if (job->cancelled()) return;

        const bool native_speed = model.session->supports_native_speed();
        EngineRequest engine_request;
        engine_request.text = segment.text;
        engine_request.voice = job->voice_.engine_voice();
        engine_request.language = job->engine_language_;
        engine_request.speed = native_speed ? request.speed : 1.0f;
        engine_request.seed = request.seed;
        engine_request.options = job->model_->request_options;
        if (!job->voice_.reference_audio.empty()) {
            engine_request.voice_audio = recording(job->voice_.reference_audio);
            if (!job->voice_.reference_text.empty() && !job->model_->reference_text.empty()) {
                engine_request.options["reference_text"] = job->voice_.reference_text;
            }
        }
        for (const auto & [key, value] : request.options) engine_request.options[key] = value;

        const auto started = Clock::now();
        EngineAudio audio_out = synthesize_resilient(*model.session, engine_request, *job);
        const auto finished = Clock::now();
        model.last_used = finished;
        if (index == 0) model.requests += 1;
        if (audio_out.sample_rate <= 0 || audio_out.channels <= 0) {
            throw Error(ErrorCode::EngineError, "the engine returned audio without a valid format");
        }
        // Cancelled mid-inference: audio.cpp has no abort, so the result is simply thrown away.
        if (job->cancelled()) {
            publish_loaded();
            return;
        }

        std::vector<float> mono = audio_out.channels == 1
                                      ? std::move(audio_out.samples)
                                      : audio::downmix_to_mono(audio_out.samples, audio_out.channels);
        const double raw_ms = audio::frames_to_ms(mono.size(), audio_out.sample_rate);
        if (config_.trim_segment_silence) {
            double pause_ms = kPauseAtEndMs;
            if (index + 1 < job->segments_.size()) {
                pause_ms = segment.ends_at == text::Break::Sentence ? kPauseAfterSentenceMs
                           : segment.ends_at == text::Break::Clause ? kPauseAfterClauseMs
                                                                    : kPauseAfterWordMs;
            }
            // A model that applies the speed itself has already shortened its own pauses; ours has
            // to follow. Time-stretching below does it for the others.
            if (native_speed) pause_ms /= request.speed;
            audio::trim_silence(mono, audio_out.sample_rate, kLeadKeepMs, pause_ms);
        }
        if (const double kept_ms = audio::frames_to_ms(mono.size(), audio_out.sample_rate);
            raw_ms > 0 && kept_ms > 0 && segment.cost > 0) {
            Measured now;
            now.rtf = ms_between(started, finished) / raw_ms;
            now.overhead_chars = (raw_ms - kept_ms) * static_cast<double>(segment.cost) / kept_ms;
            now.native_speed = native_speed;
            std::lock_guard lock(mutex_);
            const auto [it, first] = measured_.try_emplace(job->model_->id, now);
            if (!first) {
                it->second.rtf += kMeasureSmoothing * (now.rtf - it->second.rtf);
                it->second.overhead_chars += kMeasureSmoothing * (now.overhead_chars - it->second.overhead_chars);
                it->second.native_speed = native_speed;
            }
        }
        if (!native_speed && std::fabs(request.speed - 1.0f) > 0.01f) {
            mono = audio::time_stretch(mono, audio_out.sample_rate, request.speed);
        }
        std::vector<int16_t> pcm;
        audio::float_to_s16(mono, pcm, request.volume);

        {
            std::lock_guard job_lock(job->mutex_);
            if (job->started_ && job->sample_rate_ != audio_out.sample_rate) {
                throw Error(ErrorCode::EngineError, "the engine changed sample rate between segments");
            }
        }

        SegmentInfo info;
        info.index = static_cast<uint32_t>(index);
        info.count = static_cast<uint32_t>(job->segments_.size());
        info.text_offset = segment.offset;
        info.text_length = segment.length;
        info.text = segment.text;
        job->next_segment_ = index + 1;
        // Before the segment: a client that has seen its request end finds it counted.
        publish_loaded();
        job->commit_segment(info, std::move(pcm), audio_out.sample_rate, ms_between(started, finished), load_ms,
                            model.backend);
    } catch (const Error & e) {
        log::error("job ", job->id_, " failed: ", e.what());
        job->fail(e.code(), e.what());
    } catch (const std::bad_alloc &) {
        log::error("job ", job->id_, " failed: out of memory");
        job->fail(ErrorCode::OutOfMemory, "out of memory during synthesis");
    } catch (const std::exception & e) {
        log::error("job ", job->id_, " failed: ", e.what());
        job->fail(ErrorCode::EngineError, e.what());
    }
}

void TtsService::worker_loop() {
    {
        // What the engine can run on, asked before there is anything to read: whoever opens the
        // settings in the middle of a text would otherwise wait for the segment that is being
        // made. The backends were set up when the engine was, so this is a list being read.
        std::vector<EngineDevice> found;
        try {
            found = engine_->devices();
        } catch (const std::exception & e) {
            log::warn("the devices of the engine could not be listed: ", e.what());
        }
        std::lock_guard known(mutex_);
        devices_ = std::move(found);
        devices_known_ = true;
    }
    std::unique_lock lock(mutex_);
    for (;;) {
        // Model management requests run between segments, never during one.
        while (!control_.empty()) {
            const std::shared_ptr<ControlTask> task = std::move(control_.front());
            control_.pop_front();
            lock.unlock();
            try {
                task->run();
                task->done.set_value();
            } catch (...) {
                task->done.set_exception(std::current_exception());
            }
            lock.lock();
        }
        if (stopping_) break;

        reap_locked();
        std::shared_ptr<SynthesisJob> job = pick_job_locked();
        if (!job) {
            // Nothing is being read: time to prepare a model that waits for it. A text that is
            // paused half way counts as being read.
            const bool reading = std::any_of(jobs_.begin(), jobs_.end(), [](const std::shared_ptr<SynthesisJob> & waiting) {
                return waiting->run_state() != SynthesisJob::RunState::Done;
            });
            if (check_waiting_ && !reading) {
                check_waiting_ = false;
                lock.unlock();
                check_now();
                lock.lock();
                continue;
            }
            if (!prepare_queue_.empty() && !reading) {
                const std::string id = std::move(prepare_queue_.front());
                prepare_queue_.pop_front();
                lock.unlock();
                prepare_now(id);
                lock.lock();
                continue;
            }
            if (maintenance(lock)) continue;
            // Sleeps until a submit, cancel, unpark or control request notifies, or until the next
            // idle-unload or abandonment deadline. Every notifier takes the mutex first, so no
            // notification can slip between the checks above and this wait.
            if (const auto deadline = next_deadline_locked()) {
                wake_.wait_until(lock, *deadline);
            } else {
                wake_.wait(lock);
            }
            continue;
        }
        job->served_seq_ = ++serve_seq_;
        lock.unlock();
        run_segment(job);
        lock.lock();
        job->waiting_since_ = Clock::now();
    }

    // Shutting down: nothing else will run.
    std::deque<std::shared_ptr<ControlTask>> orphaned;
    orphaned.swap(control_);
    lock.unlock();
    for (const auto & task : orphaned) {
        task->done.set_exception(std::make_exception_ptr(Error(ErrorCode::Internal, "the service is shutting down")));
    }
    // Engine handles are released on the thread that used them.
    for (auto & [id, model] : loaded_) {
        model.session.reset();
        model.model.reset();
    }
    loaded_.clear();
}

}  // namespace utts
