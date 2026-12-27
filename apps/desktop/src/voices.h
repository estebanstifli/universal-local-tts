// The voices the service offers, fetched in the background because asking may start the service.
#pragma once

#include <QList>
#include <QObject>
#include <QString>

#include <thread>

class QComboBox;

namespace utts::reader {

struct VoiceInfo {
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
    // The voices come from more than one model.
    bool severalModels() const;
    // What to call a voice in the interface: "Dora - Spanish (Spain)", or "Default voice" for "".
    QString displayName(const QString & id) const;

    // Fills a combo box with the voices; the item data is the voice id, "" for the default.
    void fill(QComboBox * combo, const QString & current) const;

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
