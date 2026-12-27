// The models of the service's catalog, and installing and removing them. Everything is asked of
// the service on a thread of its own, because a call may have to start the service first.
#pragma once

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
    bool loaded = false;
    bool is_default = false;
    bool verified = false;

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

    bool loaded() const { return loaded_; }
    const QList<ModelEntry> & models() const { return models_; }
    const ModelEntry * find(const QString & id) const;
    const ModelEntry * defaultModel() const;
    // Where the service installs what it downloads.
    const QString & folder() const { return folder_; }
    bool downloading() const;

signals:
    void changed();
    // A model was installed or removed: the service has other voices to offer now.
    void installedChanged();
    // A download that was running ended; `error` is empty when the model is installed.
    void downloadEnded(const QString & id, const QString & name, bool installed, const QString & error);
    void failed(const QString & message);

private:
    using Command = std::function<void(sdk::Client &)>;
    struct Task {
        Command command;  // empty: only ask how things stand
        QString started;  // the model whose download the command asks for
    };
    struct Snapshot {
        QList<ModelEntry> models;
        QString folder;
        QString started;  // the download this answer is the first news of
    };

    void post(Command command, const QString & started = QString());
    void run();
    void apply(const Snapshot & snapshot, const QString & command_error, const QString & error);

    QList<ModelEntry> models_;
    QString folder_;
    bool loaded_ = false;
    QSet<QString> watched_;  // downloads whose end is still to be announced
    QTimer poll_;

    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Task> commands_;
    bool refresh_waiting_ = false;  // a plain refresh is in the queue already
    bool stopping_ = false;
    std::thread worker_;
};

}  // namespace utts::reader
