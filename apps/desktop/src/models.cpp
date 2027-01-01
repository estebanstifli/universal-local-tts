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
#include <utility>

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

QStringList strings_of(const QJsonValue & value) {
    QStringList list;
    for (const QJsonValue & item : value.toArray()) list.append(item.toString());
    return list;
}

// What the service says about its settings, about the computer and about its memory.
EngineSettings settings_of(const QJsonObject & config, const QJsonObject & devices, const QJsonObject & memory) {
    EngineSettings settings;
    settings.default_model = config.value(QLatin1String("default_model")).toString();
    settings.backend = config.value(QLatin1String("backend")).toString();
    settings.device = config.value(QLatin1String("device")).toInt();
    settings.threads = config.value(QLatin1String("threads")).toInt();
    settings.effective_threads = config.value(QLatin1String("effective_threads")).toInt();
    settings.max_loaded_models = config.value(QLatin1String("max_loaded_models")).toInt();
    settings.idle_unload_seconds = config.value(QLatin1String("idle_unload_seconds")).toInt();
    settings.min_free_memory_mb = config.value(QLatin1String("min_free_memory_mb")).toInt();
    settings.backends = strings_of(config.value(QLatin1String("backends")));
    settings.engine_backends = strings_of(config.value(QLatin1String("engine_backends")));
    settings.file = QDir::toNativeSeparators(config.value(QLatin1String("file")).toString());

    const QJsonObject engine = devices.value(QLatin1String("engine")).toObject();
    settings.lists_cards = engine.contains(QLatin1String("devices"));
    for (const QJsonValue & value : engine.value(QLatin1String("devices")).toArray()) {
        const QJsonObject device = value.toObject();
        EngineCard card;
        card.backend = device.value(QLatin1String("backend")).toString();
        card.index = device.value(QLatin1String("index")).toInt();
        card.name = device.value(QLatin1String("name")).toString();
        card.shares_memory = device.value(QLatin1String("kind")).toString() == QLatin1String("igpu");
        card.memory_mb = bytes_of(device.value(QLatin1String("memory_mb")));
        settings.cards.append(card);
    }
    settings.cores = devices.value(QLatin1String("cpu")).toObject().value(QLatin1String("physical_cores")).toInt();
    for (const QJsonValue & value : devices.value(QLatin1String("gpus")).toArray()) {
        const QJsonObject gpu = value.toObject();
        const quint64 dedicated_mb = bytes_of(gpu.value(QLatin1String("dedicated_memory_mb")));
        const QString name = gpu.value(QLatin1String("name")).toString();
        settings.gpus.append(dedicated_mb > 0 ? QStringLiteral("%1 (%2)").arg(name, dataSize(dedicated_mb * 1024 * 1024)) : name);
    }
    for (const QJsonValue & value : devices.value(QLatin1String("in_use")).toArray()) {
        const QJsonObject model = value.toObject();
        settings.in_use.append({model.value(QLatin1String("model")).toString(), model.value(QLatin1String("backend")).toString()});
    }
    const QJsonObject system = memory.value(QLatin1String("system")).toObject();
    settings.memory_mb = bytes_of(system.value(QLatin1String("total_mb")));
    settings.memory_free_mb = bytes_of(system.value(QLatin1String("available_mb")));
    settings.service_memory_mb = bytes_of(memory.value(QLatin1String("process")).toObject().value(QLatin1String("resident_mb")));
    return settings;
}

// What the service says of its check of the computer.
ComputerCheck check_of(const QJsonObject & answer) {
    ComputerCheck check;
    check.state = answer.value(QLatin1String("state")).toString();
    check.error = answer.value(QLatin1String("error")).toString();
    check.model = answer.value(QLatin1String("model")).toString();
    check.step = answer.value(QLatin1String("step")).toInt();
    check.steps = answer.value(QLatin1String("steps")).toInt();
    check.trying = answer.value(QLatin1String("running")).toObject().value(QLatin1String("label")).toString();
    for (const QJsonValue & value : answer.value(QLatin1String("results")).toArray()) {
        const QJsonObject result = value.toObject();
        ComputerCheck::Row row;
        row.label = result.value(QLatin1String("label")).toString();
        row.ok = result.value(QLatin1String("ok")).toBool();
        row.error = result.value(QLatin1String("error")).toString();
        row.rtf = result.value(QLatin1String("rtf")).toDouble();
        row.fastest = result.value(QLatin1String("fastest")).toBool();
        row.current = result.value(QLatin1String("current")).toBool();
        check.rows.append(row);
    }
    check.recommended = answer.value(QLatin1String("recommended")).toObject();
    check.in_use = answer.value(QLatin1String("in_use")).toBool();
    check.verdict = answer.value(QLatin1String("verdict")).toString();
    check.report = answer.value(QLatin1String("report")).toString();
    return check;
}

}  // namespace

