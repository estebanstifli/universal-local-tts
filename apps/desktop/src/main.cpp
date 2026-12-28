// utts-reader: reads selected text, the clipboard and text files aloud through the local service.
//
//   utts-reader [--minimized] [--data-dir <dir>] [command...]
//
// Commands, which a copy that is already running carries out for the one that was just started:
// --show, --read-selection, --read-clipboard, --read-file <path>, --pause, --stop, --quit, and
// on macOS --system-voices on|off.
// With --own, --quit ends the running copy only when it was started from the folder of this one:
// what an installer asks before it replaces or removes the program.

#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QMessageBox>

#include "app.h"
#include "platform/native_events.h"
#include "settings.h"
#include "ui/icons.h"

int main(int argc, char ** argv) {
    QApplication application(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("UniversalTTS"));
    QCoreApplication::setApplicationName(QStringLiteral("Reader"));
    QCoreApplication::setApplicationVersion(QStringLiteral(UTTS_VERSION_STRING));
    QGuiApplication::setApplicationDisplayName(QStringLiteral("Universal TTS Reader"));
    // Fusion follows the system's light or dark colors on every Windows version, and looks the
    // same on every Linux desktop.
    QApplication::setStyle(QStringLiteral("Fusion"));
    QApplication::setWindowIcon(utts::reader::appIcon());
#ifdef Q_OS_LINUX
    // The name of the desktop entry: how a desktop tells which program a window belongs to.
    QGuiApplication::setDesktopFileName(QStringLiteral("utts-reader"));
#endif
    QApplication::setQuitOnLastWindowClosed(false);

    QStringList arguments = QCoreApplication::arguments().mid(1);
    QString data_dir = utts::reader::defaultDataDir();
    const qsizetype option = arguments.indexOf(QStringLiteral("--data-dir"));
    if (option >= 0 && option + 1 < arguments.size()) {
        data_dir = arguments.at(option + 1);
        arguments.remove(option, 2);
    }
    data_dir = QDir(data_dir).absolutePath();
    // A file named relative to where this copy was started means nothing to another copy.
    for (qsizetype i = 0; i + 1 < arguments.size(); ++i) {
        if (arguments.at(i) == QLatin1String("--read-file")) {
            ++i;
            arguments[i] = QFileInfo(arguments.at(i)).absoluteFilePath();
        }
    }

    // One copy per data folder. A second one hands its command line to the first and leaves.
    const QString instance = QString::fromLatin1(
        QCryptographicHash::hash(data_dir.toLower().toUtf8(), QCryptographicHash::Sha1).toHex().left(16));
    const utts::reader::SingleInstance single(instance);
    if (!single.acquired()) {
        QStringList forwarded = arguments;
        forwarded.removeAll(QStringLiteral("--minimized"));
        if (forwarded.removeAll(QStringLiteral("--own")) > 0) {
            // The running copy is told where the request comes from, and decides.
            const qsizetype quit = forwarded.indexOf(QStringLiteral("--quit"));
            if (quit >= 0) {
                forwarded[quit] = QStringLiteral("--quit-from");
                forwarded.insert(quit + 1, QCoreApplication::applicationDirPath());
            }
        }
        if (forwarded.isEmpty()) forwarded.append(QStringLiteral("--show"));
        return utts::reader::NativeEvents::sendToRunning(instance, forwarded) ? 0 : 1;
    }
    // Told to quit when no copy is running: there is nothing to do, and this one does not stay.
    // An installer asks this of whatever copy there may be before it replaces the program.
    if (arguments.contains(QStringLiteral("--quit"))) return 0;

    if (!QDir().mkpath(data_dir)) {
        QMessageBox::critical(nullptr, QStringLiteral("Universal TTS Reader"),
                              QCoreApplication::translate("main", "The folder %1 cannot be created.").arg(data_dir));
        return 1;
    }
    utts::reader::App reader(data_dir, instance);
    reader.start(arguments);
    return QApplication::exec();
}
