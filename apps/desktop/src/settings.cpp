#include "settings.h"

#include <algorithm>

#include <QDir>
#include <QStandardPaths>

namespace utts::reader {

QString defaultDataDir() {
    // UTTS_DATA_DIR, when it is a full path, holds everything the programs keep for the user;
    // the service reads it the same way.
    const QString chosen = qEnvironmentVariable("UTTS_DATA_DIR");
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    // On macOS next to the service's too, which is ~/Library/Application Support/UniversalTTS.
    const QString folder = QStringLiteral("Reader"), parent = QStringLiteral("UniversalTTS");
#else
    // Next to the service's, which is $XDG_DATA_HOME/universal-tts.
    const QString folder = QStringLiteral("reader"), parent = QStringLiteral("universal-tts");
#endif
    if (!chosen.isEmpty() && QDir::isAbsolutePath(chosen)) return QDir(chosen).filePath(folder);
    return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)).filePath(parent + QLatin1Char('/') + folder);
}

namespace {

QString shortcut_key(Shortcut shortcut) {
    switch (shortcut) {
    case Shortcut::ReadSelection: return QStringLiteral("shortcuts/read_selection");
    case Shortcut::PauseResume: return QStringLiteral("shortcuts/pause_resume");
    case Shortcut::Stop: return QStringLiteral("shortcuts/stop");
    }
    return {};
}

}  // namespace

Settings::Settings(const QString & file, QObject * parent) : QObject(parent), store_(file, QSettings::IniFormat) {}

void Settings::set(const QString & key, const QVariant & value) {
    if (store_.value(key) == value) return;
    store_.setValue(key, value);
    store_.sync();
    emit changed();
}

QString Settings::voice() const { return store_.value(QStringLiteral("reading/voice")).toString(); }
void Settings::setVoice(const QString & voice) { set(QStringLiteral("reading/voice"), voice); }

double Settings::speed() const {
    return std::clamp(store_.value(QStringLiteral("reading/speed"), 1.0).toDouble(), kMinSpeed, kMaxSpeed);
}
void Settings::setSpeed(double speed) { set(QStringLiteral("reading/speed"), std::clamp(speed, kMinSpeed, kMaxSpeed)); }

QKeySequence Settings::defaultShortcut(Shortcut shortcut) {
    switch (shortcut) {
#ifdef Q_OS_MACOS
    // Control+Option, which Mac applications leave alone: with Command these letters are menu
    // commands in many of them. (Qt calls the Control key of a Mac "Meta".)
    case Shortcut::ReadSelection: return QKeySequence(Qt::META | Qt::ALT | Qt::Key_R);
    case Shortcut::PauseResume: return QKeySequence(Qt::META | Qt::ALT | Qt::Key_P);
    case Shortcut::Stop: return QKeySequence(Qt::META | Qt::ALT | Qt::Key_S);
#else
    case Shortcut::ReadSelection: return QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_R);
    case Shortcut::PauseResume: return QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_P);
    case Shortcut::Stop: return QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_S);
#endif
    }
    return {};
}

QKeySequence Settings::shortcut(Shortcut shortcut) const {
    const QVariant stored = store_.value(shortcut_key(shortcut));
    if (!stored.isValid()) return defaultShortcut(shortcut);
    return QKeySequence::fromString(stored.toString(), QKeySequence::PortableText);
}

void Settings::setShortcut(Shortcut shortcut, const QKeySequence & sequence) {
    set(shortcut_key(shortcut), sequence.toString(QKeySequence::PortableText));
}

bool Settings::copyFallback() const { return store_.value(QStringLiteral("capture/copy_fallback"), true).toBool(); }
void Settings::setCopyFallback(bool on) { set(QStringLiteral("capture/copy_fallback"), on); }

bool Settings::showPlayer() const { return store_.value(QStringLiteral("player/show"), true).toBool(); }
void Settings::setShowPlayer(bool on) { set(QStringLiteral("player/show"), on); }

bool Settings::systemVoices() const { return store_.value(QStringLiteral("system/voices"), true).toBool(); }
void Settings::setSystemVoices(bool on) { set(QStringLiteral("system/voices"), on); }

QPoint Settings::playerPosition() const { return store_.value(QStringLiteral("player/position")).toPoint(); }
void Settings::setPlayerPosition(const QPoint & position) { set(QStringLiteral("player/position"), position); }

bool Settings::historyEnabled() const { return store_.value(QStringLiteral("history/enabled"), true).toBool(); }
void Settings::setHistoryEnabled(bool on) { set(QStringLiteral("history/enabled"), on); }

int Settings::historyDays() const {
    return std::clamp(store_.value(QStringLiteral("history/days"), 30).toInt(), 0, 3650);
}
void Settings::setHistoryDays(int days) { set(QStringLiteral("history/days"), std::clamp(days, 0, 3650)); }

QString Settings::exportFormat() const {
    return store_.value(QStringLiteral("export/format")).toString() == QLatin1String("wav") ? QStringLiteral("wav")
                                                                                             : QStringLiteral("mp3");
}
void Settings::setExportFormat(const QString & format) { set(QStringLiteral("export/format"), format); }

QString Settings::theme() const {
    const QString theme = store_.value(QStringLiteral("appearance/theme"), QStringLiteral("system")).toString();
    return theme == QLatin1String("light") || theme == QLatin1String("dark") ? theme : QStringLiteral("system");
}
void Settings::setTheme(const QString & theme) { set(QStringLiteral("appearance/theme"), theme); }

bool Settings::firstRun() const { return !store_.value(QStringLiteral("general/first_run_done"), false).toBool(); }
void Settings::setFirstRunDone() { set(QStringLiteral("general/first_run_done"), true); }

}  // namespace utts::reader