// The same choice the service makes (choose_target in the core), so that the window can say
// what a setting comes to before it is applied.
const EngineCard * EngineSettings::largestCard(const QString & of_backend) const {
    const EngineCard * best = nullptr;
    for (const EngineCard & card : cards) {
        if (card.shares_memory) continue;
        if (!of_backend.isEmpty() && card.backend != of_backend) continue;
        if (!best || card.memory_mb > best->memory_mb) best = &card;
    }
    return best;
}

QString dataSize(quint64 bytes) { return QLocale().formattedDataSize(static_cast<qint64>(bytes), 0, QLocale::DataSizeSIFormat); }

ModelStore::ModelStore(QObject * parent) : QObject(parent) {
    poll_.setInterval(kPollMs);
    connect(&poll_, &QTimer::timeout, this, [this] { post({}, QString(), false); });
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

void ModelStore::post(Command command, const QString & started, bool everything, Kind kind) {
    if (!command) kind = Kind::Refresh;
    {
        std::lock_guard lock(mutex_);
        if (everything) everything_wanted_ = true;
        if (!command) {
            // The answer to any command carries the state of everything: one refresh is enough.
            if (refresh_waiting_) return;
            refresh_waiting_ = true;
        }
        commands_.push_back(Task{std::move(command), started, kind});
    }
    wake_.notify_one();
}

void ModelStore::refresh() { post({}); }

void ModelStore::download(const QString & id) {
    post([argument = model_argument(id)](sdk::Client & client, Snapshot &) { client.call("download", argument); }, id);
}

void ModelStore::cancel(const QString & id) {
    post([argument = model_argument(id)](sdk::Client & client, Snapshot &) { client.call("cancel_download", argument); });
}

void ModelStore::remove(const QString & id) {
    post([argument = model_argument(id)](sdk::Client & client, Snapshot &) { client.call("remove", argument); });
}

void ModelStore::prepare(const QString & id) {
    post([argument = model_argument(id)](sdk::Client & client, Snapshot &) { client.call("prepare", argument); });
}

void ModelStore::changeSettings(const QJsonObject & changes) {
    if (changes.isEmpty()) return;
    post([argument = QJsonDocument(changes).toJson(QJsonDocument::Compact).toStdString()](sdk::Client & client, Snapshot &) {
        client.call("set_config", argument);
    }, QString(), true, Kind::Settings);
}

void ModelStore::moveFolder(const QString & folder) {
    if (folder.isEmpty() || moving_) return;
    const QJsonObject change{{QStringLiteral("models_dir"), QDir::toNativeSeparators(QDir(folder).absolutePath())}};
    moving_ = true;
    post([argument = QJsonDocument(change).toJson(QJsonDocument::Compact).toStdString()](sdk::Client & client, Snapshot & snapshot) {
        const QJsonObject moved = object_of(client.call("set_config", argument)).value(QLatin1String("models_moved")).toObject();
        snapshot.move.changed = moved.value(QLatin1String("changed")).toBool();
        snapshot.move.from = QDir::toNativeSeparators(moved.value(QLatin1String("from")).toString());
        snapshot.move.to = QDir::toNativeSeparators(moved.value(QLatin1String("to")).toString());
        snapshot.move.moved = strings_of(moved.value(QLatin1String("moved")));
        for (const QJsonValue & value : moved.value(QLatin1String("left")).toArray()) {
            const QJsonObject left = value.toObject();
            snapshot.move.left.append({left.value(QLatin1String("model")).toString(), left.value(QLatin1String("reason")).toString()});
        }
        snapshot.move.bytes = bytes_of(moved.value(QLatin1String("bytes")));
    }, QString(), true, Kind::Folder);
    emit changed();
}

void ModelStore::checkComputer(const QString & voice) {
    QJsonObject argument;
    if (!voice.isEmpty()) argument.insert(QStringLiteral("voice"), voice);
    post([argument = QJsonDocument(argument).toJson(QJsonDocument::Compact).toStdString()](sdk::Client & client, Snapshot &) {
        client.call("check", argument);
    }, QString(), true, Kind::Check);
}

void ModelStore::cancelCheck() {
    post([](sdk::Client & client, Snapshot &) { client.call("cancel_check", "{}"); }, QString(), true, Kind::Check);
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
            snapshot.kind = commands_.front().kind;
            commands_.pop_front();
            if (!command) refresh_waiting_ = false;
            snapshot.has_settings = std::exchange(everything_wanted_, false);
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
                    command(*client, snapshot);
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
                entry.built_in = model.value(QLatin1String("built_in")).toBool();
                entry.loaded = model.value(QLatin1String("loaded")).toBool();
                entry.is_default = model.value(QLatin1String("default")).toBool();
                entry.verified = model.value(QLatin1String("verified")).toBool();
                entry.clones = model.value(QLatin1String("capabilities")).toObject().value(QLatin1String("voice_cloning")).toBool();
                const QJsonObject preparation = model.value(QLatin1String("preparation")).toObject();
                entry.prepared = preparation.value(QLatin1String("state")).toString();
                entry.prepare_error = preparation.value(QLatin1String("error")).toString();
                entry.prepare_backend = preparation.value(QLatin1String("backend")).toString();
                if (entry.prepared == QLatin1String("ready")) {
                    entry.own_voices = !preparation.value(QLatin1String("own_voices")).toString().isEmpty();
                    entry.recorded_voices = preparation.value(QLatin1String("recorded_voices")).toBool();
                    entry.cut_short = preparation.value(QLatin1String("cut_short")).toBool();
                }
                if (const auto download = downloads.constFind(entry.id); download != downloads.constEnd()) {
                    entry.download = download->value(QLatin1String("state")).toString();
                    entry.bytes_done = bytes_of(download->value(QLatin1String("bytes_done")));
                    entry.bytes_total = bytes_of(download->value(QLatin1String("bytes_total")));
                    entry.bytes_per_second = download->value(QLatin1String("bytes_per_second")).toDouble();
                    entry.download_error = download->value(QLatin1String("error")).toObject().value(QLatin1String("message")).toString();
                }
                snapshot.models.append(entry);
            }
            try {
                snapshot.check = check_of(object_of(client->call("check_status", "{}")));
            } catch (const sdk::Error & e) {
                // A service from before there was a check: it has no state to tell.
                if (e.status() != UTTS_NOT_FOUND) throw;
            }
            const QJsonObject status = object_of(client->call("status"));
            snapshot.folder = QDir::toNativeSeparators(status.value(QLatin1String("model_dirs")).toArray().at(0).toString());
            if (snapshot.has_settings) {
                try {
                    snapshot.settings = settings_of(object_of(client->call("config")), object_of(client->call("devices")),
                                                    object_of(client->call("memory")));
                } catch (const sdk::Error & e) {
                    // A service from before these settings could be asked for: it still has
                    // models to show.
                    if (e.status() != UTTS_NOT_FOUND) throw;
                    snapshot.has_settings = false;
                    snapshot.settings_unsupported = true;
                }
            }
        } catch (const std::exception & e) {
            error = QString::fromUtf8(e.what());
            client.reset();  // connected again the next time
            std::lock_guard lock(mutex_);
            if (snapshot.has_settings) everything_wanted_ = true;  // still owed
        }
        QMetaObject::invokeMethod(
            this, [this, snapshot, command_error, error] { apply(snapshot, command_error, error); }, Qt::QueuedConnection);
    }
}

