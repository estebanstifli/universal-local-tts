#include "utts/core/models/downloader.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <set>

#include "utts/core/log.h"
#include "utts/core/models/sha256.h"
#include "utts/core/platform/platform.h"

namespace utts {

namespace {

using Clock = std::chrono::steady_clock;

constexpr uint64_t kMeaningfulProgress = 1024 * 1024;

std::string megabytes(uint64_t bytes) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.1f MB", static_cast<double>(bytes) / 1e6);
    return text;
}

// A path of the catalog has to stay inside the models folder.
bool stays_inside(const std::string & relative) {
    if (relative.empty() || relative.find('\\') != std::string::npos || relative.find(':') != std::string::npos) return false;
    const std::filesystem::path path = platform::path_from_utf8(relative);
    if (path.is_absolute() || path.has_root_name() || path.has_root_directory()) return false;
    return std::none_of(path.begin(), path.end(), [](const std::filesystem::path & part) { return part == ".." || part == "."; });
}

std::string encode_path(const std::string & path) {
    static const char digits[] = "0123456789ABCDEF";
    std::string encoded;
    for (const unsigned char c : path) {
        const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ||
                           c == '_' || c == '~' || c == '/';
        if (plain) {
            encoded.push_back(static_cast<char>(c));
        } else {
            encoded.push_back('%');
            encoded.push_back(digits[c >> 4]);
            encoded.push_back(digits[c & 0xf]);
        }
    }
    return encoded;
}

// https anywhere; http only for this machine, which is what a local mirror and the tests use.
bool acceptable_base(const std::string & base) {
    if (base.rfind("https://", 0) == 0) return base.size() > 8;
    for (const char * local : {"http://127.0.0.1", "http://localhost", "http://[::1]"}) {
        const size_t length = std::char_traits<char>::length(local);
        if (base.compare(0, length, local) == 0 && (base.size() == length || base[length] == ':' || base[length] == '/')) return true;
    }
    return false;
}

std::filesystem::path part_of(std::filesystem::path path) {
    path += ".part";
    return path;
}

std::string hash_of(const std::filesystem::path & path, const std::function<bool()> & interrupted) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw Error(ErrorCode::IoError, "cannot read " + platform::utf8_from_path(path));
    Sha256 hash;
    std::vector<char> buffer(1024 * 1024);
    while (file) {
        file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        if (file.gcount() > 0) hash.update(buffer.data(), static_cast<size_t>(file.gcount()));
        if (interrupted()) throw Error(ErrorCode::Cancelled, "the download was cancelled");
    }
    return hash.hex();
}

uint64_t size_or_zero(const std::filesystem::path & path) {
    std::error_code ec;
    const uint64_t size = std::filesystem::file_size(path, ec);
    return ec ? 0 : size;
}

// The name a file has in its new folder until all of it is there.
std::filesystem::path moving_of(std::filesystem::path path) {
    path += ".moving";
    return path;
}

bool same_place(const std::filesystem::path & a, const std::filesystem::path & b) {
    std::error_code ec;
    if (std::filesystem::equivalent(a, b, ec) && !ec) return true;
    // One of them is not there yet: by name.
    return a.lexically_normal() == b.lexically_normal();
}

void copy_whole(const std::filesystem::path & from, const std::filesystem::path & to, const std::function<bool()> & interrupted) {
    std::ifstream in(from, std::ios::binary);
    if (!in) throw Error(ErrorCode::IoError, "cannot read " + platform::utf8_from_path(from));
    std::ofstream out(to, std::ios::binary | std::ios::trunc);
    if (!out) throw Error(ErrorCode::IoError, "cannot write " + platform::utf8_from_path(to));
    std::vector<char> buffer(4 * 1024 * 1024);
    while (in) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        if (in.gcount() > 0) out.write(buffer.data(), in.gcount());
        if (!out) throw Error(ErrorCode::IoError, "cannot write " + platform::utf8_from_path(to) + " (is the disk full?)");
        if (interrupted && interrupted()) throw Error(ErrorCode::Cancelled, "the move was interrupted");
    }
    if (!in.eof()) throw Error(ErrorCode::IoError, "cannot read all of " + platform::utf8_from_path(from));
    out.close();
    std::error_code ec;
    const uint64_t original = std::filesystem::file_size(from, ec);
    if (!out || ec || size_or_zero(to) != original) {
        throw Error(ErrorCode::IoError, "the copy of " + platform::utf8_from_path(from) + " did not come out whole");
    }
}

