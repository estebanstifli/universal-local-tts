// Choosing a voice among many: a window with a search box and the voices grouped by language,
// and the button that shows the chosen voice and opens that window.
#pragma once

#include <QDialog>
#include <QPushButton>

class QLineEdit;
class QTreeWidget;
class QTreeWidgetItem;

namespace utts::reader {

class VoiceCatalog;

class VoicePicker : public QDialog {
    Q_OBJECT

public:
    VoicePicker(const VoiceCatalog & voices, const QString & current, QWidget * parent = nullptr);
    // The id of the chosen voice; "" is the default voice of the service.
    QString chosen() const;
    // Shows the button that asks for a voice to be heard before it is chosen.
    void offerListening();

signals:
    // "Listen" was pressed with this voice selected.
    void listenRequested(const QString & voice);

private:
    void fill();
    void selectionChanged();
    // The id of the voice on a row, or nothing when the row is a language.
    static bool isVoice(const QTreeWidgetItem * item);

    const VoiceCatalog & voices_;
    QString current_;
    QLineEdit * filter_ = nullptr;
    QTreeWidget * tree_ = nullptr;
    QPushButton * listen_ = nullptr;
    QPushButton * ok_ = nullptr;
};

// The chosen voice, on a button that opens the window above. It takes the place of a list that
// would have hundreds of rows when several models are installed.
class VoiceButton : public QPushButton {
    Q_OBJECT

public:
    explicit VoiceButton(const VoiceCatalog & voices, QWidget * parent = nullptr);
    QString voice() const { return voice_; }
    // Shows that voice, without saying that the user chose it.
    void setVoice(const QString & voice);

signals:
    // The user chose a voice in the window.
    void voiceChosen(const QString & voice);
    // The user asked to hear a voice while choosing.
    void listenRequested(const QString & voice);

private:
    void choose();
    void sync();

    const VoiceCatalog & voices_;
    QString voice_;
};

}  // namespace utts::reader
