// Small things the application asks of the operating system.
#pragma once

#include <QString>

#include <functional>

namespace utts::reader {

// Whether the application starts when the user signs in. `entry` names the entry, so that tests
// can use one of their own.
bool autostartEnabled(const QString & entry = QStringLiteral("UniversalTTSReader"));
// False with the reason in `error` when the entry could not be written or removed.
bool setAutostart(bool on, QString * error = nullptr, const QString & entry = QStringLiteral("UniversalTTSReader"));
// The command the entry runs: this program, starting in the notification area.
QString autostartCommand();

#ifdef Q_OS_MACOS
// Calls `callback` when the user asks for the application again while it is running: a click on
// its icon in the Dock, or opening it once more from the Finder.
void whenReopened(std::function<void()> callback);
// Lets a window (its native view) be clicked without its application coming to the front.
void keepFromActivating(quintptr view);
#endif

}  // namespace utts::reader