// Moves the files of one model, every one of them or none: what was done is undone when a file
// cannot be moved. Returns the bytes that changed place.
uint64_t move_together(const std::vector<std::pair<std::filesystem::path, std::filesystem::path>> & files, uint64_t reserve,
                       bool by_copying, const std::function<bool()> & interrupted) {
    enum class Step { Renamed, Copying, InPlace };
    std::vector<Step> steps;
    std::error_code ec;
    uint64_t bytes = 0;
    try {
        for (const auto & [from, to] : files) {
            std::filesystem::create_directories(to.parent_path(), ec);
            if (ec) throw Error(ErrorCode::IoError, "cannot create " + platform::utf8_from_path(to.parent_path()) + ": " + ec.message());
            const uint64_t size = size_or_zero(from);
            if (!by_copying && platform::rename_on_same_drive(from, to)) {
                steps.push_back(Step::Renamed);
                bytes += size;
                continue;
            }
            // Another drive. The copy gets its name only when all of it is there, and the
            // original goes only when every file of the model has its name.
            const std::filesystem::space_info space = std::filesystem::space(to.parent_path(), ec);
            if (!ec && space.available < size + reserve) {
                throw Error(ErrorCode::IoError, "not enough free space in " + platform::utf8_from_path(to.parent_path()) + ": " +
                                                    megabytes(size) + " more is needed and " + megabytes(reserve) +
                                                    " has to stay free, but only " + megabytes(space.available) + " is free");
            }
            steps.push_back(Step::Copying);
            copy_whole(from, moving_of(to), interrupted);
            bytes += size;
        }
        for (size_t i = 0; i < files.size(); ++i) {
            if (steps[i] != Step::Copying) continue;
            std::filesystem::rename(moving_of(files[i].second), files[i].second, ec);
            if (ec) throw Error(ErrorCode::IoError, "cannot put " + platform::utf8_from_path(files[i].second) + " in place: " + ec.message());
            steps[i] = Step::InPlace;
        }
    } catch (...) {
        for (size_t i = steps.size(); i-- > 0;) {
            const auto & [from, to] = files[i];
            ec.clear();
            switch (steps[i]) {
                case Step::Renamed: platform::rename_on_same_drive(to, from); break;
                case Step::Copying: std::filesystem::remove(moving_of(to), ec); break;
                case Step::InPlace: std::filesystem::remove(to, ec); break;
            }
        }
        throw;
    }
    for (size_t i = 0; i < files.size(); ++i) {
        if (steps[i] != Step::InPlace) continue;
        ec.clear();
        if (!std::filesystem::remove(files[i].first, ec) || ec) {
            log::warn(platform::utf8_from_path(files[i].first), " was copied to its new folder but could not be deleted");
        }
    }
    return bytes;
}

}  // namespace

const char * to_string(DownloadStatus::State state) noexcept {
    switch (state) {
        case DownloadStatus::State::Queued: return "queued";
        case DownloadStatus::State::Downloading: return "downloading";
        case DownloadStatus::State::Verifying: return "verifying";
        case DownloadStatus::State::Done: return "done";
        case DownloadStatus::State::Failed: return "failed";
        case DownloadStatus::State::Cancelled: return "cancelled";
    }
    return "failed";
}

ModelDownloader::ModelDownloader(std::shared_ptr<Catalog> catalog, std::unique_ptr<platform::HttpFetcher> fetcher, Options options)
    : catalog_(std::move(catalog)), fetcher_(std::move(fetcher)), options_(std::move(options)) {
    while (!options_.base_url.empty() && options_.base_url.back() == '/') options_.base_url.pop_back();
    worker_ = std::thread([this] { worker_loop(); });
}

ModelDownloader::~ModelDownloader() {
    {
        std::lock_guard lock(mutex_);
        stopping_.store(true);
    }
    wake_.notify_all();
    if (worker_.joinable()) worker_.join();
}

std::filesystem::path ModelDownloader::install_root() const {
    const std::vector<std::filesystem::path> roots = catalog_->model_roots();
    if (roots.empty()) throw Error(ErrorCode::InvalidArgument, "the service has no models folder to install into");
    return roots.front();
}

