#include "voices.h"

#include <QComboBox>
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
        QString error;
        try {
            sdk::ConnectOptions options;
            options.client_name = "reader";
            sdk::Client client(options);
            for (const sdk::Voice & voice : client.voices()) {
                if (!voice.installed) continue;
                voices.append(VoiceInfo{QString::fromStdString(voice.id), QString::fromStdString(voice.model),
                                        QString::fromStdString(voice.name), QString::fromStdString(voice.language),
                                        QString::fromStdString(voice.gender), voice.is_default});
            }
        } catch (const std::exception & e) {
            error = QString::fromUtf8(e.what());
        }
        std::sort(voices.begin(), voices.end(), [](const VoiceInfo & a, const VoiceInfo & b) {
            const int by_language = languageName(a.language).localeAwareCompare(languageName(b.language));
            return by_language != 0 ? by_language < 0 : a.name.localeAwareCompare(b.name) < 0;
        });
        QMetaObject::invokeMethod(
            this,
            [this, voices, error] {
                refreshing_ = false;
                if (!error.isEmpty()) {
                    emit failed(error);
                    return;
                }
                voices_ = voices;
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
    return nullptr;
}

QString VoiceCatalog::displayName(const QString & id) const {
    if (id.isEmpty()) return tr("Default voice");
    const VoiceInfo * const voice = find(id);
    if (!voice) return id;
    return tr("%1 - %2").arg(voice->name, languageName(voice->language));
}

void VoiceCatalog::fill(QComboBox * combo, const QString & current) const {
    const QSignalBlocker blocker(combo);
    combo->clear();
    combo->addItem(tr("Default voice"), QString());
    for (const VoiceInfo & voice : voices_) {
        combo->addItem(tr("%1 - %2").arg(languageName(voice.language), voice.name), voice.id);
    }
    int index = combo->findData(current);
    if (index < 0 && !current.isEmpty()) {
        // A voice the service no longer lists, or has not listed yet: keep the choice visible.
        combo->addItem(current, current);
        index = combo->count() - 1;
    }
    combo->setCurrentIndex(std::max(index, 0));
}

}  // namespace utts::reader
