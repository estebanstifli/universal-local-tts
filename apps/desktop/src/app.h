// The application: owns the reader, the settings and the windows, and connects them to the
// notification area icon, the system-wide shortcuts and the commands of other copies.
#pragma once

#include <QMenu>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QSystemTrayIcon>

#include <memory>

#include "exporter.h"
#include "history.h"
#include "models.h"
#include "platform/native_events.h"
#include "platform/selection.h"
#include "reader.h"
#include "recordings.h"
#include "settings.h"
#include "ui/main_window.h"
#include "ui/player_window.h"
#include "voices.h"

class QProgressDialog;

namespace utts::reader {

class HistoryDialog;
class ModelsDialog;
class VoicesDialog;
class SettingsDialog;

class App : public QObject {
    Q_OBJECT

public:
    // `data_dir` holds the settings and the history; `instance` names this copy to the system.
    App(const QString & data_dir, const QString & instance, QObject * parent = nullptr);
    ~App() override;

    // Shows the icon in the notification area and carries out the command line.
    void start(const QStringList & arguments);
    // Options as on the command line: --show, --read-selection, --read-clipboard,
    // --read-file <path>, --pause, --stop, --quit. Also what another copy hands over, which
    // may be --quit-from <folder>: quit if that is the folder this copy was started from.
    void handleArguments(const QStringList & arguments);
    // Whether `folder` is the one this program runs from.
    static bool isThisCopy(const QString & folder);

    void readSelection();
    void readClipboard();
    void readFile(const QString & path);
    void read(const QString & text, const QString & source);
    // Puts the settings to work after they changed: shortcuts, appearance, voice and speed.
    void applySettings();

    Reader & reader() { return reader_; }
    Settings & settings() { return settings_; }
    History * history() { return history_.get(); }
    VoiceCatalog & voices() { return voices_; }
    ModelStore & models() { return models_; }
    // The window with the models, made when first asked for and not shown by this.
    ModelsDialog * modelsDialog();
    // Shows it; with `offer_download`, asking at once whether to download the default model.
    void showModels(bool offer_download = false);
    Recordings & recordings() { return recordings_; }
    // The window with the recorded voices, made when first asked for and not shown by this.
    VoicesDialog * voicesDialog();
    void showVoices();
    // What the program says about artificial speech and about copying a voice.
    void showNotice();
    MainWindow & window() { return *window_; }
    PlayerWindow & player() { return *player_; }
    bool trayVisible() const { return tray_.isVisible(); }
    // Why a shortcut is not active, as the system reported it; empty when it is.
    QString shortcutProblem(Shortcut shortcut) const { return shortcut_problems_.value(static_cast<int>(shortcut)); }

    bool eventFilter(QObject * watched, QEvent * event) override;

signals:
    // The selection was looked for after readSelection(); for the tests.
    void selectionCaptured(const utts::reader::Selection & selection);

private:
    void createActions();
    void createTray();
    void applyTheme();
    void fixBoxPalettes();
    void updateShortcuts();
    void updateActions();
    void onCaptured(const Selection & selection);
    void onStateChanged(Reader::State state);
    void onVoicesChanged();
    void onModelsChanged();
    void notice(const QString & text);
    void openFile();
    void readWindowText();
    void exportAudio(const QString & text);
    void chooseVoice();
    void setVoice(const QString & voice);
    void setSpeed(double speed);
    void showWindow();
    void showSettings();
    void showHistory();
    void showAbout();
    void testVoice(const QString & voice, double speed);
    void useRecordedVoice(const QString & model, const QString & voice, const QString & language);

    QString data_dir_;
    Settings settings_;
    std::unique_ptr<History> history_;
    VoiceCatalog voices_;
    ModelStore models_;
    Recordings recordings_;
    Reader reader_;
    Exporter exporter_;
    NativeEvents events_;
    Actions actions_;
    QMenu tray_menu_;
    QSystemTrayIcon tray_;
    std::unique_ptr<MainWindow> window_;
    std::unique_ptr<PlayerWindow> player_;
    QPointer<SettingsDialog> settings_dialog_;
    QPointer<HistoryDialog> history_dialog_;
    QPointer<ModelsDialog> models_dialog_;
    QPointer<VoicesDialog> voices_dialog_;
    QPointer<QProgressDialog> export_progress_;
    QHash<int, QString> shortcut_problems_;
    bool capturing_ = false;
    bool model_missing_told_ = false;
    bool model_check_asked_ = false;
    bool highlight_in_window_ = false;
    qsizetype highlight_base_ = 0;
};

}  // namespace utts::reader

Q_DECLARE_METATYPE(utts::reader::Selection)
