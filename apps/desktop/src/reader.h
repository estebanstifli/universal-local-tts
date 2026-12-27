// Reads a text aloud: asks the service for the audio, plays it as it arrives and follows which
// sentence is being heard. One reading at a time; a new one replaces the one in progress.
#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QTimer>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <vector>

struct utts_client;
namespace utts::audio_out {
class Player;
}
namespace utts::sdk {
class Client;
}

namespace utts::reader {

struct ReadRequest {
    QString text;
    QString voice;        // empty: the default voice of the service
    double speed = 1.0;
    QString source;       // where the text came from: "selection", "clipboard", "file", "window", "history"
};

class Reader : public QObject {
    Q_OBJECT

public:
    enum class State {
        Idle,
        Starting,  // asked for, nothing heard yet: the service may be starting or loading the model
        Speaking,
        Paused,
    };
    Q_ENUM(State)

    // The output device stays open between readings, so that the next one starts at once, but
    // not for longer than `idle_close`: an open device keeps the computer from going to sleep.
    explicit Reader(QObject * parent = nullptr, std::chrono::milliseconds idle_close = std::chrono::seconds(20));
    ~Reader() override;
    bool deviceOpen() const;

    State state() const { return state_; }
    bool active() const { return state_ != State::Idle; }
    // The text being read, or the last one that was.
    const ReadRequest & request() const { return request_; }

    void read(const ReadRequest & request);
    void pause();
    void resume();
    void togglePause();
    void stop();

    // These apply to the reading in progress from the sentence being heard, and to later ones.
    void setSpeed(double speed);
    void setVoice(const QString & voice);

    void nextSentence();
    void previousSentence();

    // How far into the text the reading is, 0 .. 1.
    double progress() const;
    // The sentence being heard; empty before the first one.
    QString currentSentence() const;

    // Starts the service and loads a model (an empty name: the default one) ahead of the text,
    // so that the wait for the first words overlaps with whatever the caller still has to do.
    // Does nothing while reading.
    void warmUp(const QString & model);

signals:
    void stateChanged(utts::reader::Reader::State state);
    // A new text is about to be read (not sent when a reading only restarts with another speed).
    void started(const utts::reader::ReadRequest & request);
    // Positions in request().text, in UTF-16 units as QString counts them.
    void sentenceChanged(qsizetype offset, qsizetype length);
    // The reading ended: it was heard to the end, or it was stopped.
    void finished(bool completed);
    // `no_model`: the service has no model installed to read with, which no retry will fix.
    void failed(const QString & message, bool no_model);

private:
    struct Job {
        bool warm_up = false;
        quint64 generation = 0;
        QByteArray text;      // UTF-8; from `start` on is what the service gets
        qsizetype start = 0;
        QString voice;
        QString model;        // warm-up only
        double speed = 1.0;
    };
    // Where a sentence starts in the audio of the current job, and where it is in the text.
    struct Mark {
        quint64 frame = 0;
        qsizetype offset = 0;
        qsizetype length = -1;  // -1: none yet
    };

    void begin(qsizetype offset);
    void restartFromCurrent();
    void setState(State state);
    void poll();
    void run();
    bool speak(utts::sdk::Client & client, const Job & job, bool & heard);
    bool stale(const Job & job) const { return generation_.load() != job.generation; }

    // The GUI thread's view.
    State state_ = State::Idle;
    ReadRequest request_;
    QByteArray utf8_;
    std::set<qsizetype> starts_;  // where the sentences seen so far begin
    Mark current_;
    qsizetype job_start_ = 0;
    bool heard_ = false;
    QTimer poll_;

    // Shared with the worker.
    std::unique_ptr<audio_out::Player> player_;
    std::atomic<quint64> generation_{0};  // of the newest job; older ones are stale and stop
    std::mutex mutex_;
    std::condition_variable wake_;
    std::optional<Job> pending_;
    bool quit_ = false;
    utts_client * active_ = nullptr;  // the worker's connection, for cancelling
    std::vector<Mark> marks_;
    quint64 marks_generation_ = 0;
    quint64 frame_base_ = 0;
    int player_rate_ = 0;  // worker only
    const std::chrono::milliseconds idle_close_;
    std::thread worker_;
};

}  // namespace utts::reader
