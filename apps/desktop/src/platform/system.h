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

// The program that takes this copy off the computer, when an installer put it there: the
// uninstaller that the Windows installer leaves in `folder`, which is the folder of the programs
// unless a test names another. Empty when there is none: a copy that was built or unpacked is
// removed by deleting it, and a package manager or the Finder removes the others.
QString uninstallerPath(const QString & folder = QString());

#ifdef Q_OS_MACOS
// Calls `callback` when the user asks for the application again while it is running: a click on
// its icon in the Dock, or opening it once more from the Finder.
void whenReopened(std::function<void()> callback);
// Lets a window (its native view) be clicked without its application coming to the front.
void keepFromActivating(quintptr view);

// The voices of the service in the voice lists of macOS: VoiceOver, Spoken Content, the say
// command and every application that speaks with the system's voices. The application carries
// an extension that the system finds by itself; what is turned on and off here is the launch
// agent that lets that extension, which runs in a sandbox, reach the service: utts-voices-relay,
// started by the system when a voice is used and never otherwise.
//
// Whether this copy of the application has the extension at all.
bool systemVoicesAvailable();
// Whether the agent is installed, for this copy of the application.
bool systemVoicesEnabled();
// False with the reason in `error` when the agent could not be installed or removed.
bool setSystemVoices(bool on, QString * error = nullptr);
// Tells macOS that the service has other voices now: it asks the extension for them again.
void systemVoicesChanged();
#endif

}  // namespace utts::reader