std::string ModelDownloader::url_of(const ModelInfo & model, const ModelFile & file) const {
    return options_.base_url + "/" + encode_path(model.repo) + "/resolve/" + encode_path(model.revision) + "/" +
           encode_path(file.repo_path);
}

void ModelDownloader::on_installed(std::function<void(const std::string &)> callback) {
    std::lock_guard lock(mutex_);
    installed_ = std::move(callback);
}

DownloadStatus ModelDownloader::start(const std::string & name) {
    const std::shared_ptr<const ModelInfo> model = catalog_->named_model(name);
    if (model->built_in) throw Error(ErrorCode::Unsupported, "'" + model->id + "' is part of the system: there is nothing to download");
    if (model->repo.empty() || model->revision.empty() || model->files.empty()) {
        throw Error(ErrorCode::InvalidArgument, "the catalog does not say where to download '" + model->id + "' from");
    }
    if (!acceptable_base(options_.base_url)) {
        throw Error(ErrorCode::InvalidArgument,
                    "download_base_url has to be an https address (or http on this machine): " + options_.base_url);
    }
    install_root();
    uint64_t total = 0;
    for (const ModelFile & file : model->files) {
        if (!stays_inside(file.path)) {
            throw Error(ErrorCode::Internal, "the catalog names a file outside the models folder: " + file.path);
        }
        // Nothing is installed on the word of the server alone.
        if (file.sha256.empty()) {
            throw Error(ErrorCode::InvalidArgument,
                        "the catalog has no checksum for " + file.repo_path + " of '" + model->id + "', so it is not downloaded");
        }
        total += file.size;
    }
    // It may have been put there by other means since the service last looked.
    catalog_->refresh();
    const bool installed = catalog_->named_model(model->id)->installed;

    std::lock_guard lock(mutex_);
    if (relocating_) throw Error(ErrorCode::Busy, "the models are being moved to another folder; try again when that is done");
    const auto existing = std::find_if(jobs_.begin(), jobs_.end(), [&](const auto & job) { return job->status.model == model->id; });
    if (existing != jobs_.end() && (*existing)->status.active()) return (*existing)->status;

    const auto job = std::make_shared<Job>();
    job->status.model = model->id;
    job->status.bytes_total = total;
    if (installed) {
        job->status.state = DownloadStatus::State::Done;
        job->status.bytes_done = total;
    }
    if (existing != jobs_.end()) {
        *existing = job;
    } else {
        jobs_.push_back(job);
    }
    if (!installed) {
        queue_.push_back(job);
        wake_.notify_all();
    }
    return job->status;
}

size_t ModelDownloader::cancel(const std::string & name) {
    const std::string id = name.empty() ? std::string() : catalog_->named_model(name)->id;
    size_t cancelled = 0;
    std::lock_guard lock(mutex_);
    for (const auto & job : jobs_) {
        if (!job->status.active() || (!id.empty() && job->status.model != id)) continue;
        job->cancel.store(true);
        ++cancelled;
        // One that has not started is done with here; the worker ends the one that has.
        const auto queued = std::find(queue_.begin(), queue_.end(), job);
        if (queued != queue_.end() && job->status.state == DownloadStatus::State::Queued) {
            queue_.erase(queued);
            job->status.state = DownloadStatus::State::Cancelled;
        }
    }
    wake_.notify_all();
    return cancelled;
}

std::vector<DownloadStatus> ModelDownloader::list() const {
    std::lock_guard lock(mutex_);
    std::vector<DownloadStatus> all;
    all.reserve(jobs_.size());
    for (const auto & job : jobs_) all.push_back(job->status);
    return all;
}

