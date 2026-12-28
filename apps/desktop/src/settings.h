// What the user chose, kept in one INI file in the application's data directory.
#pragma once

#include <QKeySequence>
#include <QObject>
#include <QPoint>
#include <QSettings>
#include <QString>

namespace utts::reader {

// Where the settings and the history are kept unless --data-dir says otherwise. On Windows it is
// %LOCALAPPDATA%\UniversalTTS\Reader: next to the service's folder, and outside the roaming
// profile, so the texts that were read do not travel to other machines.
QString defaultDataDir();

// The actions that have a system-wide keyboard shortcut. The values are the ids the shortcuts
// are registered with.
enum class Shortcut { ReadSelection = 1, PauseResume = 2, Stop = 3 };
inline constexpr Shortcut kShortcuts[] = {Shortcut::ReadSelection, Shortcut::PauseResume, Shortcut::Stop};

class Settings : public QObject {
    Q_OBJECT

public:
    static constexpr double kMinSpeed = 0.5;
    static constexpr double kMaxSpeed = 2.5;
    static constexpr double kSpeedStep = 0.1;

    explicit Settings(const QString & file, QObject * parent = nullptr);

    // Empty: the default voice of the service.
    QString voice() const;
    void setVoice(const QString & voice);

    double speed() const;
    void setSpeed(double speed);

    QKeySequence shortcut(Shortcut shortcut) const;
    // An empty sequence turns the shortcut off.
    void setShortcut(Shortcut shortcut, const QKeySequence & sequence);
    static QKeySequence defaultShortcut(Shortcut shortcut);

    // When an application does not expose its selection, copy it with a synthetic keystroke.
    bool copyFallback() const;
    void setCopyFallback(bool on);

    bool showPlayer() const;
    void setShowPlayer(bool on);
    // macOS: whether the voices are offered to the system. On until the user says otherwise.
    bool systemVoices() const;
    void setSystemVoices(bool on);
    // Where the user left the floating player; null until it was moved.
    QPoint playerPosition() const;
    void setPlayerPosition(const QPoint & position);

    bool historyEnabled() const;
    void setHistoryEnabled(bool on);
    // Entries older than this are deleted; 0 keeps them for ever.
    int historyDays() const;
    void setHistoryDays(int days);

    // The format "Save as audio" last wrote, offered first the next time: "mp3" or "wav".
    QString exportFormat() const;
    void setExportFormat(const QString & format);

    // "system", "light" or "dark".
    QString theme() const;
    void setTheme(const QString & theme);

    bool firstRun() const;
    void setFirstRunDone();

signals:
    void changed();

private:
    void set(const QString & key, const QVariant & value);

    QSettings store_;
};

}  // namespace utts::reader
