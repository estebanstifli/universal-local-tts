// The settings window. What it shows is applied when the user confirms; the App validates the
// shortcuts by registering them and reports back the ones the system refused. Its last page
// holds settings that are not the reader's but the speech service's: they are read from the
// service and sent back to it.
#pragma once

#include <QDialog>
#include <QHash>
#include <QJsonObject>

#include "../models.h"
#include "../settings.h"

class QCheckBox;
class QComboBox;
class QFormLayout;
class QKeySequenceEdit;
class QLabel;
class QPushButton;
class QSlider;
class QSpinBox;
class QTabWidget;
class QWidget;

namespace utts::reader {

class VoiceButton;
class VoiceCatalog;

class SettingsDialog : public QDialog {
    Q_OBJECT

public:
    SettingsDialog(Settings & settings, VoiceCatalog & voices, ModelStore & models, QWidget * parent = nullptr);

    // Shows, next to a shortcut, why the system refused it; an empty text clears the note.
    void setShortcutProblem(Shortcut shortcut, const QString & problem);
    void setHistoryCount(int entries);
    // Adds the button that removes the program, for a copy that an installer put here. To be
    // called before the window is shown.
    void offerUninstall();

signals:
    // The settings object was updated: put the new values to work.
    void applied();
    void clearHistoryRequested();
    void testVoiceRequested(const QString & voice, double speed);
    // The user asked to take the program off the computer: start what does it.
    void uninstallRequested();

private:
    void load();
    void apply();

    void pagesChanged();
    QWidget * enginePage();
    // The service has news: its settings, its models, or that it cannot be reached.
    void engineChanged();
    void showEngine(const EngineSettings & values);
    void fillEngineLists(const QString & model, const QString & backend);
    void fillDevices(int device);
    void updateBackendNote();
    // The check of the computer: how it stands, and what the last one found.
    void showCheck();
    // What the controls say now, and how that differs from what the service has.
    EngineSettings engineValues() const;
    QJsonObject engineChanges() const;
    void setEngineProblem(const QString & problem);

    Settings & settings_;
    VoiceCatalog & voices_;
    ModelStore & models_;
    VoiceButton * voice_ = nullptr;
    QSlider * speed_ = nullptr;
    QLabel * speed_label_ = nullptr;
    QHash<int, QKeySequenceEdit *> shortcuts_;
    QHash<int, QLabel *> problems_;
    QCheckBox * copy_fallback_ = nullptr;
    QCheckBox * show_player_ = nullptr;
    QCheckBox * history_ = nullptr;
    QSpinBox * history_days_ = nullptr;
    QLabel * history_count_ = nullptr;
    QCheckBox * autostart_ = nullptr;
    QCheckBox * system_voices_ = nullptr;  // macOS, and only in a copy that has the extension
    QComboBox * theme_ = nullptr;
    QFormLayout * app_form_ = nullptr;
    QPushButton * uninstall_ = nullptr;

    QTabWidget * pages_ = nullptr;
    QWidget * shortcut_page_ = nullptr;
    QWidget * engine_page_ = nullptr;
    QWidget * engine_controls_ = nullptr;
    QLabel * engine_state_ = nullptr;
    QComboBox * engine_model_ = nullptr;
    QComboBox * engine_backend_ = nullptr;
    QLabel * engine_backend_note_ = nullptr;
    QComboBox * engine_device_ = nullptr;
    QSpinBox * engine_threads_ = nullptr;
    QSpinBox * engine_max_models_ = nullptr;
    QSpinBox * engine_idle_ = nullptr;
    QSpinBox * engine_min_free_ = nullptr;
    QLabel * engine_computer_ = nullptr;
    QWidget * check_box_ = nullptr;
    QLabel * check_note_ = nullptr;
    QPushButton * check_run_ = nullptr;
    QPushButton * check_use_ = nullptr;
    QPushButton * check_copy_ = nullptr;
    QLabel * engine_file_ = nullptr;
    QLabel * engine_problem_ = nullptr;
    EngineSettings engine_shown_;  // what was last put into the controls
    bool engine_was_shown_ = false;
};

}  // namespace utts::reader