uint64_t ModelDownloader::remove(const std::string & name) {
    const std::shared_ptr<const ModelInfo> model = catalog_->named_model(name);
    if (model->built_in) throw Error(ErrorCode::Unsupported, "'" + model->id + "' is part of the system: it is not removed from here");
    const std::filesystem::path root = install_root();
    {
        std::lock_guard lock(mutex_);
        if (relocating_) throw Error(ErrorCode::Busy, "the models are being moved to another folder; try again when that is done");
        for (const auto & job : jobs_) {
            if (job->status.model == model->id && job->status.active()) {
                throw Error(ErrorCode::Busy, "'" + model->id + "' is being downloaded; cancel that first");
            }
        }
    }
    catalog_->refresh();
    const std::shared_ptr<const ModelInfo> current = catalog_->named_model(model->id);
    std::error_code ec;
    if (current->installed) {
        // The file the engine opens may be another of the model's, found when it was prepared:
        // what says where the model is installed is the folder that file is under.
        const std::string & opened = current->preparation.state == Preparation::State::Ready && !current->preparation.entry.empty()
                                         ? current->preparation.entry
                                         : current->entry;
        const std::filesystem::path expected = root / platform::path_from_utf8(opened);
        if (!std::filesystem::equivalent(current->entry_path, expected, ec) || ec) {
            throw Error(ErrorCode::Unsupported, "'" + model->id + "' is installed in " + platform::utf8_from_path(current->entry_path) +
                                                    ", outside the folder this service installs into; delete it there");
        }
    }

    // A model the catalog lists no files for is the one file the engine is given.
    std::vector<std::string> relative;
    for (const ModelFile & file : model->files) relative.push_back(file.path);
    if (relative.empty()) relative.push_back(model->entry);

    // Some packages of a family share files, a tokenizer for one: what another installed model
    // needs stays.
    std::set<std::string> shared;
    for (const auto & other : catalog_->models()) {
        if (other->id == model->id || !other->installed) continue;
        for (const ModelFile & file : other->files) shared.insert(file.path);
    }

    uint64_t freed = 0;
    for (const std::string & name_in_root : relative) {
        if (!stays_inside(name_in_root) || shared.count(name_in_root) > 0) continue;
        const std::filesystem::path path = root / platform::path_from_utf8(name_in_root);
        // The file, what a download had of it, and what a move to this folder left half done.
        for (const std::filesystem::path & target : {path, part_of(path), moving_of(path)}) {
            ec.clear();
            const uint64_t size = std::filesystem::file_size(target, ec);
            if (ec) continue;  // not there
            if (!std::filesystem::remove(target, ec) || ec) {
                throw Error(ErrorCode::IoError, "cannot delete " + platform::utf8_from_path(target) + ": " + ec.message());
            }
            freed += size;
        }
        // The folders the model came with, when nothing else is left in them.
        for (std::filesystem::path folder = path.parent_path(); folder != root && !folder.empty(); folder = folder.parent_path()) {
            ec.clear();
            if (!std::filesystem::remove(folder, ec) || ec) break;  // not empty, or not ours to remove
        }
    }
    catalog_->refresh();
    {
        std::lock_guard lock(mutex_);
        jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(), [&](const auto & job) { return job->status.model == model->id; }),
                    jobs_.end());
    }
    return freed;
}

bool ModelDownloader::installs_into(const std::filesystem::path & folder) const {
    const std::vector<std::filesystem::path> roots = catalog_->model_roots();
    return !roots.empty() && same_place(roots.front(), folder);
}

