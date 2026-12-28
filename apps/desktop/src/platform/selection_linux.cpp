// Linux: the selected text is the "primary selection", which every X11 application offers the
// moment text is selected in it, with no copy command and without touching the clipboard.
//
// It is asked of the X server, over a connection of this file's own, so that it can be done off
// the thread of the windows. In a Wayland session the X server is XWayland, which carries the
// selection of the X11 applications and, on most desktops, of the others too; where the desktop
// has the data-control protocol (KDE, Sway, Hyprland; not GNOME), wl-paste is asked first when
// it is installed. What neither gives cannot be read from the background on that desktop.
#include "selection.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QProcess>
#include <QStandardPaths>

#include <cstdlib>
#include <cstring>

#include <poll.h>
#include <xcb/xcb.h>

namespace utts::reader {

namespace {

xcb_atom_t atom(xcb_connection_t * connection, const char * name) {
    xcb_intern_atom_reply_t * const reply =
        xcb_intern_atom_reply(connection, xcb_intern_atom(connection, 0, static_cast<uint16_t>(std::strlen(name)), name), nullptr);
    const xcb_atom_t value = reply ? reply->atom : static_cast<xcb_atom_t>(XCB_ATOM_NONE);
    free(reply);
    return value;
}

// The next event, waiting until `deadline` at most. Null when the time is up or the connection broke.
xcb_generic_event_t * next_event(xcb_connection_t * connection, const QElapsedTimer & clock, int deadline_ms) {
    for (;;) {
        if (xcb_generic_event_t * const event = xcb_poll_for_event(connection)) return event;
        if (xcb_connection_has_error(connection)) return nullptr;
        const qint64 left = deadline_ms - clock.elapsed();
        if (left <= 0) return nullptr;
        pollfd waiting{xcb_get_file_descriptor(connection), POLLIN, 0};
        poll(&waiting, 1, static_cast<int>(left));
    }
}

// The value of a property of the window, which is deleted as it is read. `type` says what it was.
QByteArray take_property(xcb_connection_t * connection, xcb_window_t window, xcb_atom_t property, xcb_atom_t * type) {
    QByteArray value;
    xcb_get_property_reply_t * const reply = xcb_get_property_reply(
        connection, xcb_get_property(connection, 1, window, property, XCB_GET_PROPERTY_TYPE_ANY, 0, 0x1fffffff), nullptr);
    if (reply) {
        if (type) *type = reply->type;
        value = QByteArray(static_cast<const char *>(xcb_get_property_value(reply)), xcb_get_property_value_length(reply));
        free(reply);
    }
    return value;
}

// The primary selection as text, asked of whatever application owns it. `owned` says whether
// any application has a selection at all.
QString x_primary_selection(int timeout_ms, bool * owned) {
    if (owned) *owned = false;
    xcb_connection_t * const connection = xcb_connect(nullptr, nullptr);
    if (!connection || xcb_connection_has_error(connection)) {
        if (connection) xcb_disconnect(connection);
        return {};
    }
    QString text;
    const xcb_screen_t * const screen = xcb_setup_roots_iterator(xcb_get_setup(connection)).data;
    xcb_get_selection_owner_reply_t * const owner =
        xcb_get_selection_owner_reply(connection, xcb_get_selection_owner(connection, XCB_ATOM_PRIMARY), nullptr);
    const bool has_owner = owner && owner->owner != XCB_WINDOW_NONE;
    free(owner);
    if (owned) *owned = has_owner;
    if (has_owner && screen) {
        const xcb_window_t window = xcb_generate_id(connection);
        const uint32_t events[] = {XCB_EVENT_MASK_PROPERTY_CHANGE};
        xcb_create_window(connection, XCB_COPY_FROM_PARENT, window, screen->root, 0, 0, 1, 1, 0, XCB_WINDOW_CLASS_INPUT_ONLY,
                          XCB_COPY_FROM_PARENT, XCB_CW_EVENT_MASK, events);
        const xcb_atom_t utf8 = atom(connection, "UTF8_STRING");
        const xcb_atom_t incremental = atom(connection, "INCR");
        const xcb_atom_t property = atom(connection, "UTTS_SELECTION");
        xcb_convert_selection(connection, window, XCB_ATOM_PRIMARY, utf8, property, XCB_CURRENT_TIME);
        xcb_flush(connection);

        QElapsedTimer clock;
        clock.start();
        QByteArray bytes;
        bool in_pieces = false;
        bool done = false;
        while (!done) {
            xcb_generic_event_t * const event = next_event(connection, clock, timeout_ms);
            if (!event) break;
            const uint8_t kind = event->response_type & 0x7f;
            if (kind == XCB_SELECTION_NOTIFY) {
                const auto * const notify = reinterpret_cast<const xcb_selection_notify_event_t *>(event);
                if (notify->property == XCB_ATOM_NONE) {
                    done = true;  // the owner has no text to give
                } else {
                    xcb_atom_t type = XCB_ATOM_NONE;
                    const QByteArray value = take_property(connection, window, property, &type);
                    xcb_flush(connection);
                    if (type == incremental) {
                        in_pieces = true;  // a large selection: it comes piece by piece, each a change of the property
                    } else {
                        bytes = value;
                        done = true;
                    }
                }
            } else if (kind == XCB_PROPERTY_NOTIFY && in_pieces) {
                const auto * const change = reinterpret_cast<const xcb_property_notify_event_t *>(event);
                if (change->atom == property && change->state == XCB_PROPERTY_NEW_VALUE) {
                    const QByteArray piece = take_property(connection, window, property, nullptr);
                    xcb_flush(connection);
                    if (piece.isEmpty()) done = true;  // an empty piece ends it
                    else bytes += piece;
                }
            }
            free(event);
        }
        if (done) text = QString::fromUtf8(bytes);
        xcb_destroy_window(connection, window);
        xcb_flush(connection);
    }
    xcb_disconnect(connection);
    return text;
}

// The primary selection through the Wayland compositor, where a tool for that is installed and
// the compositor allows it.
QString wayland_primary_selection(int timeout_ms) {
    if (qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY")) return {};
    const QString tool = QStandardPaths::findExecutable(QStringLiteral("wl-paste"));
    if (tool.isEmpty()) return {};
    QProcess process;
    process.start(tool, {QStringLiteral("--primary"), QStringLiteral("--no-newline"), QStringLiteral("--type"), QStringLiteral("text/plain;charset=utf-8")});
    if (!process.waitForFinished(timeout_ms)) {
        process.kill();
        process.waitForFinished(500);
        return {};
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) return {};
    return QString::fromUtf8(process.readAllStandardOutput());
}

}  // namespace

Selection captureSelection(const CaptureOptions & options) {
    Selection selection;
    const int timeout = qMax(options.accessibility_timeout_ms, 200);
    selection.text = wayland_primary_selection(timeout);
    bool owned = false;
    if (selection.text.isEmpty() && !qEnvironmentVariableIsEmpty("DISPLAY")) selection.text = x_primary_selection(timeout, &owned);
    if (!selection.text.isEmpty()) {
        selection.method = Selection::Method::Primary;
    } else if (owned) {
        selection.note = QCoreApplication::translate("Selection", "The application did not give its selected text.");
    } else if (!qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY")) {
        selection.note = QCoreApplication::translate(
            "Selection", "Nothing is selected, or this desktop does not let a program in the background read the selection.");
    } else {
        selection.note = QCoreApplication::translate("Selection", "Nothing is selected.");
    }
    return selection;
}

// ---- What exists on Windows only ---------------------------------------------------------------
// The primary selection makes them unnecessary here: nothing is asked through accessibility, no
// keystroke is sent and the clipboard is never borrowed.

AccessibleText accessibleSelection(quintptr, int) {
    AccessibleText result;
    result.note = QCoreApplication::translate("Selection", "The selection is not read through accessibility on this system.");
    return result;
}

bool ClipboardSnapshot::capture() { return false; }
bool ClipboardSnapshot::restore() const { return false; }
bool isTerminalWindow(quintptr) { return false; }

QString copySelection(QString * note) {
    if (note) *note = QCoreApplication::translate("Selection", "No copy keystroke is sent on this system.");
    return {};
}

}  // namespace utts::reader