void ModelStore::apply(const Snapshot & snapshot, const QString & command_error, const QString & error) {
    const bool folder_answer = snapshot.kind == Kind::Folder;
    if (folder_answer) moving_ = false;
    if (!error.isEmpty()) {
        // Not asked again and again while the service cannot be reached.
        poll_.stop();
        if (folder_answer) {
            // Whether the models moved is not known: the service has to be asked again.
            emit folderRefused(error);
            emit changed();
        }
        emit failed(error);
        return;
    }
    if (!command_error.isEmpty()) {
        if (snapshot.kind == Kind::Settings) {
            emit settingsRefused(command_error);
        } else if (snapshot.kind == Kind::Check) {
            emit checkRefused(command_error);
        } else if (folder_answer) {
            emit folderRefused(command_error);
        } else {
            emit failed(command_error);
        }
    }

    // The models that are installed, with how many voices each has: what a model can speak with
    // is found out a moment after its download ends.
    const auto with_voices = [](const ModelEntry & model) { return model.id + QLatin1Char('/') + QString::number(model.voices); };
    QSet<QString> installed_before;
    for (const ModelEntry & model : models_) {
        if (model.installed) installed_before.insert(with_voices(model));
    }
    QSet<QString> installed_now;
    for (const ModelEntry & model : snapshot.models) {
        if (model.installed) installed_now.insert(with_voices(model));
    }
    const bool was_loaded = loaded_;
    const QString default_before = settings_.default_model;
    models_ = snapshot.models;
    folder_ = snapshot.folder;
    check_ = snapshot.check;
    if (snapshot.has_settings) {
        settings_ = snapshot.settings;
        has_settings_ = true;
        settings_unsupported_ = false;
    } else if (snapshot.settings_unsupported) {
        has_settings_ = false;
        settings_unsupported_ = true;
    }
    loaded_ = true;

    if (downloading() || preparing() || check_.running()) {
        if (!poll_.isActive()) poll_.start();
    } else {
        poll_.stop();
    }
    emit changed();
    if (folder_answer && command_error.isEmpty()) emit folderMoved(snapshot.move);
    if (was_loaded && installed_now != installed_before) emit installedChanged();
    if (was_loaded && !default_before.isEmpty() && settings_.default_model != default_before) emit defaultModelChanged();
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

bool ModelStore::preparing() const {
    for (const ModelEntry & model : models_) {
        if (model.preparing()) return true;
    }
    return false;
}

}  // namespace utts::reader
