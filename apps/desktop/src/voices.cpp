#include "voices.h"

#include <QDir>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QMetaObject>

#include <algorithm>

#include "utts.hpp"

namespace utts::reader {

QString languageName(const QString & tag) {
    const QLocale locale(tag);
    if (locale.language() == QLocale::C) return tag;
    QString name = QLocale::languageToString(locale.language());
    if (tag.contains(QLatin1Char('-')) || tag.contains(QLatin1Char('_'))) {
        name += QStringLiteral(" (") + QLocale::territoryToString(locale.territory()) + QLatin1Char(')');
    }
    return name;
}

VoiceCatalog::VoiceCatalog(QObject * parent) : QObject(parent) {}

VoiceCatalog::~VoiceCatalog() {
    if (worker_.joinable()) worker_.join();
}

void VoiceCatalog::refresh() {
    if (refreshing_) return;
    refreshing_ = true;
    if (worker_.joinable()) worker_.join();
    worker_ = std::thread([this] {
        QList<VoiceInfo> voices;
        MissingModel missing;
        bool model_missing = false;
        QString error;
        try {
            sdk::ConnectOptions options;
            options.client_name = "reader";
            sdk::Client client(options);
            // The service knows what was installed when it last looked.
            client.call("refresh");
            model_missing = true;
            for (const sdk::Model & model : client.models()) {
                // The voices of the system are always there, and are not what the reader is for:
                // without a model of its own it still says how to get one.
                if (model.installed && model.family != "system_voices") model_missing = false;
                if (model.is_default) {
                    missing.name = QString::fromStdString(model.name);
                    missing.license = QString::fromStdString(model.license);
                    missing.bytes = model.download_bytes;
                }
            }
            if (model_missing) {
                const QJsonObject status = QJsonDocument::fromJson(QByteArray::fromStdString(client.call("status"))).object();
                missing.folder = QDir::toNativeSeparators(status.value(QLatin1String("model_dirs")).toArray().at(0).toString());
            }
            for (const sdk::Voice & voice : client.voices()) {
                if (!voice.installed) continue;
                voices.append(VoiceInfo{QString::fromStdString(voice.id), QString::fromStdString(voice.model),
                                        QString::fromStdString(voice.name), QString::fromStdString(voice.language),
                                        QString::fromStdString(voice.gender), voice.is_default});
            }
        } catch (const std::exception & e) {
            error = QString::fromUtf8(e.what());
        }
        // The same id in two models (a recorded voice, in every model that clones) would be one
        // voice to the service: each is asked for with its model.
        QHash<QString, int> times;
        for (const VoiceInfo & voice : voices) ++times[voice.id];
        for (VoiceInfo & voice : voices) {
            if (times.value(voice.id) > 1) voice.id = voice.model + QLatin1Char('/') + voice.id;
        }
        std::sort(voices.begin(), voices.end(), [](const VoiceInfo & a, const VoiceInfo & b) {
            const int by_language = languageName(a.language).localeAwareCompare(languageName(b.language));
            if (by_language != 0) return by_language < 0;
            const int by_name = a.name.localeAwareCompare(b.name);
            return by_name != 0 ? by_name < 0 : a.model < b.model;
        });
        QMetaObject::invokeMethod(
            this,
            [this, voices, missing, model_missing, error] {
                refreshing_ = false;
                if (!error.isEmpty()) {
                    emit failed(error);
                    return;
                }
                voices_ = voices;
                missing_ = missing;
                model_missing_ = model_missing;
                loaded_ = true;
                emit changed();
            },
            Qt::QueuedConnection);
    });
}

const VoiceInfo * VoiceCatalog::find(const QString & id) const {
    for (const VoiceInfo & voice : voices_) {
        if (voice.id == id) return &voice;
    }
    // A voice chosen when one model had it, and now one of several: the service still reads
    // with the first model that has it, and the name of that one is shown.
    if (id.isEmpty() || id.contains(QLatin1Char('/'))) return nullptr;
    const QString ending = QLatin1Char('/') + id;
    for (const VoiceInfo & voice : voices_) {
        if (voice.id.endsWith(ending) && voice.id == voice.model + ending) return &voice;
    }
    return nullptr;
}

QString VoiceCatalog::idOf(const QString & model, const QString & voice) const {
    const QString pinned = model + QLatin1Char('/') + voice;
    for (const VoiceInfo & listed : voices_) {
        if (listed.model == model && (listed.id == voice || listed.id == pinned)) return listed.id;
    }
    return pinned;
}

QString VoiceCatalog::displayName(const QString & id) const {
    if (id.isEmpty()) return tr("Default voice");
    const VoiceInfo * const voice = find(id);
    if (!voice) return id;
    const QString name = tr("%1 - %2").arg(voice->name, languageName(voice->language));
    return severalModels() ? tr("%1 (%2)").arg(name, voice->model) : name;
}

bool VoiceCatalog::severalModels() const {
    for (const VoiceInfo & voice : voices_) {
        if (voice.model != voices_.first().model) return true;
    }
    return false;
}

}  // namespace utts::reader
