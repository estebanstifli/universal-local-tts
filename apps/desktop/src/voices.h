// The voices the service offers, fetched in the background because asking may start the service.
#pragma once

#include <QList>
#include <QObject>
#include <QString>

#include <thread>

namespace utts::reader {

struct VoiceInfo {
    // What the service is asked for. The id the model gives the voice, or "model/id" when
    // another installed model has a voice of that id: the service takes both.
    QString id;
    QString model;
    QString name;
    QString language;  // BCP 47
    QString gender;
    bool is_default = false;
};

// What the service is missing when it has no model to speak with: its default model, and where
// it looks for models.
struct MissingModel {
    QString name;       // as the catalog calls it
    QString license;    // SPDX identifier
    quint64 bytes = 0;  // size of the download
    QString folder;
};

// "Spanish (Spain)" for "es-ES"; the tag itself when the system does not know it.
QString languageName(const QString & tag);

class VoiceCatalog : public QObject {
    Q_OBJECT

public:
    explicit VoiceCatalog(QObject * parent = nullptr);
    ~VoiceCatalog() override;

    // Asks the service again, after telling it to look into its models folder again: a model
    // installed while everything was running shows up. changed() follows, or failed().
    void refresh();
    bool loaded() const { return loaded_; }
    // The service answered and has no model installed: nothing can be read yet.
    bool modelMissing() const { return loaded_ && model_missing_; }
    const MissingModel & missingModel() const { return missing_; }
    // Installed voices, ordered by language and name.
    const QList<VoiceInfo> & voices() const { return voices_; }
    const VoiceInfo * find(const QString & id) const;
    // What to ask the service for to get the voice a model calls `voice`: the id of that voice
    // in the list, or "model/voice" for one that is not listed (yet).
    QString idOf(const QString & model, const QString & voice) const;
    // The voices come from more than one model.
    bool severalModels() const;
    // What to call a voice in the interface: "Dora - Spanish (Spain)", or "Default voice" for "".
    QString displayName(const QString & id) const;

signals:
    void changed();
    void failed(const QString & message);

private:
    QList<VoiceInfo> voices_;
    MissingModel missing_;
    bool model_missing_ = false;
    bool loaded_ = false;
    bool refreshing_ = false;
    std::thread worker_;
};

}  // namespace utts::reader
