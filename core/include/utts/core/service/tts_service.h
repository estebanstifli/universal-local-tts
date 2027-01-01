#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "utts/core/config.h"
#include "utts/core/error.h"
#include "utts/core/inference/engine.h"
#include "utts/core/models/catalog.h"
#include "utts/core/models/downloader.h"
#include "utts/core/platform/http.h"
#include "utts/core/platform/platform.h"
#include "utts/core/text/text.h"
#include "utts/core/types.h"

namespace utts {

class TtsService;

// One synthesis request in flight. The service produces items; a single consumer pulls them with
// next(). The stream is: Start, then (Segment, Audio) pairs, then exactly one End or Error.
class SynthesisJob {
public:
    enum class Kind { Start, Segment, Audio, End, Error };

    struct Item {
        Kind kind = Kind::End;
        AudioFormat format;        // Start
        SegmentInfo segment;       // Segment
        std::vector<int16_t> pcm;  // Audio: mono signed 16-bit
        SynthesisStats stats;      // End
        ErrorCode code = ErrorCode::Ok;  // Error
        std::string message;             // Error
    };

    using Clock = std::chrono::steady_clock;

    uint64_t id() const noexcept { return id_; }
    const SynthesisRequest & request() const noexcept { return request_; }
    const std::string & model_id() const noexcept { return model_->id; }
    const VoiceInfo & voice() const noexcept { return voice_; }
    // The text that was segmented; SegmentInfo offsets index into it.
    const std::string & text() const noexcept { return text_; }

    // Blocks until an item is available and moves it into `out`. Returns false on timeout, or when
    // the stream already delivered its End or Error item.
    bool next(Item & out, std::chrono::milliseconds timeout = std::chrono::milliseconds::max());

    // Stops the job. The consumer receives End with stats.cancelled set; audio not yet consumed is
    // dropped. Safe from any thread, idempotent.
    void cancel();

    bool cancelled() const noexcept { return cancelled_.load(std::memory_order_acquire); }

private:
    friend class TtsService;
    enum class RunState { Runnable, Parked, Done };
    enum class Outcome { Pending, Completed, Cancelled, Failed };

    SynthesisJob() = default;

    RunState run_state() const;
    Outcome outcome() const;
    // Publishes one synthesized segment, and End when it was the last one.
    void commit_segment(const SegmentInfo & info, std::vector<int16_t> pcm, int sample_rate, double synth_ms,
                        double load_ms, const std::string & backend);
    void complete_empty(int sample_rate);
    void fail(ErrorCode code, const std::string & message);
    std::optional<Clock::time_point> parked_since() const;
    double elapsed_ms() const;

    uint64_t id_ = 0;
    SynthesisRequest request_;
    std::shared_ptr<const ModelInfo> model_;
    VoiceInfo voice_;
    std::string engine_language_;
    std::string text_;
    std::vector<text::Segment> segments_;
    Clock::time_point submitted_at_;
    double high_water_ms_ = 0;
    double low_water_ms_ = 0;
    std::function<void()> notify_service_;

    // Guarded by the service mutex.
    uint64_t served_seq_ = 0;
    Clock::time_point waiting_since_;
    // Touched only by the inference thread.
    size_t next_segment_ = 0;

    mutable std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<Item> queue_;
    SynthesisStats stats_;
    uint64_t buffered_frames_ = 0;
    int sample_rate_ = 0;
    bool started_ = false;
    bool terminal_pushed_ = false;
    bool terminal_delivered_ = false;
    bool parked_ = false;
    Outcome outcome_ = Outcome::Pending;
    Clock::time_point last_read_;
    std::atomic<bool> cancelled_{false};
};

struct LoadedModelStatus {
    std::string id;
    std::string family;
    std::string backend;
    int threads = 0;
    double load_ms = 0;
    double idle_seconds = 0;
    uint64_t requests = 0;
    uint64_t resident_delta_bytes = 0;  // process resident memory growth measured across the load
};

struct ServiceMetrics {
    double uptime_seconds = 0;
    uint64_t requests_total = 0;
    uint64_t requests_completed = 0;
    uint64_t requests_cancelled = 0;
    uint64_t requests_failed = 0;
    uint64_t segments_total = 0;
    double audio_ms_total = 0;
    double synth_ms_total = 0;
    uint64_t model_loads = 0;
    uint64_t model_unloads = 0;
    double last_load_ms = 0;
    double last_first_audio_ms = 0;
    double last_rtf = 0;
    uint32_t active_jobs = 0;
    platform::ProcessMemory process_memory;
    platform::MemoryInfo system_memory;
};

// The single owner of models. All engine calls happen on one inference thread, which also runs
// model load and unload requests, so engine handles are never used concurrently.
class TtsService {
public:
    // `fetcher` is what model downloads go through; the system's when none is given.
    TtsService(std::unique_ptr<IEngine> engine, std::shared_ptr<Catalog> catalog, ServiceConfig config,
               std::unique_ptr<platform::HttpFetcher> fetcher = nullptr);
    ~TtsService();
    TtsService(const TtsService &) = delete;
    TtsService & operator=(const TtsService &) = delete;

