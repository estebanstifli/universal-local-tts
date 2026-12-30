// The models the service can speak with: what each one is, downloading it and deleting it.
#pragma once

#include <QDialog>

#include <functional>

class QLabel;
class QLineEdit;
class QListWidget;
class QProgressBar;
class QPushButton;

namespace utts::reader {

class ModelStore;
struct ModelEntry;

class ModelsDialog : public QDialog {
    Q_OBJECT

public:
    explicit ModelsDialog(ModelStore & store, QWidget * parent = nullptr);

    // Selects a model, the default one for "", and asks whether to download it, as the Download
    // button does. When the models are not known yet, that happens as soon as they are.
    void offerDownload(const QString & id = QString());
    QString selectedId() const;
    void select(const QString & id);

    // Asks the user to agree to something that downloads or deletes; `action` names the button
    // that agrees. Replaced by the tests, which cannot answer a message box.
    using Confirm = std::function<bool(const QString & title, const QString & text, const QString & action)>;
    void setConfirm(Confirm confirm) { confirm_ = std::move(confirm); }
    // Asks the user for the folder the models are to be in, starting at `current`; empty when
    // they chose none. Replaced by the tests, which cannot answer a folder dialog either.
    using ChooseFolder = std::function<QString(const QString & current)>;
    void setChooseFolder(ChooseFolder choose) { choose_folder_ = std::move(choose); }

    // What the list says about a model, e.g. "Installed" or "Downloading, 45 %".
    static QString stateText(const ModelEntry & model);
    // What the catalog says about using the model commercially, as a line of text.
    static QString commercialUse(const ModelEntry & model);
    // Whether a model speaks with the voice of a recording, and the words the search box finds
    // such models by.
    static bool speaksWithRecordings(const ModelEntry & model);
    static QString recordedVoicePhrase();
    // Lists only the models that speak with the voice of a recording.
    void showRecordedVoiceModels();

private:
    void reload();
    void showSelected();
    void askDownload();
    void askRemove();
    void askFolder();
    void say(const QString & message);

    ModelStore & store_;
    Confirm confirm_;
    ChooseFolder choose_folder_;
    QString pending_offer_;
    bool offer_pending_ = false;
    QListWidget * list_ = nullptr;
    QLineEdit * search_ = nullptr;
    QLabel * title_ = nullptr;
    QLabel * details_ = nullptr;
    QLabel * progress_text_ = nullptr;
    QProgressBar * progress_ = nullptr;
    QLabel * problem_ = nullptr;
    QLabel * folder_ = nullptr;
    QPushButton * download_ = nullptr;
    QPushButton * cancel_ = nullptr;
    QPushButton * remove_ = nullptr;
    QPushButton * prepare_ = nullptr;
    QPushButton * refresh_ = nullptr;
    QPushButton * change_folder_ = nullptr;
};

}  // namespace utts::reader
