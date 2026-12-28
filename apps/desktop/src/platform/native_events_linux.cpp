// Linux: system-wide shortcuts through the X server, and the commands of a second copy through
// a socket of the user's own.
//
// A shortcut is a key grabbed on the root window, which is how X gives a key to one program
// whatever window has the keyboard. It is asked over a connection of this object's own, so that
// it does not depend on how Qt draws its windows. That exists on X11 only. In a Wayland session
// a program cannot take a key for itself (through XWayland the key would only work while an X11
// window has the keyboard, which is worse than not having it): the desktop's own keyboard
// settings are given a command to run, "utts-reader --read-selection", which reaches the running
// copy through that socket.
#include "native_events.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QSocketNotifier>
#include <QStandardPaths>
#include <QThread>

#include <cstdlib>
#include <memory>

#include <xcb/xcb.h>
#include <xcb/xcb_keysyms.h>

namespace utts::reader {

namespace {

constexpr qsizetype kMaxArgumentBytes = 64 * 1024;
// The modifiers a shortcut is made of. The others (Caps Lock, Num Lock) are states of the
// keyboard: a shortcut works whatever they are.
constexpr uint16_t kShortcutModifiers = XCB_MOD_MASK_SHIFT | XCB_MOD_MASK_CONTROL | XCB_MOD_MASK_1 | XCB_MOD_MASK_4;
constexpr uint16_t kLockStates[] = {0, XCB_MOD_MASK_LOCK, XCB_MOD_MASK_2, XCB_MOD_MASK_LOCK | XCB_MOD_MASK_2};

QString socket_name(const QString & instance) { return QStringLiteral("utts-reader-") + instance; }

// Where the user's sockets and locks go: a folder of the session that only the user can open.
QString runtime_dir() {
    QString dir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (dir.isEmpty()) dir = QDir::tempPath();
    return dir;
}

xcb_window_t root_window(xcb_connection_t * connection) {
    const xcb_setup_t * const setup = xcb_get_setup(connection);
    return xcb_setup_roots_iterator(setup).data->root;
}

struct NamedKey {
    Qt::Key key;
    uint32_t keysym;
};
// X keysyms, from X11/keysymdef.h and XF86keysym.h.
constexpr NamedKey kNamedKeys[] = {
    {Qt::Key_Space, 0x0020},     {Qt::Key_Insert, 0xff63},   {Qt::Key_Delete, 0xffff},
    {Qt::Key_Home, 0xff50},      {Qt::Key_End, 0xff57},      {Qt::Key_PageUp, 0xff55},
    {Qt::Key_PageDown, 0xff56},  {Qt::Key_Left, 0xff51},     {Qt::Key_Right, 0xff53},
    {Qt::Key_Up, 0xff52},        {Qt::Key_Down, 0xff54},     {Qt::Key_Return, 0xff0d},
    {Qt::Key_Enter, 0xff8d},     {Qt::Key_Backspace, 0xff08}, {Qt::Key_Pause, 0xff13},
    {Qt::Key_MediaTogglePlayPause, 0x1008ff14}, {Qt::Key_MediaPlay, 0x1008ff14},
    {Qt::Key_MediaStop, 0x1008ff15},            {Qt::Key_MediaNext, 0x1008ff17},
    {Qt::Key_MediaPrevious, 0x1008ff16},
};

struct Grab {
    xcb_keycode_t keycode = 0;
    uint16_t modifiers = 0;
};

// What the events object keeps: the socket other copies talk to, and the keys it holds.
struct Private {
    ~Private() {
        notifier.reset();
        if (connection) xcb_disconnect(connection);
    }

