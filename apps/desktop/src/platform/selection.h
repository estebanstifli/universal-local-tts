// Reading the text that is selected in whatever application the user is working in.
//
// First the selection is asked for through the accessibility interface of the system, which
// changes nothing. Applications that do not expose their text that way are sent the copy
// keystroke instead, and the clipboard is put back the way it was.
#pragma once

#include <QByteArray>
#include <QString>

#include <vector>

namespace utts::reader {

struct Selection {
    // Primary: the X11 primary selection, which is how Linux gives the selected text.
    enum class Method { None, Accessibility, Copy, Primary };
    QString text;
    Method method = Method::None;
    QString note;  // when nothing was captured: why
};

struct CaptureOptions {
    bool accessibility = true;
    // Send the copy keystroke when the application does not expose its text.
    bool copy_fallback = true;
    int accessibility_timeout_ms = 1500;
};

// The selection of the application in the foreground. Blocks for up to a second or two: call it
// off the GUI thread.
Selection captureSelection(const CaptureOptions & options = {});

// ---- The parts, on their own for the tests -----------------------------------------------------

struct AccessibleText {
    bool exposed = false;  // the element, or one above it, exposes its text
    QString selection;
    QString note;
};
// The selection of a window (a native window handle; on macOS, the process number of an
// application), or of the element with the keyboard focus when `window` is 0.
AccessibleText accessibleSelection(quintptr window, int timeout_ms);

// The whole clipboard, format by format, to put it back after borrowing it.
class ClipboardSnapshot {
public:
    bool capture();
    bool restore() const;
    size_t formatCount() const { return formats_.size(); }

private:
    struct Format {
        unsigned id = 0;
        QString name;  // macOS names its formats, and `id` is the item of the clipboard
        QByteArray data;
    };
    std::vector<Format> formats_;
};

// A window in which the copy keystroke must not be sent: in a terminal Ctrl+C interrupts the
// running program, and terminals expose their selection through accessibility anyway.
bool isTerminalWindow(quintptr window);

// Copies the selection of the foreground window with a synthetic Ctrl+Insert (Command+C on
// macOS) and returns the text, restoring the clipboard. Used by captureSelection(); `note` says
// why nothing came back.
QString copySelection(QString * note);

}  // namespace utts::reader
