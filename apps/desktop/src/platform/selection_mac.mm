// macOS: the selected text of the application in front.
//
// First it is asked for through the accessibility interface, which changes nothing: the element
// with the keyboard says what is selected in it. Applications that do not expose their text that
// way (most browsers, until a screen reader is running) are sent Command+C instead, and the
// clipboard is put back the way it was.
//
// Both need the user's permission, the one called Accessibility in the system's privacy
// settings. Without it nothing is read, and the user is told where to give it.
#include "selection.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>

#include <atomic>
#include <memory>

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>

#include "keys_mac.h"

namespace utts::reader {

namespace {

QString permission_note() {
    return QCoreApplication::translate(
        "Selection", "Universal TTS Reader is not allowed to read the text of other applications yet. Allow it in "
                     "System Settings > Privacy & Security > Accessibility.");
}

// Whether the user gave the permission. Without it the system is asked, once in each run of
// the program, to show its own request, which leads to the place in the settings.
bool allowed(bool ask) {
    if (AXIsProcessTrusted()) return true;
    static std::atomic<bool> asked{false};
    if (ask && !asked.exchange(true)) {
        NSDictionary * const options = @{(__bridge NSString *)kAXTrustedCheckOptionPrompt : @YES};
        AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)options);
    }
    return false;
}

float seconds_left(const QElapsedTimer & clock, int timeout_ms) {
    return static_cast<float>(qMax<qint64>(timeout_ms - clock.elapsed(), 100)) / 1000.0f;
}

// The element with the keyboard in what `owner` stands for: the whole system, or an application.
AXUIElementRef focused_element(AXUIElementRef owner, float timeout, AXError * error) {
    AXUIElementSetMessagingTimeout(owner, timeout);
    CFTypeRef value = nullptr;
    const AXError result = AXUIElementCopyAttributeValue(owner, kAXFocusedUIElementAttribute, &value);
    if (error) *error = result;
    if (result != kAXErrorSuccess || !value) return nullptr;
    if (CFGetTypeID(value) != AXUIElementGetTypeID()) {
        CFRelease(value);
        return nullptr;
    }
    return static_cast<AXUIElementRef>(value);
}

// The key that types "c" on the keyboard layout in use. The system's keyboard services answer
// on the main thread only, and the selection is captured on another: the main thread is asked,
// and where it does not answer in time (it may be waiting for this very capture) the key of the
// U.S. layout is taken.
CGKeyCode copy_key() {
    if (NSThread.isMainThread) {
        const int code = macKeyForCharacter(u'c');
        return static_cast<CGKeyCode>(code >= 0 ? code : kVK_ANSI_C);
    }
    const auto answer = std::make_shared<std::atomic<int>>(-1);
    const dispatch_semaphore_t done = dispatch_semaphore_create(0);
    dispatch_async(dispatch_get_main_queue(), ^{
      answer->store(macKeyForCharacter(u'c'));
      dispatch_semaphore_signal(done);
    });
    dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 300 * NSEC_PER_MSEC));
    const int code = answer->load();
    return static_cast<CGKeyCode>(code >= 0 ? code : kVK_ANSI_C);
}

bool modifier_is_down() {
    const CGEventFlags flags = CGEventSourceFlagsState(kCGEventSourceStateCombinedSessionState);
    return (flags & (kCGEventFlagMaskShift | kCGEventFlagMaskControl | kCGEventFlagMaskAlternate | kCGEventFlagMaskCommand)) != 0;
}

}  // namespace

AccessibleText accessibleSelection(quintptr window, int timeout_ms) {
    AccessibleText result;
    if (!allowed(false)) {
        result.note = permission_note();
        return result;
    }
    @autoreleasepool {
        QElapsedTimer clock;
        clock.start();
        // `window` names an application here, by the number of its process.
        pid_t application = static_cast<pid_t>(window);
        AXUIElementRef element = nullptr;
        AXError error = kAXErrorSuccess;
        if (application == 0) {
            const AXUIElementRef system = AXUIElementCreateSystemWide();
            element = focused_element(system, seconds_left(clock, timeout_ms), &error);
            CFRelease(system);
            // The system does not always know which element has the keyboard; the application
            // in front does.
            if (!element) application = NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier;
        }
        if (!element && application > 0) {
            const AXUIElementRef front = AXUIElementCreateApplication(application);
            element = focused_element(front, seconds_left(clock, timeout_ms), &error);
            CFRelease(front);
        }
        if (!element) {
            result.note = error == kAXErrorCannotComplete
                              ? QCoreApplication::translate("Selection", "The application in front did not answer.")
                              : QCoreApplication::translate("Selection", "Nothing in the application in front has the keyboard.");
            return result;
        }
        AXUIElementSetMessagingTimeout(element, seconds_left(clock, timeout_ms));
        CFTypeRef selected = nullptr;
        error = AXUIElementCopyAttributeValue(element, kAXSelectedTextAttribute, &selected);
        if (error == kAXErrorSuccess && selected && CFGetTypeID(selected) == CFStringGetTypeID()) {
            result.exposed = true;
            result.selection = QString::fromCFString(static_cast<CFStringRef>(selected));
        } else {
            result.note = QCoreApplication::translate("Selection", "The application does not expose its selected text.");
        }
        if (selected) CFRelease(selected);
        CFRelease(element);
    }
    return result;
}