    // The connection to the X server, made the first time a shortcut is asked for. Null in a
    // Wayland session and where there is no X server.
    xcb_connection_t * x() {
        if (connection || tried) return connection;
        tried = true;
        if (!qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY") || qEnvironmentVariableIsEmpty("DISPLAY")) return nullptr;
        xcb_connection_t * const made = xcb_connect(nullptr, nullptr);
        if (!made || xcb_connection_has_error(made)) {
            if (made) xcb_disconnect(made);
            return nullptr;
        }
        connection = made;
        notifier = std::make_unique<QSocketNotifier>(xcb_get_file_descriptor(connection), QSocketNotifier::Read);
        QObject::connect(notifier.get(), &QSocketNotifier::activated, owner, [this] { drain(); });
        return connection;
    }

    // Takes what the server sent. Asking the server something can leave events waiting in the
    // library with nothing left to read on the socket, so this also runs after every request.
    void drain() {
        if (!connection) return;
        while (xcb_generic_event_t * const event = xcb_poll_for_event(connection)) {
            const uint8_t kind = event->response_type & 0x7f;
            if (kind == XCB_KEY_PRESS) {
                const auto * const press = reinterpret_cast<const xcb_key_press_event_t *>(event);
                // A key held down repeats as a release and a press at the same instant: one
                // press of the shortcut is one activation.
                const bool repeated = press->detail == released_key && press->time == released_at;
                if (!repeated) {
                    for (auto it = grabs.cbegin(); it != grabs.cend(); ++it) {
                        if (it->keycode == press->detail && it->modifiers == (press->state & kShortcutModifiers)) {
                            const int id = it.key();
                            QMetaObject::invokeMethod(owner, [target = owner, id] { target->deliverHotkey(id); }, Qt::QueuedConnection);
                            break;
                        }
                    }
                }
            } else if (kind == XCB_KEY_RELEASE) {
                const auto * const release = reinterpret_cast<const xcb_key_release_event_t *>(event);
                released_key = release->detail;
                released_at = release->time;
            }
            free(event);
        }
        if (xcb_connection_has_error(connection) && notifier) notifier->setEnabled(false);  // the X server went away
    }

    NativeEvents * owner = nullptr;
    QLocalServer server;
    QHash<int, Grab> grabs;
    xcb_connection_t * connection = nullptr;
    bool tried = false;
    std::unique_ptr<QSocketNotifier> notifier;
    xcb_keycode_t released_key = 0;
    xcb_timestamp_t released_at = 0;
};

Private * state(void * pointer) { return static_cast<Private *>(pointer); }

void ungrab(xcb_connection_t * connection, const Grab & grab) {
    for (const uint16_t lock : kLockStates) {
        xcb_ungrab_key(connection, grab.keycode, root_window(connection), static_cast<uint16_t>(grab.modifiers | lock));
    }
    xcb_flush(connection);
}

}  // namespace

bool nativeShortcut(const QKeySequence & sequence, quint32 & modifiers, quint32 & key, QString * error) {
    const auto fail = [error](const QString & message) {
        if (error) *error = message;
        return false;
    };
    if (sequence.isEmpty()) return fail(QCoreApplication::translate("Shortcut", "No key combination."));
    if (sequence.count() != 1) {
        return fail(QCoreApplication::translate("Shortcut", "A system-wide shortcut is a single key combination."));
    }
    const QKeyCombination combination = sequence[0];
    const Qt::Key pressed = combination.key();
    const Qt::KeyboardModifiers held = combination.keyboardModifiers();

    uint32_t keysym = 0;
    bool stands_alone = false;  // a key that types nothing, so it may be a shortcut without modifiers
    if (pressed >= Qt::Key_A && pressed <= Qt::Key_Z) {
        keysym = static_cast<uint32_t>('a' + (pressed - Qt::Key_A));
    } else if (pressed >= Qt::Key_0 && pressed <= Qt::Key_9) {
        keysym = static_cast<uint32_t>('0' + (pressed - Qt::Key_0));
    } else if (pressed >= Qt::Key_F1 && pressed <= Qt::Key_F24) {
        keysym = static_cast<uint32_t>(0xffbe + (pressed - Qt::Key_F1));
        stands_alone = true;
    } else {
        for (const NamedKey & named : kNamedKeys) {
            if (named.key != pressed) continue;
            keysym = named.keysym;
            stands_alone = pressed == Qt::Key_Pause || keysym >= 0x1008ff00;
        }
    }
    if (keysym == 0) {
        return fail(QCoreApplication::translate("Shortcut", "This key cannot be part of a system-wide shortcut."));
    }

    quint32 native = 0;
    if (held & Qt::ControlModifier) native |= XCB_MOD_MASK_CONTROL;
    if (held & Qt::AltModifier) native |= XCB_MOD_MASK_1;
    if (held & Qt::ShiftModifier) native |= XCB_MOD_MASK_SHIFT;
    if (held & Qt::MetaModifier) native |= XCB_MOD_MASK_4;
    if (!stands_alone && !(held & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))) {
        return fail(QCoreApplication::translate(
            "Shortcut", "Add Ctrl, Alt or the Super key: on its own this key is needed for typing."));
    }
    modifiers = native;
    key = keysym;
    return true;
}

NativeEvents::NativeEvents(const QString & instance, QObject * parent) : QObject(parent) {
    auto * const self = new Private;
    self->owner = this;
    window_ = self;
    // The copy that holds the single-instance lock is the one that listens: a socket left by a
    // copy that crashed is in the way and is removed.
    const QString name = QDir(runtime_dir()).filePath(socket_name(instance));
    QLocalServer::removeServer(name);
    self->server.setSocketOptions(QLocalServer::UserAccessOption);
    self->server.listen(name);
    connect(&self->server, &QLocalServer::newConnection, this, [this, self] {
        while (QLocalSocket * const socket = self->server.nextPendingConnection()) {
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            // The arguments, separated by zero bytes and ended by a line end. Any program of
            // this user can connect: what arrives is treated as command-line arguments, nothing more.
            connect(socket, &QLocalSocket::readyRead, this, [this, socket] {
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
                deliverArguments(arguments);
            });
        }
    });
}

NativeEvents::~NativeEvents() {
    Private * const self = state(window_);
    // Closing the connection gives the keys back.
    self->server.close();
    delete self;
}

bool NativeEvents::assign(int id, const QKeySequence & sequence, QString * error) {
    release(id);
    if (sequence.isEmpty()) return true;
    quint32 modifiers = 0;
    quint32 keysym = 0;
    if (!nativeShortcut(sequence, modifiers, keysym, error)) return false;
    Private * const self = state(window_);
    xcb_connection_t * const connection = self->x();
    if (!connection) {
        if (error) {
            *error = qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY")
                         ? tr("There is no X server to take a system-wide shortcut from.")
                         : tr("A Wayland session does not let a program take a system-wide shortcut. In the keyboard "
                              "settings of the desktop, add a shortcut that runs the command: utts-reader --read-selection");
        }
        return false;
    }
    xcb_key_symbols_t * const symbols = xcb_key_symbols_alloc(connection);
    xcb_keycode_t * const keycodes = symbols ? xcb_key_symbols_get_keycode(symbols, keysym) : nullptr;
    const xcb_keycode_t keycode = keycodes ? keycodes[0] : XCB_NO_SYMBOL;
    free(keycodes);
    if (symbols) xcb_key_symbols_free(symbols);
    if (keycode == XCB_NO_SYMBOL) {
        if (error) *error = tr("This keyboard has no key for %1.").arg(sequence.toString(QKeySequence::NativeText));
        return false;
    }

    const Grab grab{keycode, static_cast<uint16_t>(modifiers)};
    bool taken = true;
    for (const uint16_t lock : kLockStates) {
        const xcb_void_cookie_t cookie = xcb_grab_key_checked(connection, 0, root_window(connection), static_cast<uint16_t>(grab.modifiers | lock),
                                                              keycode, XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
        if (xcb_generic_error_t * const refused = xcb_request_check(connection, cookie)) {
            free(refused);
            taken = false;
        }
    }
    if (!taken) {
        // Another program holds the key in at least one of the keyboard's states: all or nothing.
        ungrab(connection, grab);
        self->drain();
        if (error) *error = tr("%1 is already in use by another program.").arg(sequence.toString(QKeySequence::NativeText));
        return false;
    }
    self->grabs.insert(id, grab);
    self->drain();
    assigned_.insert(id, sequence);
    return true;
}

void NativeEvents::release(int id) {
    if (!assigned_.contains(id)) return;
    Private * const self = state(window_);
    if (self->connection) {
        ungrab(self->connection, self->grabs.value(id));
        self->drain();
    }
    self->grabs.remove(id);
    assigned_.remove(id);
}

QKeySequence NativeEvents::assigned(int id) const { return assigned_.value(id); }

bool NativeEvents::sendToRunning(const QString & instance, const QStringList & arguments, int wait_ms) {
    const QString name = QDir(runtime_dir()).filePath(socket_name(instance));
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
    auto * const lock = new QLockFile(QDir(runtime_dir()).filePath(QStringLiteral("utts-reader-") + instance + QStringLiteral(".lock")));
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
