#include "utts/core/service/tts_service.h"

#include <algorithm>
#include <cmath>
#include <future>
#include <new>
#include <tuple>

#include "utts/core/audio/pcm.h"
#include "utts/core/log.h"
#include "utts/core/text/text.h"

namespace utts {

namespace {

constexpr size_t kMaxActiveJobs = 256;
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
    if (!config_.default_model.empty()) {
        try {
            catalog_->set_default_model(config_.default_model);
        } catch (const Error & e) {
            log::warn("configured default model ignored: ", e.what());
        }
    }
    worker_ = std::thread([this] { worker_loop(); });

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
        }
    }

    std::shared_ptr<SynthesisJob> job(new SynthesisJob());
    job->request_ = std::move(request);
    job->model_ = resolved.model;
    job->voice_ = resolved.voice;
    job->engine_language_ = std::move(engine_language);
    job->text_ = std::move(speakable);
    job->segments_ = text::segment_text(job->text_, options);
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
    if (std::this_thread::get_id() == worker_.get_id()) {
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
        } else if (limit > 0) {
            while (loaded_.size() > limit && evict_least_recent({})) {}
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
    return downloader_->remove(id);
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
        if (id == keep) continue;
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

    if (config_.max_loaded_models > 0) {
        while (loaded_.size() >= static_cast<size_t>(config_.max_loaded_models)) {
            if (!evict_least_recent(info->id)) break;
        }
    }
    if (config_.min_free_memory_mb > 0) {
        // Measured resident size when the catalog has one, otherwise a guess from the file sizes.
        const uint64_t estimate =
            info->ram_mb > 0 ? info->ram_mb * 1024ull * 1024ull : info->download_bytes + info->download_bytes / 4;
        const uint64_t headroom = static_cast<uint64_t>(config_.min_free_memory_mb) * 1024ull * 1024ull;
        platform::MemoryInfo memory = platform::system_memory();
        while (memory.total_bytes > 0 && memory.available_bytes < estimate + headroom) {
            if (!evict_least_recent(info->id)) break;
            memory = platform::system_memory();
        }
        if (memory.total_bytes > 0 && memory.available_bytes < estimate + headroom) {
            throw Error(ErrorCode::OutOfMemory,
                        "not enough free memory to load '" + info->id + "': about " +
                            std::to_string((estimate + headroom) >> 20) + " MiB needed, " +
                            std::to_string(memory.available_bytes >> 20) + " MiB available");
        }
    }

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
        session_spec.backend = config_.backend.empty() ? "cpu" : config_.backend;
        if (session_spec.backend != "cpu" && session_spec.backend != "best" && !info->backends.empty() &&
            std::find(info->backends.begin(), info->backends.end(), session_spec.backend) == info->backends.end()) {
            log::warn("model ", info->id, " does not list backend ", session_spec.backend, "; using cpu");
            session_spec.backend = "cpu";
        }
        session_spec.device = config_.device;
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
        job->commit_segment(info, std::move(pcm), audio_out.sample_rate, ms_between(started, finished), load_ms,
                            model.backend);
        publish_loaded();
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
