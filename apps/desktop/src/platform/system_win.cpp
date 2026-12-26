#include "system.h"

#include <QCoreApplication>
#include <QDir>
#include <QSettings>

namespace utts::reader {

namespace {

// The per-user list of programs that Windows starts at sign-in. Writing here needs no
// administrator rights and affects nobody else.
const char kRunKey[] = "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run";

}  // namespace

QString autostartCommand() {
    return QLatin1Char('"') + QDir::toNativeSeparators(QCoreApplication::applicationFilePath()) +
           QStringLiteral("\" --minimized");
}

bool autostartEnabled(const QString & entry) {
    const QSettings run(QString::fromLatin1(kRunKey), QSettings::NativeFormat);
    return run.value(entry).toString().compare(autostartCommand(), Qt::CaseInsensitive) == 0;
}

bool setAutostart(bool on, QString * error, const QString & entry) {
    QSettings run(QString::fromLatin1(kRunKey), QSettings::NativeFormat);
    if (on) {
        run.setValue(entry, autostartCommand());
    } else {
        run.remove(entry);
    }
    run.sync();
    if (run.status() != QSettings::NoError) {
        if (error) *error = QCoreApplication::translate("System", "The list of startup programs could not be changed.");
        return false;
    }
    return true;
}

}  // namespace utts::reader