    // Validates the request, resolves model and voice, segments the text and queues the job.
    // Throws Error (InvalidArgument, NotFound, ModelNotInstalled) without queuing anything.
    std::shared_ptr<SynthesisJob> submit(SynthesisRequest request);

    bool cancel(uint64_t job_id);
    // Cancels every job, or only those submitted with the given client label.
    size_t cancel_all(const std::string & client = {});

    // Blocking model management, executed between segments on the inference thread.
    void load_model(const std::string & model_id);
    bool unload_model(const std::string & model_id);
    size_t unload_all();

    // Installing models: see ModelDownloader.
    ModelDownloader & downloads() noexcept { return *downloader_; }
    // Deletes the files of a model, unloading it first. Jobs that use it are refused with
    // Error(Busy): cancel them first. Returns the bytes freed.
    uint64_t remove_model(const std::string & model);

    // Preparing a model (see Preparation): it is loaded, says a sentence with each kind of voice
    // it may have, and what worked is written down and kept. This queues it and returns; it is
    // done on the inference thread when nothing is being read, and ModelInfo::preparation says
    // how it stands. A download that ends does this by itself. Throws Error(NotFound) and
    // Error(ModelNotInstalled).
    void prepare_model(const std::string & model);
    // The same, done now and in this process, and neither kept nor shown in the catalog: what
    // the process that ServiceConfig::prepare_elsewhere starts is for. The engine may stop the
    // program in here.
    Preparation prepare_here(const std::string & model);
    // Reads the voice store again, after recordings were added to it or taken away. Returns how
    // many there are.
    size_t refresh_voices();

    // Checking the computer (see check.h): a model, the default one when none is named, is
    // measured on the processor and on every card the engine has. This queues it and returns
    // how it stands; it is done on the inference thread when nothing is being read, and gives
    // way to a text that is asked for meanwhile. Throws Error(NotFound), Error(ModelNotInstalled)
    // and, while a check runs or a text is being read, Error(Busy).
    CheckReport start_check(const std::string & model = {}, const std::string & voice = {});
    // How the check stands, or what the last one found.
    CheckReport check_report() const;
    // Stops the check that runs. False when none does.
    bool cancel_check();
    // Measures a model with the settings as they are, now and in this process: what the process
    // that ServiceConfig::measure_elsewhere starts is for. The engine may stop the program in
    // here.
    CheckResult measure_here(const std::string & model, const std::string & voice = {});

    std::vector<LoadedModelStatus> loaded_models() const;
    ServiceMetrics metrics();

    Catalog & catalog() noexcept { return *catalog_; }
    // A copy: some of it changes while the service runs.
    ServiceConfig config() const;
    // Changes settings while the service runs and writes them into the configuration file, when
    // there is one. Nothing changes when any of them is refused. A new backend, device or number
    // of threads unloads the loaded models; they load again, with it, when they are next used.
    //
    // A new models folder moves the models into it, which takes as long as copying them when it
    // is on another drive; `relocation` is told what moved. That change is refused with
    // Error(Busy) while anything is being read or downloaded.
    ServiceConfig change_settings(const SettingsChange & change, Relocation * relocation = nullptr);
    IEngine & engine() noexcept { return *engine_; }
    // What the engine can run on besides the processor (IEngine::devices). Asked of the engine
    // once, between two segments when something is being read, and kept.
    std::vector<EngineDevice> engine_devices();

private:
    using Clock = std::chrono::steady_clock;