Relocation ModelDownloader::relocate(const std::filesystem::path & folder, const std::function<bool()> & interrupted,
                                     const std::function<void()> & about_to_move) {
    Relocation result;
    result.to = folder;
    result.roots = catalog_->model_roots();
    if (!result.roots.empty()) {
        result.from = result.roots.front();
        if (same_place(result.from, folder)) return result;
    }

    {
        std::lock_guard lock(mutex_);
        if (relocating_) throw Error(ErrorCode::Busy, "the models are already being moved to another folder");
        for (const auto & job : jobs_) {
            if (job->status.active()) {
                throw Error(ErrorCode::Busy, "'" + job->status.model +
                                                 "' is being downloaded; wait for it, or cancel it, before changing the models folder");
            }
        }
        relocating_ = true;
    }
    struct Finished {
        ModelDownloader & self;
        ~Finished() {
            std::lock_guard lock(self.mutex_);
            self.relocating_ = false;
        }
    } finished{*this};

    const std::string folder_name = platform::utf8_from_path(folder);
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    if (!std::filesystem::is_directory(folder, ec)) throw Error(ErrorCode::IoError, "cannot create the folder " + folder_name);
    {
        // A folder models cannot be written into is found out now, not by the next download.
        const std::filesystem::path probe = folder / (".utts-" + platform::random_hex(6) + ".tmp");
        std::ofstream file(probe, std::ios::binary | std::ios::trunc);
        file << "utts";
        file.close();
        const bool written = static_cast<bool>(file);
        std::filesystem::remove(probe, ec);
        if (!written) throw Error(ErrorCode::IoError, "cannot write in the folder " + folder_name);
    }
    if (about_to_move) about_to_move();

    catalog_->refresh();
    std::vector<std::string> installed_before;
    for (const auto & model : catalog_->models()) {
        if (model->installed) installed_before.push_back(model->id);
    }

    if (!result.from.empty()) {
        log::info("moving the models from ", platform::utf8_from_path(result.from), " to ", folder_name);
        for (const auto & model : catalog_->models()) {
            std::vector<std::string> relative;
            for (const ModelFile & file : model->files) relative.push_back(file.path);
            if (relative.empty()) relative.push_back(model->entry);

            // What the old folder has of this model: its files, or the beginnings of them.
            std::vector<std::pair<std::filesystem::path, std::filesystem::path>> files;
            bool in_the_way = false;
            for (const std::string & name : relative) {
                if (!stays_inside(name)) continue;
                const std::filesystem::path from = result.from / platform::path_from_utf8(name);
                const std::filesystem::path to = folder / platform::path_from_utf8(name);
                for (const bool partial : {false, true}) {
                    const std::filesystem::path source = partial ? part_of(from) : from;
                    const std::filesystem::path target = partial ? part_of(to) : to;
                    if (!std::filesystem::is_regular_file(source, ec)) continue;
                    if (std::filesystem::exists(target, ec)) in_the_way = true;
                    files.emplace_back(source, target);
                }
            }
            if (files.empty()) continue;
            const bool was_installed =
                model->installed && same_place(model->entry_path, result.from / platform::path_from_utf8(model->entry));
            try {
                if (interrupted && interrupted()) throw Error(ErrorCode::Cancelled, "the move was interrupted");
                // Nothing in the new folder is written over: what is there may be somebody's.
                if (in_the_way) throw Error(ErrorCode::IoError, "the new folder already has files of this model");
                result.bytes_moved += move_together(files, options_.reserve_bytes, options_.move_by_copying, interrupted);
                if (was_installed) result.moved.push_back(model->id);
                // The folders the model came with, when nothing else is left in them.
                for (const auto & moved : files) {
                    for (std::filesystem::path parent = moved.first.parent_path(); parent != result.from && !parent.empty();
                         parent = parent.parent_path()) {
                        ec.clear();
                        if (!std::filesystem::remove(parent, ec) || ec) break;
                    }
                }
            } catch (const Error & e) {
                log::warn("'", model->id, "' stays in ", platform::utf8_from_path(result.from), ": ", e.what());
                result.left.push_back({model->id, e.what()});
            }
        }
        // The old folder itself goes when the models were all there was in it.
        ec.clear();
        std::filesystem::remove(result.from, ec);
    }

    // The new folder first; then the others models were looked for in.
    std::vector<std::filesystem::path> roots{folder};
    for (size_t i = 1; i < result.roots.size(); ++i) {
        const bool listed = std::any_of(roots.begin(), roots.end(), [&](const auto & root) { return same_place(root, result.roots[i]); });
        if (!listed && !same_place(result.roots[i], result.from)) roots.push_back(result.roots[i]);
    }
    catalog_->set_model_roots(roots);
    // A model that stayed behind is not lost for that: its folder is still looked into.
    const bool all_found = std::all_of(installed_before.begin(), installed_before.end(), [&](const std::string & id) {
        const auto model = catalog_->find_model(id);
        return model && model->installed;
    });
    if (!all_found) {
        roots.insert(roots.begin() + 1, result.from);
        catalog_->set_model_roots(roots);
    }
    result.roots = roots;
    result.changed = true;
    log::info("models folder: ", folder_name, " (", result.moved.size(), " moved, ", result.left.size(), " left where they were)");
    return result;
}

void ModelDownloader::set_progress(const std::shared_ptr<Job> & job, uint64_t bytes_done) {
    // The speed over about the last second, smoothed so that the figure can be read.
    static thread_local Clock::time_point mark;
    static thread_local uint64_t mark_bytes = 0;
    static thread_local const Job * mark_job = nullptr;
    const Clock::time_point now = Clock::now();
    std::lock_guard lock(mutex_);
    job->status.bytes_done = bytes_done;
    if (mark_job != job.get() || bytes_done < mark_bytes) {
        mark_job = job.get();
        mark = now;
        mark_bytes = bytes_done;
        return;
    }
    const double seconds = std::chrono::duration<double>(now - mark).count();
    if (seconds < 1.0) return;
    const double speed = static_cast<double>(bytes_done - mark_bytes) / seconds;
    job->status.bytes_per_second = job->status.bytes_per_second > 0 ? 0.5 * job->status.bytes_per_second + 0.5 * speed : speed;
    mark = now;
    mark_bytes = bytes_done;
}

