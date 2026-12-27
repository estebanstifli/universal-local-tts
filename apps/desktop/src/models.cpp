#include "models.h"

#include <QDir>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QMetaObject>
#include <QSet>

#include <optional>

#include "utts.hpp"

namespace utts::reader {

namespace {

// While something is being downloaded the figures are asked for this often.
constexpr int kPollMs = 400;

QJsonObject object_of(const std::string & text) { return QJsonDocument::fromJson(QByteArray::fromStdString(text)).object(); }

std::string model_argument(const QString & id) {
    return QJsonDocument(QJsonObject{{QStringLiteral("model"), id}}).toJson(QJsonDocument::Compact).toStdString();
}

quint64 bytes_of(const QJsonValue & value) { return static_cast<quint64>(qMax(0.0, value.toDouble())); }

}  // namespace

QString dataSize(quint64 bytes) { return QLocale().formattedDataSize(static_cast<qint64>(bytes), 0, QLocale::DataSizeSIFormat); }

ModelStore::ModelStore(QObject * parent) : QObject(parent) {
    poll_.setInterval(kPollMs);
    connect(&poll_, &QTimer::timeout, this, &ModelStore::refresh);
    worker_ = std::thread([this] { run(); });
}

ModelStore::~ModelStore() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    worker_.join();
}

void ModelStore::post(Command command, const QString & started) {
    {
        std::lock_guard lock(mutex_);
        if (!command) {
            // The answer to any command carries the state of everything: one refresh is enough.
            if (refresh_waiting_) return;
            refresh_waiting_ = true;
        }
        commands_.push_back(Task{std::move(command), started});
    }
    wake_.notify_one();
}

void ModelStore::refresh() { post({}); }

void ModelStore::download(const QString & id) {
    post([argument = model_argument(id)](sdk::Client & client) { client.call("download", argument); }, id);
}

void ModelStore::cancel(const QString & id) {
    post([argument = model_argument(id)](sdk::Client & client) { client.call("cancel_download", argument); });
}

void ModelStore::remove(const QString & id) {
    post([argument = model_argument(id)](sdk::Client & client) { client.call("remove", argument); });
}

