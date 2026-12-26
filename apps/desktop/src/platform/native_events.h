// What the application receives from the system outside its own windows: system-wide keyboard
// shortcuts, and the commands of a second copy of itself that the user started.
#pragma once

#include <QHash>
#include <QKeySequence>
#include <QObject>
#include <QString>
#include <QStringList>

namespace utts::reader {

class NativeEvents : public QObject {
    Q_OBJECT

public:
    // `instance` tells apart copies of the application that work on different data directories.
    explicit NativeEvents(const QString & instance, QObject * parent = nullptr);
    ~NativeEvents() override;

    // Gives the shortcut `id` a key combination, replacing the one it had; an empty sequence
    // only removes it. False, with the reason in `error`, when the combination cannot be a
    // system-wide shortcut or another program already holds it; the shortcut is then unset.
    bool assign(int id, const QKeySequence & sequence, QString * error = nullptr);
    void release(int id);
    QKeySequence assigned(int id) const;

    // Hands command-line arguments to the copy that is already running, waiting a moment for one
    // that is still starting. False when there is none.
    static bool sendToRunning(const QString & instance, const QStringList & arguments, int wait_ms = 3000);

    // Called by the window procedure.
    void deliverHotkey(int id) { emit hotkey(id); }
    void deliverArguments(const QStringList & arguments) { emit received(arguments); }

signals:
    void hotkey(int id);
    void received(const QStringList & arguments);

private:
    void * window_ = nullptr;
    QHash<int, QKeySequence> assigned_;
};

// The modifiers and the virtual key that a key sequence means to RegisterHotKey. False, with the
// reason in `error`, when the sequence cannot be a system-wide shortcut.
bool nativeShortcut(const QKeySequence & sequence, quint32 & modifiers, quint32 & key, QString * error = nullptr);

// Holds the right to be the only running copy for `instance`. acquire() is false when another
// copy already holds it.
class SingleInstance {
public:
    explicit SingleInstance(const QString & instance);
    ~SingleInstance();
    SingleInstance(const SingleInstance &) = delete;
    SingleInstance & operator=(const SingleInstance &) = delete;
    bool acquired() const { return acquired_; }

private:
    void * mutex_ = nullptr;
    bool acquired_ = false;
};

}  // namespace utts::reader