void ModelDownloader::worker_loop() {
    for (;;) {
        std::shared_ptr<Job> job;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stopping_.load() || !queue_.empty(); });
            if (stopping_.load()) return;
            job = queue_.front();
            queue_.pop_front();
            job->status.state = DownloadStatus::State::Downloading;
        }
        run(job);
    }
}

void ModelDownloader::run(const std::shared_ptr<Job> & job) {
    const std::string id = job->status.model;
    try {
        const std::shared_ptr<const ModelInfo> model = catalog_->named_model(id);
        const std::filesystem::path root = install_root();
        std::error_code ec;
        std::filesystem::create_directories(root, ec);
        if (ec) throw Error(ErrorCode::IoError, "cannot create " + platform::utf8_from_path(root) + ": " + ec.message());

        // What is already there does not have to fit again.
        uint64_t missing = 0;
        for (const ModelFile & file : model->files) {
            const std::filesystem::path path = root / platform::path_from_utf8(file.path);
            const uint64_t have = size_or_zero(path) == file.size ? file.size : std::min(size_or_zero(part_of(path)), file.size);
            missing += file.size - have;
        }
        const std::filesystem::space_info space = std::filesystem::space(root, ec);
        if (!ec && space.available < missing + options_.reserve_bytes) {
            throw Error(ErrorCode::IoError, "not enough free space in " + platform::utf8_from_path(root) + ": the model needs " +
                                                megabytes(missing) + " more and " + megabytes(options_.reserve_bytes) +
                                                " has to stay free, but only " + megabytes(space.available) + " is free");
        }

        log::info("downloading model '", id, "' (", megabytes(job->status.bytes_total), ") into ", platform::utf8_from_path(root));
        uint64_t done = 0;
        for (const ModelFile & file : model->files) {
            fetch_file(job, *model, file, root, done);
            done += file.size;
        }
        catalog_->refresh();
        std::function<void(const std::string &)> installed;
        {
            std::lock_guard lock(mutex_);
            installed = installed_;
        }
        log::info("model '", id, "' is installed");
        // Before the download is said to be done: whoever waits for that then finds the model
        // already waiting to be prepared, never a moment in which nothing is known of it.
        if (installed) installed(model->id);
        {
            std::lock_guard lock(mutex_);
            job->status.state = DownloadStatus::State::Done;
            job->status.bytes_done = job->status.bytes_total;
            job->status.bytes_per_second = 0;
        }
    } catch (const std::exception & e) {
        const auto * const error = dynamic_cast<const Error *>(&e);
        const ErrorCode code = error ? error->code() : ErrorCode::Internal;
        std::lock_guard lock(mutex_);
        job->status.bytes_per_second = 0;
        if (code == ErrorCode::Cancelled) {
            job->status.state = DownloadStatus::State::Cancelled;
            log::info("the download of '", id, "' was cancelled");
        } else {
            job->status.state = DownloadStatus::State::Failed;
            job->status.code = code;
            job->status.error = e.what();
            log::warn("the download of '", id, "' failed: ", e.what());
        }
    }
}

