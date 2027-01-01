// Linux: starting with the session is a desktop entry in the user's autostart folder, which
// the desktops that follow the XDG specification read.
#include "system.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>

namespace utts::reader {

namespace {

QString entry_path(const QString & entry) {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation))
        .filePath(QStringLiteral("autostart/") + entry + QStringLiteral(".desktop"));
}

// The Exec line of a desktop entry: the path in quotes, with the characters that mean something
// inside quotes escaped.
QString exec_line() {
    QString path = QCoreApplication::applicationFilePath();
    path.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    path.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    path.replace(QLatin1Char('$'), QStringLiteral("\\$"));
    path.replace(QLatin1Char('`'), QStringLiteral("\\`"));
    path.replace(QLatin1Char('%'), QStringLiteral("%%"));
    return QStringLiteral("\"") + path + QStringLiteral("\" --minimized");
}

}  // namespace

QString autostartCommand() { return exec_line(); }

QString uninstallerPath(const QString &) { return QString(); }

bool autostartEnabled(const QString & entry) {
    QFile file(entry_path(entry));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
    const QString wanted = QStringLiteral("Exec=") + exec_line();
    bool hidden = false;
    bool ours = false;
    while (!file.atEnd()) {
        const QString line = QString::fromUtf8(file.readLine()).trimmed();
        if (line == wanted) ours = true;
        if (line.compare(QLatin1String("Hidden=true"), Qt::CaseInsensitive) == 0) hidden = true;
    }
    return ours && !hidden;
}

bool setAutostart(bool on, QString * error, const QString & entry) {
    const QString path = entry_path(entry);
    const auto fail = [error] {
        if (error) *error = QCoreApplication::translate("System", "The list of startup programs could not be changed.");
        return false;
    };
    if (!on) return !QFile::exists(path) || QFile::remove(path) ? true : fail();
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return fail();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) return fail();
    const QString text = QStringLiteral("[Desktop Entry]\nType=Application\nName=Universal TTS Reader\n"
                                        "Comment=Reads selected text, the clipboard and text files aloud\nExec=%1\n"
                                        "Icon=utts-reader\nTerminal=false\nX-GNOME-Autostart-enabled=true\n")
                             .arg(exec_line());
    file.write(text.toUtf8());
    return file.commit() ? true : fail();
}

}  // namespace utts::reader
