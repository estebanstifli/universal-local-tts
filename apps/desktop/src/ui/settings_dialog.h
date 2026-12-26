// The settings window. What it shows is applied when the user confirms; the App validates the
// shortcuts by registering them and reports back the ones the system refused.
#pragma once

#include <QDialog>
#include <QHash>

#include "../settings.h"

class QCheckBox;
class QComboBox;
class QKeySequenceEdit;
class QLabel;
class QSlider;
class QSpinBox;

namespace utts::reader {

class VoiceCatalog;

class SettingsDialog : public QDialog {
    Q_OBJECT

public:
    SettingsDialog(Settings & settings, VoiceCatalog & voices, QWidget * parent = nullptr);

    // Shows, next to a shortcut, why the system refused it; an empty text clears the note.
    void setShortcutProblem(Shortcut shortcut, const QString & problem);
    void setHistoryCount(int entries);

signals:
    // The settings object was updated: put the new values to work.
    void applied();
    void clearHistoryRequested();
    void testVoiceRequested(const QString & voice, double speed);

private:
    void load();
    void apply();

    Settings & settings_;
    VoiceCatalog & voices_;
    QComboBox * voice_ = nullptr;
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
    QComboBox * theme_ = nullptr;
};

}  // namespace utts::reader