void ModelDownloader::fetch_file(const std::shared_ptr<Job> & job, const ModelInfo & model, const ModelFile & file,
                                 const std::filesystem::path & root, uint64_t done_before) {
    const std::filesystem::path target = root / platform::path_from_utf8(file.path);
    const std::filesystem::path part = part_of(target);
    const std::string part_name = platform::utf8_from_path(part);
    std::error_code ec;
    if (std::filesystem::exists(target, ec) && size_or_zero(target) == file.size) {
        set_progress(job, done_before + file.size);
        return;
    }
    std::filesystem::create_directories(target.parent_path(), ec);
    if (ec) throw Error(ErrorCode::IoError, "cannot create " + platform::utf8_from_path(target.parent_path()) + ": " + ec.message());

    const std::string url = url_of(model, file);
    const auto cancelled = [&] { return interrupted(job); };
    int failures = 0;
    for (;;) {
        if (cancelled()) throw Error(ErrorCode::Cancelled, "the download was cancelled");
        // What an earlier attempt left is continued; more than the file can hold is not ours.
        uint64_t offset = size_or_zero(part);
        if (file.size != 0 && offset > file.size) {
            std::filesystem::remove(part, ec);
            offset = 0;
        }
        set_progress(job, done_before + offset);
        if (file.size != 0 && offset == file.size) break;

        std::ofstream out;
        uint64_t written = offset;
        std::string refusal;      // an answer that trying again will not change
        std::string trouble;      // one that it may
        bool start_over = false;  // what is on the disk cannot be continued
        platform::HttpSink sink;
        // Asked also while nothing arrives: a connection that went quiet does not hold up a
        // cancelled download, or the service when it stops.
        sink.alive = [&] { return !cancelled(); };
        sink.on_response = [&](const platform::HttpResponse & response) {
            if (response.status == 206 && offset > 0) {
                out.open(part, std::ios::binary | std::ios::app);
            } else if (response.status == 200) {
                // The whole file: it was asked for, or the server does not do ranges.
                written = 0;
                out.open(part, std::ios::binary | std::ios::trunc);
            } else if (response.status == 416 && offset > 0) {
                start_over = true;
                return false;
            } else {
                const std::string answer = "the server answered " + std::to_string(response.status) + " for " + url;
                if (response.status >= 500 || response.status == 408 || response.status == 429) {
                    trouble = answer;
                } else {
                    refusal = answer;
                }
                return false;
            }
            if (!out) refusal = "cannot write " + part_name;
            return static_cast<bool>(out);
        };
        sink.on_data = [&](const uint8_t * data, size_t size) {
            out.write(reinterpret_cast<const char *>(data), static_cast<std::streamsize>(size));
            if (!out) {
                refusal = "cannot write " + part_name + " (is the disk full?)";
                return false;
            }
            written += size;
            set_progress(job, done_before + written);
            return !cancelled();
        };
        if (offset > 0) log::debug("continuing ", file.repo_path, " at byte ", offset);
        try {
            fetcher_->get(url, offset, sink);
        } catch (const Error & e) {
            // A server that cannot continue a file is asked for all of it.
            if (e.code() != ErrorCode::IoError) throw;
            trouble = e.what();
        }
        out.close();

        if (cancelled()) throw Error(ErrorCode::Cancelled, "the download was cancelled");
        if (!refusal.empty()) throw Error(ErrorCode::IoError, refusal);
        if (start_over) {
            std::filesystem::remove(part, ec);
            continue;
        }
        const uint64_t have = size_or_zero(part);
        if (trouble.empty()) {
            if (file.size == 0 || have == file.size) break;
            if (have > file.size) {
                std::filesystem::remove(part, ec);
                throw Error(ErrorCode::IoError, file.repo_path + " is larger at its source than the catalog says; it was not installed");
            }
            trouble = "the connection closed before the end of " + file.repo_path;
        }
        // Tried again from where it stopped. Attempts that got somewhere do not count against it.
        failures = have >= offset + kMeaningfulProgress ? 1 : failures + 1;
        if (failures > options_.retries) throw Error(ErrorCode::IoError, trouble);
        if (have == offset && offset > 0 && failures == options_.retries) {
            // Nothing more comes for this offset: one last attempt from the beginning.
            std::filesystem::remove(part, ec);
        }
        log::warn("download of ", file.repo_path, " interrupted (", trouble, "); trying again");
        std::unique_lock lock(mutex_);
        wake_.wait_for(lock, std::chrono::milliseconds(static_cast<long long>(options_.retry_wait_ms) * failures), cancelled);
    }

    {
        std::lock_guard lock(mutex_);
        job->status.state = DownloadStatus::State::Verifying;
    }
    if (hash_of(part, cancelled) != file.sha256) {
        std::filesystem::remove(part, ec);
        throw Error(ErrorCode::IoError, file.repo_path + " does not match the checksum in the catalog and was deleted. If it "
                                                         "happens again, the file changed at its source.");
    }
    std::filesystem::rename(part, target, ec);
    if (ec) throw Error(ErrorCode::IoError, "cannot put " + platform::utf8_from_path(target) + " in place: " + ec.message());
    std::lock_guard lock(mutex_);
    job->status.state = DownloadStatus::State::Downloading;
}

}  // namespace utts
