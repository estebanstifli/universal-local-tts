// The application's ordinary window: a toolbar with what is done most, a text box to type or
// paste into, the reading controls and the menus. Everything the floating player offers is here
// too, reachable from the keyboard.
#pragma once

#include <QMainWindow>

#include <functional>

#include "../reader.h"

class QAction;
class QFrame;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QSlider;

namespace utts::reader {

class Settings;
class VoiceButton;
class VoiceCatalog;
class Welcome;

// The actions shared by this window's menus and the notification area menu. Owned by the App.
struct Actions {
    QAction * read_selection = nullptr;
    QAction * read_clipboard = nullptr;
    QAction * open_file = nullptr;
    QAction * read_text = nullptr;  // what is typed in this window
    QAction * pause = nullptr;
    QAction * stop = nullptr;
    QAction * previous = nullptr;
    QAction * next = nullptr;
    QAction * export_audio = nullptr;
    QAction * show_window = nullptr;
    QAction * history = nullptr;
    QAction * models = nullptr;
    QAction * voices = nullptr;  // the recorded voices
    QAction * settings = nullptr;
    QAction * notice = nullptr;  // what the program says about artificial speech
    QAction * about = nullptr;
    QAction * about_qt = nullptr;
    QAction * quit = nullptr;
};

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    MainWindow(const Actions & actions, Settings & settings, VoiceCatalog & voices, QWidget * parent = nullptr);

    // The selected part of the text, or all of it when nothing is selected. `start` receives
    // where that part begins in the whole text.
    QString textToRead(qsizetype * start = nullptr) const;
    QString text() const;
    void setText(const QString & text);

    void setState(Reader::State state);
    // Marks the sentence being read; positions as QString counts them. Only meaningful while the
    // text in the box is the text being read.
    void highlight(qsizetype offset, qsizetype length);
    void clearHighlight();
    // Whether the desktop has a notification area for the program to wait in, asked each time
    // the window is closed. By default the system is asked; a test answers for it.
    void setNotificationAreaCheck(const std::function<bool()> & available) { notification_area_ = available; }
    void showStatus(const QString & message, int milliseconds = 6000);
    // Voice and speed as the settings have them.
    void syncControls();
    // The shortcut that reads the selection, for the welcome in the empty text box; an empty
    // sequence when there is none.
    void setReadShortcut(const QKeySequence & shortcut);
    // How the download of the missing model is going, for the note that says none is installed;
    // empty when none is being downloaded.
    void setModelDownload(const QString & progress);

signals:
    void voiceChosen(const QString & voice);
    // A voice is to be heard, while the user chooses one.
    void voiceListenRequested(const QString & voice);
    void speedChosen(double speed);
    // "Download..." and "Check again", in the note that says no model is installed.
    void modelDownloadRequested();
    void modelCheckRequested();

protected:
    void closeEvent(QCloseEvent * event) override;
    bool eventFilter(QObject * watched, QEvent * event) override;

private:
    std::function<bool()> notification_area_;
    void syncModelNote();
    void syncWelcome();

    const Actions & actions_;
    Settings & settings_;
    VoiceCatalog & voices_;
    QFrame * model_note_ = nullptr;
    QLabel * model_note_text_ = nullptr;
    QPushButton * model_download_ = nullptr;
    QPushButton * model_check_ = nullptr;
    QString model_download_progress_;
    QPlainTextEdit * editor_ = nullptr;
    Welcome * welcome_ = nullptr;
    VoiceButton * voice_ = nullptr;
    QSlider * speed_ = nullptr;
    QLabel * speed_label_ = nullptr;
    QPushButton * read_ = nullptr;
    QPushButton * pause_ = nullptr;
    QPushButton * stop_ = nullptr;
    QLabel * state_ = nullptr;
};

}  // namespace utts::reader
