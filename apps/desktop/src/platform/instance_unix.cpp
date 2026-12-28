// Linux and macOS: the commands of a second copy, through a socket of the user's own, and the
// lock that makes one copy the running one.
#include "instance_unix.h"

#include <QDir>
#include <QElapsedTimer>
#include <QLocalSocket>
#include <QLockFile>
#include <QStandardPaths>
#include <QThread>

#ifdef Q_OS_MACOS
#include <unistd.h>
#endif

#include "native_events.h"

namespace utts::reader {

namespace {

constexpr qsizetype kMaxArgumentBytes = 64 * 1024;

}  // namespace

QString instanceRuntimeDir() {
#ifdef Q_OS_MACOS
    // The user's own temporary folder, which is the same whatever TMPDIR says in one program and
    // another, and short: the path of a socket has room for 103 characters, and the folder Qt
    // would give (Application Support, under the home folder) may leave none for the name.
    char buffer[1024];
    const size_t length = confstr(_CS_DARWIN_USER_TEMP_DIR, buffer, sizeof(buffer));
    if (length > 0 && length <= sizeof(buffer)) return QDir::cleanPath(QString::fromLocal8Bit(buffer));
    return QDir::tempPath();
#else
    QString dir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (dir.isEmpty()) dir = QDir::tempPath();
    return dir;
#endif
}

QString instanceSocketPath(const QString & instance) {
    return QDir(instanceRuntimeDir()).filePath(QStringLiteral("utts-reader-") + instance);
}

InstanceServer::InstanceServer(const QString & instance, QObject * context, std::function<void(const QStringList &)> deliver) {
    // The copy that holds the single-instance lock is the one that listens: a socket left by a
    // copy that crashed is in the way and is removed.
    const QString name = instanceSocketPath(instance);
    QLocalServer::removeServer(name);
    server_.setSocketOptions(QLocalServer::UserAccessOption);
    server_.listen(name);
    QObject::connect(&server_, &QLocalServer::newConnection, context, [this, context, deliver] {
        while (QLocalSocket * const socket = server_.nextPendingConnection()) {
            QObject::connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            // The arguments, separated by zero bytes and ended by a line end. Any program of
            // this user can connect: what arrives is treated as command-line arguments, nothing more.
            QObject::connect(socket, &QLocalSocket::readyRead, context, [socket, deliver] {
                if (socket->bytesAvailable() > kMaxArgumentBytes) {
                    socket->abort();
                    return;
                }
                if (!socket->canReadLine()) return;
                QByteArray bytes = socket->readLine();
                bytes.chop(1);
                QStringList arguments;
                for (const QByteArray & part : bytes.split('\0')) arguments.append(QString::fromUtf8(part));
                socket->write("ok\n");
                socket->flush();
                socket->disconnectFromServer();
                deliver(arguments);
            });
        }
    });
}

bool NativeEvents::sendToRunning(const QString & instance, const QStringList & arguments, int wait_ms) {
    const QString name = instanceSocketPath(instance);
    QLocalSocket socket;
    QElapsedTimer waited;
    waited.start();
    for (;;) {
        socket.connectToServer(name);
        if (socket.waitForConnected(200)) break;
        if (waited.elapsed() >= wait_ms) return false;
        QThread::msleep(50);
    }
    QByteArray bytes;
    for (const QString & argument : arguments) {
        if (!bytes.isEmpty()) bytes.append('\0');
        bytes.append(argument.toUtf8());
    }
    if (bytes.isEmpty()) bytes.append("--show");
    if (bytes.size() > kMaxArgumentBytes || bytes.contains('\n')) return false;
    bytes.append('\n');
    socket.write(bytes);
    if (!socket.waitForBytesWritten(5000)) return false;
    while (!socket.canReadLine()) {
        if (!socket.waitForReadyRead(5000)) return false;
    }
    return socket.readLine() == "ok\n";
}

SingleInstance::SingleInstance(const QString & instance) {
    auto * const lock = new QLockFile(instanceSocketPath(instance) + QStringLiteral(".lock"));
    // The lock of a copy that crashed is told by its process being gone, not by its age.
    lock->setStaleLockTime(0);
    if (!lock->tryLock(0)) {
        delete lock;
        return;
    }
    mutex_ = lock;
    acquired_ = true;
}

SingleInstance::~SingleInstance() {
    if (!mutex_) return;
    auto * const lock = static_cast<QLockFile *>(mutex_);
    lock->unlock();
    delete lock;
}

}  // namespace utts::reader
