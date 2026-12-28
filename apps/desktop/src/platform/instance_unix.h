// Linux and macOS: what the copies of the application say to each other. The copy that holds
// the single-instance lock listens on a socket of the user's own, and a second copy hands it its
// command line there. NativeEvents::sendToRunning() and SingleInstance are implemented with it.
#pragma once

#include <QLocalServer>
#include <QString>
#include <QStringList>

#include <functional>

namespace utts::reader {

// The folder for the user's sockets and locks, which only the user can open.
QString instanceRuntimeDir();
// The socket the running copy for `instance` listens on.
QString instanceSocketPath(const QString & instance);

// Listens for the command lines of other copies and hands each one to `deliver`.
class InstanceServer {
public:
    InstanceServer(const QString & instance, QObject * context, std::function<void(const QStringList &)> deliver);
    void close() { server_.close(); }

private:
    QLocalServer server_;
};

}  // namespace utts::reader