    struct LoadedModel {
        std::shared_ptr<const ModelInfo> info;
        std::unique_ptr<IEngineModel> model;
        std::unique_ptr<IEngineSession> session;
        std::string backend;
        int threads = 0;
        double load_ms = 0;
        Clock::time_point last_used;
        uint64_t requests = 0;
        uint64_t resident_delta_bytes = 0;
    };
    struct ControlTask;
    struct Link;

    void worker_loop();
    std::shared_ptr<SynthesisJob> pick_job_locked();
    // Returns true when it released the lock, so the caller must re-evaluate its state.
    bool maintenance(std::unique_lock<std::mutex> & lock);
    void reap_locked();
    std::optional<Clock::time_point> next_deadline_locked() const;
    bool model_has_jobs_locked(const std::string & model_id) const;
    void run_segment(const std::shared_ptr<SynthesisJob> & job);
    LoadedModel & ensure_loaded(const std::shared_ptr<const ModelInfo> & info, double & load_ms);
    // What a session of this model is opened on with these settings: choose_target(), and the
    // processor for a model whose catalog entry does not list the backend that came out of it.
    EngineTarget target_for(const ModelInfo & info, const std::string & backend, int device);
    // Unloads what has to go for a model of this size to fit. Throws Error(OutOfMemory).
    void make_room(const ModelInfo & info);
    size_t models_in_memory() const;
    void queue_preparation(const std::string & model_id);
    void prepare_now(const std::string & model_id);
    Preparation probe(const std::shared_ptr<const ModelInfo> & info);
    Preparation probe_or_say_why(const std::shared_ptr<const ModelInfo> & info);
    void check_now();
    double checked_rtf_locked(const std::string & model_id) const;
    CheckResult measure_now(const std::shared_ptr<const ModelInfo> & info, const VoiceInfo & voice);
    // The audio of a recording of the voice store, read once and kept.
    std::shared_ptr<const EngineAudio> recording(const std::filesystem::path & path);
    bool unload_now(const std::string & model_id);
    bool evict_least_recent(const std::string & keep);
    void publish_loaded();
    void run_on_worker(std::function<void()> task);
    Relocation move_models(const std::filesystem::path & folder);
    void wake();

    std::unique_ptr<IEngine> engine_;
    std::shared_ptr<Catalog> catalog_;
    ServiceConfig config_;
    std::unique_ptr<ModelDownloader> downloader_;
    Clock::time_point started_at_;
    std::shared_ptr<Link> link_;

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::shared_ptr<ControlTask>> control_;
    std::deque<std::string> prepare_queue_;  // models waiting to be prepared
    std::vector<std::shared_ptr<SynthesisJob>> jobs_;
    bool stopping_ = false;
    uint64_t next_job_id_ = 1;
    uint64_t serve_seq_ = 0;
    ServiceMetrics metrics_;
    // What a model has shown on this machine. Requests are planned with it.
    struct Measured {
        double rtf = 0;             // synthesis time / duration of the audio the model produced
        double overhead_chars = 0;  // audio thrown away per call, as the text that much audio speaks
        bool native_speed = false;
    };
    std::map<std::string, Measured> measured_;
    bool devices_known_ = false;
    std::vector<EngineDevice> devices_;
    // The check of the computer: how it stands, and what the one that waits or runs is to try.
    CheckReport check_;
    std::vector<CheckTarget> check_targets_;
    bool check_waiting_ = false;
    bool check_cancel_ = false;  // somebody asked for it to stop
    bool check_yields_ = false;  // a text was asked for meanwhile
    // Snapshot of `loaded_` for readers on other threads.
    std::vector<LoadedModelStatus> loaded_status_;
    std::vector<Clock::time_point> loaded_last_used_;

    // Owned by the inference thread.
    std::map<std::string, LoadedModel> loaded_;
    // What preparing each model found, as it is kept in the state folder.
    std::map<std::string, Preparation> prepared_;
    struct Recording {
        std::filesystem::file_time_type written;
        std::shared_ptr<const EngineAudio> audio;
    };
    std::map<std::filesystem::path, Recording> recordings_;

    platform::Thread worker_;
};

}  // namespace utts
