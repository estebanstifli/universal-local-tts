#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "utts/core/error.h"
#include "utts/core/models/catalog.h"
#include "utts/core/platform/http.h"

namespace utts {

struct DownloadStatus {
    enum class State { Queued, Downloading, Verifying, Done, Failed, Cancelled };

    std::string model;
    State state = State::Queued;
    uint64_t bytes_done = 0;  // over all the files of the model
    uint64_t bytes_total = 0;
    double bytes_per_second = 0;  // over the last seconds, while downloading
    ErrorCode code = ErrorCode::Ok;
    std::string error;  // why it failed

    bool active() const { return state == State::Queued || state == State::Downloading || state == State::Verifying; }
};

const char * to_string(DownloadStatus::State state) noexcept;

// Installs and removes the models of the catalog. One download runs at a time, on a thread of
// its own; the others wait their turn.
//
// A file is written next to its final place as "<name>.part", checked against the size and the
// SHA-256 of the catalog, and only then renamed: a model is never half installed. What an
// interrupted download leaves is picked up by the next one.
//
// The address of every file comes from the catalog that ships with the program. Nothing a
// client sends takes part in it, only the id of a model.
class ModelDownloader {
public:
    struct Options {
        // Where the repositories of the catalog are, as "<base>/<repo>/resolve/<revision>/<file>".
        // https, or http for an address of this machine.
        std::string base_url = "https://huggingface.co";
        // What has to stay free on the disk once the model is there.
        uint64_t reserve_bytes = 256ull * 1024 * 1024;
        // A transfer that breaks is taken up again this many times, waiting a little longer
        // each time, before the download is given up.
        int retries = 4;
        int retry_wait_ms = 1500;
    };

    ModelDownloader(std::shared_ptr<Catalog> catalog, std::unique_ptr<platform::HttpFetcher> fetcher, Options options);
    ~ModelDownloader();
    ModelDownloader(const ModelDownloader &) = delete;
    ModelDownloader & operator=(const ModelDownloader &) = delete;

    // Queues a model of the catalog, by id or alias, and answers with where that stands. Asking
    // again for a model that is waiting or downloading changes nothing; for one that is
    // installed the answer is Done. Throws Error(NotFound), and Error(InvalidArgument) when the
    // catalog has nowhere to download it from or the service has no models folder.
    DownloadStatus start(const std::string & model);
    // Stops the download of a model, or every download when `model` is empty. What was
    // received stays, for the next attempt. Returns how many were stopped.
    size_t cancel(const std::string & model);
    // Every download since the service started, the latest state of each model.
    std::vector<DownloadStatus> list() const;

    // Deletes the files of a model, installed or half downloaded, from the folder downloads go
    // to, and returns the bytes that freed. Throws Error(NotFound), Error(Busy) while the model
    // is being downloaded, and Error(Unsupported) for a model that is installed somewhere else:
    // that folder is somebody else's to tidy.
    uint64_t remove(const std::string & model);

    // The folder downloads are installed into. Throws Error(InvalidArgument) when there is none.
    std::filesystem::path install_root() const;

private:
    struct Job {
        DownloadStatus status;
        std::atomic<bool> cancel{false};
    };

    void worker_loop();
    void run(const std::shared_ptr<Job> & job);
    void fetch_file(const std::shared_ptr<Job> & job, const ModelInfo & model, const ModelFile & file, const std::filesystem::path & root,
                    uint64_t done_before);
    std::string url_of(const ModelInfo & model, const ModelFile & file) const;
    void set_progress(const std::shared_ptr<Job> & job, uint64_t bytes_done);
    bool interrupted(const std::shared_ptr<Job> & job) const { return job->cancel.load() || stopping_.load(); }

    std::shared_ptr<Catalog> catalog_;
    std::unique_ptr<platform::HttpFetcher> fetcher_;
    Options options_;

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::shared_ptr<Job>> queue_;
    std::vector<std::shared_ptr<Job>> jobs_;  // one per model, the latest
    std::atomic<bool> stopping_{false};
    std::thread worker_;
};

}  // namespace utts