void ModelStore::run() {
    std::optional<sdk::Client> client;
    for (;;) {
        Command command;
        Snapshot snapshot;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stopping_ || !commands_.empty(); });
            if (stopping_) return;
            command = std::move(commands_.front().command);
            snapshot.started = commands_.front().started;
            commands_.pop_front();
            if (!command) refresh_waiting_ = false;
        }
        QString command_error;
        QString error;
        try {
            if (!client) {
                sdk::ConnectOptions options;
                options.client_name = "reader-models";
                client.emplace(options);
            }
            if (command) {
                try {
                    command(*client);
                } catch (const sdk::Error & e) {
                    // The service said no; it is still there to say how things stand.
                    command_error = QString::fromUtf8(e.what());
                    snapshot.started.clear();
                }
            }
            QHash<QString, QJsonObject> downloads;
            for (const QJsonValue & value : object_of(client->call("downloads")).value(QLatin1String("downloads")).toArray()) {
                const QJsonObject download = value.toObject();
                downloads.insert(download.value(QLatin1String("model")).toString(), download);
            }
            for (const QJsonValue & value : object_of(client->call("models")).value(QLatin1String("models")).toArray()) {
                const QJsonObject model = value.toObject();
                const QJsonObject license = model.value(QLatin1String("license")).toObject();
                ModelEntry entry;
                entry.id = model.value(QLatin1String("id")).toString();
                entry.name = model.value(QLatin1String("name")).toString();
                if (entry.name.isEmpty()) entry.name = entry.id;
                entry.description = model.value(QLatin1String("description")).toString();
                entry.license = license.value(QLatin1String("spdx")).toString();
                entry.license_url = license.value(QLatin1String("url")).toString();
                entry.license_notes = license.value(QLatin1String("notes")).toString();
                entry.commercial_use = license.value(QLatin1String("commercial_use")).toString();
                entry.source = model.value(QLatin1String("source")).toString();
                for (const QJsonValue & language : model.value(QLatin1String("languages")).toArray()) {
                    entry.languages.append(language.toString());
                }
                entry.voices = model.value(QLatin1String("voice_count")).toInt();
                entry.bytes = bytes_of(model.value(QLatin1String("download_bytes")));
                entry.installed = model.value(QLatin1String("installed")).toBool();
                entry.loaded = model.value(QLatin1String("loaded")).toBool();
                entry.is_default = model.value(QLatin1String("default")).toBool();
                entry.verified = model.value(QLatin1String("verified")).toBool();
                if (const auto download = downloads.constFind(entry.id); download != downloads.constEnd()) {
                    entry.download = download->value(QLatin1String("state")).toString();
                    entry.bytes_done = bytes_of(download->value(QLatin1String("bytes_done")));
                    entry.bytes_total = bytes_of(download->value(QLatin1String("bytes_total")));
                    entry.bytes_per_second = download->value(QLatin1String("bytes_per_second")).toDouble();
                    entry.download_error = download->value(QLatin1String("error")).toObject().value(QLatin1String("message")).toString();
                }
                snapshot.models.append(entry);
            }
            const QJsonObject status = object_of(client->call("status"));
            snapshot.folder = QDir::toNativeSeparators(status.value(QLatin1String("model_dirs")).toArray().at(0).toString());
        } catch (const std::exception & e) {
            error = QString::fromUtf8(e.what());
            client.reset();  // connected again the next time
        }
        QMetaObject::invokeMethod(
            this, [this, snapshot, command_error, error] { apply(snapshot, command_error, error); }, Qt::QueuedConnection);
    }
}

void ModelStore::apply(const Snapshot & snapshot, const QString & command_error, const QString & error) {
    if (!error.isEmpty()) {
        // Not asked again and again while the service cannot be reached.
        poll_.stop();
        emit failed(error);
        return;
    }
    if (!command_error.isEmpty()) emit failed(command_error);

    QSet<QString> installed_before;
    for (const ModelEntry & model : models_) {
        if (model.installed) installed_before.insert(model.id);
    }
    QSet<QString> installed_now;
    for (const ModelEntry & model : snapshot.models) {
        if (model.installed) installed_now.insert(model.id);
    }
    const bool was_loaded = loaded_;
    models_ = snapshot.models;
    folder_ = snapshot.folder;
    loaded_ = true;

    if (downloading()) {
        if (!poll_.isActive()) poll_.start();
    } else {
        poll_.stop();
    }
    emit changed();
    if (was_loaded && installed_now != installed_before) emit installedChanged();
    // The end of a download is announced once: of one that was asked for here, even when it
    // ended before it was ever seen running, and of one that somebody else started.
    if (!snapshot.started.isEmpty()) watched_.insert(snapshot.started);
    const QList<ModelEntry> models = models_;  // what is connected to the signal may ask again
    for (const ModelEntry & model : models) {
        if (model.downloading()) {
            watched_.insert(model.id);
        } else if (watched_.remove(model.id) &&
                   (model.download == QLatin1String("done") || model.download == QLatin1String("failed"))) {
            emit downloadEnded(model.id, model.name, model.installed, model.download_error);
        }
    }
}

const ModelEntry * ModelStore::find(const QString & id) const {
    for (const ModelEntry & model : models_) {
        if (model.id == id) return &model;
    }
    return nullptr;
}

const ModelEntry * ModelStore::defaultModel() const {
    for (const ModelEntry & model : models_) {
        if (model.is_default) return &model;
    }
    return models_.isEmpty() ? nullptr : &models_.first();
}

bool ModelStore::downloading() const {
    for (const ModelEntry & model : models_) {
        if (model.downloading()) return true;
    }
    return false;
}

}  // namespace utts::reader
