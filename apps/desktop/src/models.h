// The models of the service's catalog, and installing and removing them. Everything is asked of
// the service on a thread of its own, because a call may have to start the service first.
#pragma once

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

namespace utts::sdk {
class Client;
}

namespace utts::reader {

struct ModelEntry {
    QString id;
    QString name;
    QString description;
    QString license;        // SPDX identifier
    QString license_url;
    QString license_notes;
    QString commercial_use;  // "yes", "conditional", "no" or "unclear", as the catalog says
    QString source;         // where a download comes from; empty when the catalog names no source
    QStringList languages;  // BCP 47
    int voices = 0;
    quint64 bytes = 0;      // size of the download
    bool installed = false;
    bool built_in = false;  // the voices of the system: nothing to download, to try or to delete
    bool loaded = false;
    bool is_default = false;
    bool verified = false;  // somebody of this project synthesized speech with it
    bool clones = false;    // the catalog says it speaks with the voice of a recording

    // What the service found when it prepared the model, which it does by itself after a
    // download: "none" (nothing known, the catalog's word is taken), "pending", "running",
    // "ready" or "failed".
    QString prepared;
    QString prepare_error;
    QString prepare_backend;       // what it ran on, of a model that is ready
    bool cut_short = false;        // its first sentence was not said whole
    bool own_voices = true;        // of a model that is ready: it has voices of its own
    bool recorded_voices = false;  // and it speaks with the voice of a recording

    // Its download since the service started, when there was one: "queued", "downloading",
    // "verifying", "done", "failed" or "cancelled".
    QString download;
    quint64 bytes_done = 0;
    quint64 bytes_total = 0;
    double bytes_per_second = 0;
    QString download_error;

    bool downloading() const {
        return download == QLatin1String("queued") || download == QLatin1String("downloading") ||
               download == QLatin1String("verifying");
    }
    bool preparing() const {
        return installed && (prepared == QLatin1String("pending") || prepared == QLatin1String("running"));
    }
    bool unusable() const { return installed && prepared == QLatin1String("failed"); }
};

// A graphics card as the engine of the service counts them: `index` is what the setting
// `device` means for `backend`.
struct EngineCard {
    QString backend;
    int index = 0;
    QString name;
    bool shares_memory = false;  // the graphics of the processor, without memory of their own
    quint64 memory_mb = 0;       // 0: not known
};

// The settings of the service that can change while it runs, and the computer it runs on. They
// belong to the service: every program that speaks through it shares them.
struct EngineSettings {
    QString default_model;
    QString backend;              // "cpu", "cuda", ...
    int device = -1;              // -1: the card with the most memory of its own
    int threads = 0;              // 0: left to the service
    int effective_threads = 0;    // what 0 comes to on this computer
    int max_loaded_models = 0;    // 0: no limit
    int idle_unload_seconds = 0;  // 0: models stay loaded
    int min_free_memory_mb = 0;   // 0: not checked
    QStringList backends;         // what `backend` may be
    QStringList engine_backends;  // which of those the engine library was built with
    // The service says which cards its engine has, and takes "whichever is best" for a device.
    // One of an older version does neither: a card is then a number.
    bool lists_cards = false;
    QList<EngineCard> cards;
    // The card "whichever is best" comes to for a backend, and for "best" when the backend is
    // empty: the one with the most memory of its own. Null when there is no such card.
    const EngineCard * largestCard(const QString & backend) const;
    QString file;                 // where changes are kept; empty: until the service stops

    int cores = 0;                // physical processor cores
    QStringList gpus;             // "NVIDIA GeForce RTX 3060 (12 GB)"
    quint64 memory_mb = 0;        // of the computer
    quint64 memory_free_mb = 0;
    quint64 service_memory_mb = 0;  // what the service holds now
    // The models in memory now, and the backend each one really runs on: (model id, backend).
    // Not always the backend that was asked for; the service falls back to the processor.
    QList<std::pair<QString, QString>> in_use;

    // The settings themselves, without what was only measured.
    bool sameSettings(const EngineSettings & other) const {
        return default_model == other.default_model && backend == other.backend && device == other.device &&
               threads == other.threads && max_loaded_models == other.max_loaded_models &&
               idle_unload_seconds == other.idle_unload_seconds && min_free_memory_mb == other.min_free_memory_mb;
    }
};

// How the check of the computer stands, or what the last one found: the service's
// `check_status`. A model is measured on the processor and on each graphics card.
struct ComputerCheck {
    struct Row {
        QString label;    // "the processor, 8 threads", "NVIDIA GeForce RTX 3050 Laptop GPU (vulkan 1)"
        bool ok = false;
        QString error;    // why it did not speak
        double rtf = 0;   // seconds it takes to make a second of speech
        bool fastest = false;
        bool current = false;  // what the service was set to when it was checked
    };
    // "": the service that answers has no such call. "none": never checked. "running", "done",
    // "cancelled", "failed".
    QString state;
    QString error;
    QString model;
    int step = 0;         // while it runs: which of `steps` is being tried, and what it is
    int steps = 0;
    QString trying;
    QList<Row> rows;
    QJsonObject recommended;  // what to give changeSettings for the fastest; empty: nothing spoke
    bool in_use = false;      // the service is set to the fastest already
    QString verdict;          // of the fastest: "fast", "keeps_up", "slow"
    QString report;           // all of it as text, for somebody to pass on