// ---- The clipboard ------------------------------------------------------------------------------

bool ClipboardSnapshot::capture() {
    formats_.clear();
    @autoreleasepool {
        unsigned index = 0;
        for (NSPasteboardItem * item in NSPasteboard.generalPasteboard.pasteboardItems) {
            for (NSPasteboardType type in item.types) {
                NSData * const data = [item dataForType:type];
                if (!data) continue;
                Format format;
                format.id = index;  // which of the items of the clipboard it belongs to
                format.name = QString::fromNSString(type);
                format.data = QByteArray::fromNSData(data);
                formats_.push_back(std::move(format));
            }
            ++index;
        }
    }
    return true;
}

bool ClipboardSnapshot::restore() const {
    @autoreleasepool {
        NSPasteboard * const board = NSPasteboard.generalPasteboard;
        [board clearContents];
        if (formats_.empty()) return true;
        NSMutableArray<NSPasteboardItem *> * const items = [NSMutableArray array];
        NSPasteboardItem * item = nil;
        unsigned index = 0;
        for (const Format & format : formats_) {
            if (!item || format.id != index) {
                item = [[NSPasteboardItem alloc] init];
                [items addObject:item];
                index = format.id;
            }
            [item setData:format.data.toNSData() forType:format.name.toNSString()];
        }
        return [board writeObjects:items];
    }
}

// Command+C copies in the terminals of a Mac as it does everywhere else.
bool isTerminalWindow(quintptr) { return false; }

QString copySelection(QString * note) {
    const auto none = [note](const QString & why) {
        if (note) *note = why;
        return QString();
    };
    if (!allowed(false)) return none(permission_note());
    @autoreleasepool {
        NSPasteboard * const board = NSPasteboard.generalPasteboard;
        ClipboardSnapshot before;
        before.capture();

        // The user may still be holding the keys of the shortcut that brought us here, and they
        // would turn the copy keystroke into something else. They get a moment to let go.
        QElapsedTimer waited;
        waited.start();
        while (waited.elapsed() < 600 && modifier_is_down()) QThread::msleep(10);

        const CGKeyCode key = copy_key();
        const NSInteger changes = board.changeCount;
        const CGEventSourceRef source = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
        const CGEventRef down = CGEventCreateKeyboardEvent(source, key, true);
        const CGEventRef up = CGEventCreateKeyboardEvent(source, key, false);
        if (!down || !up) {
            if (down) CFRelease(down);
            if (up) CFRelease(up);
            if (source) CFRelease(source);
            return none(QStringLiteral("the system refused the keystroke"));
        }
        // The event says which modifiers go with it, whatever keys are really down.
        CGEventSetFlags(down, kCGEventFlagMaskCommand);
        CGEventSetFlags(up, kCGEventFlagMaskCommand);
        CGEventPost(kCGHIDEventTap, down);
        QThread::msleep(20);
        CGEventPost(kCGHIDEventTap, up);
        CFRelease(down);
        CFRelease(up);
        if (source) CFRelease(source);

        bool copied = false;
        for (int waited_ms = 0; waited_ms < 600 && !copied; waited_ms += 10) {
            QThread::msleep(10);
            copied = board.changeCount != changes;
        }
        if (!copied) return none(QStringLiteral("the application copied nothing"));

        QThread::msleep(30);  // applications fill in the formats one after another
        const QString text = QString::fromNSString([board stringForType:NSPasteboardTypeString]);
        before.restore();
        if (text.trimmed().isEmpty()) return none(QStringLiteral("what the application copied is not text"));
        return text;
    }
}

Selection captureSelection(const CaptureOptions & options) {
    Selection selection;
    if (!allowed(true)) {
        selection.note = permission_note();
        return selection;
    }
    bool exposed = false;
    if (options.accessibility) {
        const AccessibleText accessible = accessibleSelection(0, options.accessibility_timeout_ms);
        exposed = accessible.exposed;
        selection.note = accessible.note;
        if (!accessible.selection.isEmpty()) {
            selection.text = accessible.selection;
            selection.method = Selection::Method::Accessibility;
            return selection;
        }
    }
    // An application that exposes its text and reports no selection has none: copying there
    // would at best do nothing, and in some editors it copies the whole line.
    if (exposed || !options.copy_fallback) {
        if (exposed) selection.note = QCoreApplication::translate("Selection", "Nothing is selected.");
        return selection;
    }

    QString note;
    const QString copied = copySelection(&note);
    if (!copied.isEmpty()) {
        selection.text = copied;
        selection.method = Selection::Method::Copy;
        selection.note.clear();
    } else {
        selection.note = note;
    }
    return selection;
}

}  // namespace utts::reader
