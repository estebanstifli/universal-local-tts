// Small things the application asks of the operating system.
#pragma once

#include <QString>

namespace utts::reader {

// Whether the application starts when the user signs in. `entry` names the entry, so that tests
// can use one of their own.
bool autostartEnabled(const QString & entry = QStringLiteral("UniversalTTSReader"));
// False with the reason in `error` when the entry could not be written or removed.
bool setAutostart(bool on, QString * error = nullptr, const QString & entry = QStringLiteral("UniversalTTSReader"));
// The command the entry runs: this program, starting in the notification area.
QString autostartCommand();

}  // namespace utts::reader
