#include "reader.h"

#include <QMetaObject>

#include <algorithm>
#include <chrono>
#include <exception>

#include "sentences.h"
#include "utts.hpp"
#include "utts/audio_out/player.h"

namespace utts::reader {

namespace {

// How much audio waits in the player. Enough to ride out a slow sentence, little enough that the
// service does not synthesize minutes of a text the listener may stop.
constexpr int kBufferMs = 4000;
constexpr int kPollMs = 80;

bool connection_lost(utts_status status) {
    return status == UTTS_NOT_CONNECTED || status == UTTS_IO_ERROR || status == UTTS_TIMEOUT ||
           status == UTTS_PROTOCOL_ERROR;
}

}  // namespace

Reader::Reader(QObject * parent, std::chrono::milliseconds idle_close)
    : QObject(parent), player_(std::make_unique<audio_out::Player>()), idle_close_(idle_close) {
    poll_.setInterval(kPollMs);
    connect(&poll_, &QTimer::timeout, this, &Reader::poll);
    worker_ = std::thread([this] { run(); });
}

Reader::~Reader() {
    ++generation_;
    player_->stop();
    {
        std::lock_guard lock(mutex_);
        quit_ = true;
        pending_.reset();
        if (active_) utts_cancel(active_);
    }
    wake_.notify_one();
    if (worker_.joinable()) worker_.join();
}

bool Reader::deviceOpen() const { return player_->is_open(); }

void Reader::setState(State state) {
    if (state_ == state) return;
    state_ = state;
    emit stateChanged(state);
}

void Reader::read(const ReadRequest & request) {
    request_ = request;
    utf8_ = request.text.toUtf8();
    starts_.clear();
    emit started(request_);
    begin(0);
}

// Starts the reading at a byte offset of the text, replacing whatever was being read.
void Reader::begin(qsizetype offset) {
    const quint64 generation = ++generation_;  // from here on the job in progress is stale
    player_->stop();                           // and silent
    player_->resume();                         // a new reading is never born paused
    current_ = Mark{};
    job_start_ = offset;
    heard_ = false;
    {
        std::lock_guard lock(mutex_);
        Job job;
        job.generation = generation;
        job.text = utf8_;
        job.start = offset;
        job.voice = request_.voice;
        job.speed = request_.speed;
        pending_ = std::move(job);
        marks_.clear();
        marks_generation_ = 0;
        if (active_) utts_cancel(active_);
    }
    wake_.notify_one();
    setState(State::Starting);
    poll_.start();
}

void Reader::restartFromCurrent() {
    if (!active()) return;
    const bool was_paused = state_ == State::Paused;
    begin(current_.length >= 0 ? current_.offset : job_start_);
    if (was_paused) pause();
}

void Reader::pause() {
    if (state_ != State::Starting && state_ != State::Speaking) return;
    player_->pause();
    setState(State::Paused);
}

void Reader::resume() {
    if (state_ != State::Paused) return;
    player_->resume();
    setState(heard_ ? State::Speaking : State::Starting);
}

void Reader::togglePause() {
    if (state_ == State::Paused) {
        resume();
    } else {
        pause();
    }
}

void Reader::stop() {
    if (!active()) return;
    ++generation_;
    player_->stop();
    {
        std::lock_guard lock(mutex_);
        pending_.reset();
        if (active_) utts_cancel(active_);
    }
    poll_.stop();
    setState(State::Idle);
    emit finished(false);
}

void Reader::setSpeed(double speed) {
    if (request_.speed == speed) return;
    request_.speed = speed;
    restartFromCurrent();
}

void Reader::setVoice(const QString & voice) {
    if (request_.voice == voice) return;
    request_.voice = voice;
    restartFromCurrent();
}

void Reader::nextSentence() {
    if (!active() || current_.length < 0) return;
    const bool was_paused = state_ == State::Paused;
    const qsizetype next = current_.offset + current_.length;
    if (next >= utf8_.size()) {
        stop();
        return;
    }
    begin(next);
    if (was_paused) pause();
}

void Reader::previousSentence() {
    if (!active()) return;
    const bool was_paused = state_ == State::Paused;
    const qsizetype here = current_.length >= 0 ? current_.offset : job_start_;
    const auto it = starts_.lower_bound(here);
    begin(it == starts_.begin() ? 0 : *std::prev(it));
    if (was_paused) pause();
}

double Reader::progress() const {
    if (utf8_.isEmpty()) return 0;
    const qsizetype at = current_.length >= 0 ? current_.offset : job_start_;
    return std::clamp(static_cast<double>(at) / static_cast<double>(utf8_.size()), 0.0, 1.0);
}

QString Reader::currentSentence() const {
    if (current_.length < 0) return {};
    return QString::fromUtf8(utf8_.mid(current_.offset, current_.length)).simplified();
}

void Reader::warmUp(const QString & model) {
    if (active()) return;
    {
        std::lock_guard lock(mutex_);
        if (pending_) return;
        Job job;
        job.warm_up = true;
        job.generation = generation_.load();
        job.model = model;
        pending_ = std::move(job);
    }
    wake_.notify_one();
}

// Finds the sentence whose audio is leaving the speakers now.
void Reader::poll() {
    if (state_ == State::Idle) return;
    Mark now;
    {
        std::lock_guard lock(mutex_);
        if (marks_generation_ != generation_.load() || marks_.empty()) return;
        const quint64 played = player_->played_frames() - frame_base_;
        for (const Mark & mark : marks_) {
            starts_.insert(mark.offset);
            if (mark.frame <= played) now = mark;
        }
    }
    if (now.length < 0 || (now.offset == current_.offset && now.length == current_.length)) return;
    current_ = now;
    emit sentenceChanged(QString::fromUtf8(utf8_.left(now.offset)).size(),
                         QString::fromUtf8(utf8_.mid(now.offset, now.length)).size());
}

// ---- Worker thread --------------------------------------------------------------------------

void Reader::run() {
    std::unique_ptr<sdk::Client> client;
    const auto drop_client = [&] {
        {
            std::lock_guard lock(mutex_);
            active_ = nullptr;
        }
        client.reset();
    };

    for (;;) {
        Job job;
        {
            std::unique_lock lock(mutex_);
            const auto ready = [this] { return quit_ || pending_.has_value(); };
            if (player_->is_open() && !wake_.wait_for(lock, idle_close_, ready)) {
                lock.unlock();
                player_->close();  // only this thread opens and closes the device
                lock.lock();
            }
            wake_.wait(lock, ready);
            if (quit_) break;
            job = std::move(*pending_);
            pending_.reset();
        }

        QString error;
        bool no_model = false;
        bool completed = false;
        bool heard = false;
        // A connection that dropped while idle (the service was stopped or restarted) shows on
        // the next use: that is retried once with a new connection, which starts the service.
        for (int attempt = 0; attempt < 2; ++attempt) {
            error.clear();
            no_model = false;
            try {
                if (!client) {
                    sdk::ConnectOptions options;
                    options.client_name = "reader";
                    client = std::make_unique<sdk::Client>(options);
                    std::lock_guard lock(mutex_);
                    active_ = client->native_handle();
                }
                if (job.warm_up) {
                    if (!stale(job)) client->load_model(job.model.toStdString());  // "" is the default model
                } else if (!stale(job)) {
                    completed = speak(*client, job, heard);
                }
                break;
            } catch (const sdk::Error & e) {
                error = QString::fromUtf8(e.what());
                no_model = e.status() == UTTS_MODEL_NOT_INSTALLED;
                const bool lost = connection_lost(e.status());
                if (lost) drop_client();
                if (!lost || heard) break;
            } catch (const std::exception & e) {
                error = QString::fromUtf8(e.what());  // the audio device, most likely
                break;
            }
        }

        if (job.warm_up) continue;  // best effort: a real reading reports what is wrong
        QMetaObject::invokeMethod(
            this,
            [this, generation = job.generation, completed, error, no_model] {
                if (generation != generation_.load()) return;  // replaced or stopped meanwhile
                poll_.stop();
                setState(State::Idle);
                if (!error.isEmpty()) {
                    emit failed(error, no_model);
                } else {
                    emit finished(completed);
                }
            },
            Qt::QueuedConnection);
    }
    drop_client();
}

// True when the text was heard to its end.
bool Reader::speak(sdk::Client & client, const Job & job, bool & heard) {
    sdk::SpeakOptions options;
    options.voice = job.voice.toStdString();
    options.speed = static_cast<float>(job.speed);
    options.priority = UTTS_PRIORITY_INTERACTIVE;

    sdk::Callbacks callbacks;
    callbacks.on_start = [&](int sample_rate, int) {
        // The device stays open between readings; it is reopened only for another sample rate.
        if (!player_->is_open() || player_rate_ != sample_rate) player_->open(sample_rate, 1, kBufferMs);
        player_rate_ = sample_rate;
        player_->resume_after_stop();
        std::lock_guard lock(mutex_);
        frame_base_ = player_->played_frames();
        marks_.clear();
        marks_generation_ = job.generation;
    };
    callbacks.on_segment = [&](const sdk::Segment & segment) {
        // The service says where a segment starts in the audio and how long it lasts. Where the
        // sentences inside it start is estimated from their share of the segment's text.
        const qsizetype begin = job.start + static_cast<qsizetype>(segment.text_offset);
        const qsizetype length = static_cast<qsizetype>(segment.text_length);
        std::vector<Span> sentences = splitSentences(job.text, begin, length);
        if (sentences.empty()) sentences.push_back(Span{begin, length});
        std::lock_guard lock(mutex_);
        if (marks_generation_ != job.generation) return;
        for (const Span & sentence : sentences) {
            const double share = length > 0 ? static_cast<double>(sentence.offset - begin) / static_cast<double>(length) : 0.0;
            marks_.push_back(Mark{segment.audio_offset_frames + static_cast<quint64>(share * static_cast<double>(segment.audio_frames)),
                                  sentence.offset, sentence.length});
        }
    };
    callbacks.on_audio = [&](const std::int16_t * samples, std::size_t count) {
        if (stale(job)) return false;
        if (!heard) {
            heard = true;
            QMetaObject::invokeMethod(
                this,
                [this, generation = job.generation] {
                    if (generation != generation_.load()) return;
                    heard_ = true;
                    if (state_ == State::Starting) setState(State::Speaking);
                },
                Qt::QueuedConnection);
        }
        return player_->write(samples, count);  // waits while the buffer is full; false when stopped
    };

    const std::string text(job.text.constData() + job.start, static_cast<size_t>(job.text.size() - job.start));
    const sdk::Stats stats = client.speak(text, options, callbacks);
    if (stats.cancelled || stale(job)) return false;
    // Everything was synthesized; now it has to be heard.
    return player_->drain() && !stale(job);
}

}  // namespace utts::reader