    bool running() const { return state == QLatin1String("running"); }
};

// What became of the models when their folder was changed.
struct FolderMove {
    bool changed = false;  // false: that was the folder already
    QString from;
    QString to;
    QStringList moved;                        // ids of the models that are in the new folder now
    QList<std::pair<QString, QString>> left;  // (model id, why it stayed where it was)
    quint64 bytes = 0;
};

// "190 MB".
QString dataSize(quint64 bytes);

class ModelStore : public QObject {
    Q_OBJECT

public:
    explicit ModelStore(QObject * parent = nullptr);
    ~ModelStore() override;

    // Asks the service for its models and downloads. changed() follows, or failed().
    void refresh();
    // Each of these asks the service for one thing and then for the state of everything:
    // changed() follows, after failed() when the service refused.
    void download(const QString & id);
    void cancel(const QString & id);
    void remove(const QString & id);
    // Has the service try an installed model again: load it, have it say a sentence, and write
    // down what worked.
    void prepare(const QString & id);
    // Changes settings of the service: the keys of its `set_config` call. changed() follows,
    // after settingsRefused() when the service said no.
    void changeSettings(const QJsonObject & changes);
    // Has the service install its models in another folder, on any drive, and move there the ones
    // it has. That lasts as long as copying them when the drive is another one; moving() says
    // that it is under way. folderMoved() follows, or folderRefused(), and then changed().
    void moveFolder(const QString & folder);
    bool moving() const { return moving_; }
    // Has the service check the computer with the model of a voice of the reader ("model/voice";
    // empty: the default model), and stop a check. changed() follows as it goes on, after
    // checkRefused() when the service said no.
    void checkComputer(const QString & voice);
    void cancelCheck();
    const ComputerCheck & check() const { return check_; }

    bool loaded() const { return loaded_; }
    // The settings were read. They are not when the service that answers is an older one that
    // has no call for them: settingsUnsupported() says so.
    bool hasSettings() const { return has_settings_; }
    bool settingsUnsupported() const { return settings_unsupported_; }
    const EngineSettings & settings() const { return settings_; }
    const QList<ModelEntry> & models() const { return models_; }
    const ModelEntry * find(const QString & id) const;
    const ModelEntry * defaultModel() const;
    // Where the service installs what it downloads.
    const QString & folder() const { return folder_; }
    bool downloading() const;
    // A model that was downloaded is being tried by the service.
    bool preparing() const;

signals:
    void changed();
    // A model was installed or removed, or the service found out which voices one has: it has
    // other voices to offer now.
    void installedChanged();
    // A download that was running ended; `error` is empty when the model is installed.
    void downloadEnded(const QString & id, const QString & name, bool installed, const QString & error);
    void failed(const QString & message);
    // Another model speaks now when none is named.
    void defaultModelChanged();
    void settingsRefused(const QString & message);
    void folderMoved(const utts::reader::FolderMove & move);
    void folderRefused(const QString & message);
    void checkRefused(const QString & message);

private:
    enum class Kind { Refresh, Models, Settings, Folder, Check };
    struct Snapshot {
        QList<ModelEntry> models;
        QString folder;
        QString started;  // the download this answer is the first news of
        bool has_settings = false;
        bool settings_unsupported = false;
        Kind kind = Kind::Refresh;
        EngineSettings settings;
        FolderMove move;  // what a change of folder did
        ComputerCheck check;
    };
    // What is asked of the service; it may write what was answered into the snapshot.
    using Command = std::function<void(sdk::Client &, Snapshot &)>;
    struct Task {
        Command command;  // empty: only ask how things stand
        QString started;  // the model whose download the command asks for
        Kind kind = Kind::Refresh;
    };

    // everything: the answer also carries the settings and the computer. Following a download
    // does not need them several times a second.
    void post(Command command, const QString & started = QString(), bool everything = true, Kind kind = Kind::Models);
    void run();
    void apply(const Snapshot & snapshot, const QString & command_error, const QString & error);

    QList<ModelEntry> models_;
    EngineSettings settings_;
    ComputerCheck check_;
    bool has_settings_ = false;
    bool settings_unsupported_ = false;
    QString folder_;
    bool loaded_ = false;
    bool moving_ = false;
    QSet<QString> watched_;  // downloads whose end is still to be announced
    QTimer poll_;

    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Task> commands_;
    bool refresh_waiting_ = false;  // a plain refresh is in the queue already
    bool everything_wanted_ = false;  // the next answer is to carry the settings too
    bool stopping_ = false;
    std::thread worker_;
};

}  // namespace utts::reader
