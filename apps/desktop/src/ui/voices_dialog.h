// The recorded voices: the recordings that the models which clone a voice speak with. One window
// lists them, plays them and deletes them; another records a voice at the microphone, or takes a
// recording the person has, and asks what the law asks before a voice is copied.
#pragma once

#include <QDialog>

#include <functional>
#include <memory>

#include "../recordings.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QTimer;

namespace utts::reader {

class VoiceCatalog;
class WaveformView;

// What the program says about speech made by a machine and about copying a voice: the words of
// the window that Help opens, and of the notes in the windows below. Rich text.
QString artificialSpeechNotice();

// A microphone, as the window that records sees one. The real one is the default input device
// of the computer; the tests put another in its place.
class Microphone {
public:
    virtual ~Microphone() = default;
    // Throws std::exception when nothing can be recorded.
    virtual void start(int sample_rate, double max_seconds) = 0;
    virtual std::vector<std::int16_t> stop() = 0;
    virtual double seconds() const = 0;
    virtual bool full() const = 0;
    virtual float level() const = 0;  // 0 to 1
};
std::unique_ptr<Microphone> defaultMicrophone();

class AddVoiceDialog : public QDialog {
    Q_OBJECT

public:
    enum class Source { Microphone, File };
    // `languages` are BCP 47 tags to offer besides the usual ones; `taken` says whether a voice
    // of the user's has that id already, and `reserved` whether one that came with the program has.
    AddVoiceDialog(Source source, const QStringList & languages, QWidget * parent = nullptr);

    void setMicrophone(std::unique_ptr<Microphone> microphone);
    void setTaken(std::function<bool(const QString & id)> taken) { taken_ = std::move(taken); }
    void setReserved(std::function<bool(const QString & id)> reserved) { reserved_ = std::move(reserved); }
    // Asks for the file of a recording; empty when the person chose none. Replaced by the tests,
    // which cannot answer a file dialog.
    void setChooseFile(std::function<QString()> choose) { choose_file_ = std::move(choose); }

    // Starts and stops the recording, as its button does.
    void toggleRecording();
    bool recording() const { return recording_; }
    // Takes a file as the recording, as "Browse..." does once a file is chosen.
    void useFile(const QString & path);

    // What to add, once the window was accepted: of the recording, the part inside the box that
    // the person may have moved over its sound.
    NewRecording recording_result() const;

    // The rate voices are recorded at: that of the recordings the program ships, which every
    // model tried so far has read.
    static constexpr int kSampleRate = 24000;

private:
    void sync();
    // Takes a recording that was examined: draws it, with the part where the voice is chosen.
    void setClip(Clip clip, const ClipCheck & check, const QString & described);
    void dropClip(const QString & why);
    bool hasClip() const;
    void selectionChanged();
    void tick();
    void languageChanged();
    void finishRecording();
    QString language() const;

    Source source_;
    std::unique_ptr<Microphone> microphone_;
    std::function<bool(const QString &)> taken_;
    std::function<bool(const QString &)> reserved_;
    std::function<QString()> choose_file_;
    ClipPlayer player_;
    ClipRange found_;  // where the voice was found in the recording: what "Trim to the voice" goes back to
    bool recording_ = false;
    QString script_;  // the script last put in the box, to tell whether the person changed it
    QTimer * meter_timer_ = nullptr;

    QLineEdit * name_ = nullptr;
    QComboBox * language_ = nullptr;
    QComboBox * gender_ = nullptr;
    QPlainTextEdit * text_ = nullptr;
    QPushButton * record_ = nullptr;
    QPushButton * browse_ = nullptr;
    QPushButton * listen_ = nullptr;
    QProgressBar * meter_ = nullptr;
    QLabel * time_ = nullptr;
    WaveformView * wave_ = nullptr;
    QLabel * kept_ = nullptr;
    QPushButton * trim_ = nullptr;
    QLabel * state_ = nullptr;
    QLabel * name_note_ = nullptr;
    QCheckBox * consent_ = nullptr;
    QPushButton * save_ = nullptr;
};

class VoicesDialog : public QDialog {
    Q_OBJECT

public:
    VoicesDialog(Recordings & recordings, const VoiceCatalog & voices, QWidget * parent = nullptr);

    QString selectedId() const;
    void select(const QString & id);

    // Asks the user to agree to a deletion; `action` names the button that agrees. Replaced by
    // the tests, which cannot answer a message box.
    using Confirm = std::function<bool(const QString & title, const QString & text, const QString & action)>;
    void setConfirm(Confirm confirm) { confirm_ = std::move(confirm); }
    // Shows the window that adds a voice and returns what it made, or nothing. Replaced by the
    // tests, which cannot work a modal window.
    using Ask = std::function<bool(AddVoiceDialog::Source source, NewRecording & recording)>;
    void setAsk(Ask ask) { ask_ = std::move(ask); }

    // As the buttons do.
    void addVoice(AddVoiceDialog::Source source);
    void removeSelected();

signals:
    // "Read with it": this voice of that model is to become the reader's, and to be heard
    // saying a sentence in its language.
    void useRequested(const QString & model, const QString & voice, const QString & language);
    // The window of the models is asked for, to find one that speaks with recordings.
    void modelsRequested();
    // The window that says what the law asks.
    void noticeRequested();

private:
    void reload();
    void showSelected();
    void listen();
    void say(const QString & message);

    Recordings & recordings_;
    const VoiceCatalog & voices_;
    Confirm confirm_;
    Ask ask_;
    ClipPlayer player_;
    QString pending_selection_;

    QListWidget * list_ = nullptr;
    QLabel * title_ = nullptr;
    QLabel * details_ = nullptr;
    QLabel * problem_ = nullptr;
    QLabel * folder_ = nullptr;
    QWidget * no_model_ = nullptr;
    QPushButton * record_ = nullptr;
    QPushButton * import_ = nullptr;
    QPushButton * listen_ = nullptr;
    QPushButton * use_ = nullptr;
    QPushButton * remove_ = nullptr;
    QPushButton * refresh_ = nullptr;
};

}  // namespace utts::reader
