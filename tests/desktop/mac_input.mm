// macOS: keys and clicks typed as events of the keyboard and the mouse, and what else the tests
// ask of the window system, for the tests that need things to happen for real.

#include <QThread>

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>

#include "support.h"

namespace desktoptest {

namespace {

CGEventFlags modifier_flag(quint32 key) {
    switch (key) {
    case kVK_Command:
    case kVK_RightCommand: return kCGEventFlagMaskCommand;
    case kVK_Option:
    case kVK_RightOption: return kCGEventFlagMaskAlternate;
    case kVK_Control:
    case kVK_RightControl: return kCGEventFlagMaskControl;
    case kVK_Shift:
    case kVK_RightShift: return kCGEventFlagMaskShift;
    default: return 0;
    }
}

// The function keys and the arrows are typed with this flag by a real keyboard, and the system
// does not take them for a shortcut without it. (Measured on macOS 15.)
bool is_function_key(quint32 key) {
    switch (key) {
    case kVK_F1: case kVK_F2: case kVK_F3: case kVK_F4: case kVK_F5: case kVK_F6: case kVK_F7: case kVK_F8:
    case kVK_F9: case kVK_F10: case kVK_F11: case kVK_F12: case kVK_F13: case kVK_F14: case kVK_F15: case kVK_F16:
    case kVK_F17: case kVK_F18: case kVK_F19: case kVK_F20:
    case kVK_LeftArrow: case kVK_RightArrow: case kVK_UpArrow: case kVK_DownArrow:
    case kVK_Home: case kVK_End: case kVK_PageUp: case kVK_PageDown: case kVK_ForwardDelete:
        return true;
    default: return false;
    }
}

bool post(CGEventSourceRef source, quint32 key, bool down, CGEventFlags flags) {
    const CGEventRef event = CGEventCreateKeyboardEvent(source, static_cast<CGKeyCode>(key), down);
    if (!event) return false;
    CGEventSetFlags(event, flags);
    CGEventPost(kCGHIDEventTap, event);
    CFRelease(event);
    QThread::msleep(15);
    return true;
}

}  // namespace

bool may_control_the_computer() { return AXIsProcessTrusted() && CGPreflightPostEventAccess(); }

bool type_keys(const std::vector<quint32> & keys) {
    if (!may_control_the_computer()) return false;
    const CGEventSourceRef source = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    CGEventFlags flags = 0;
    bool sent = true;
    for (const quint32 key : keys) {
        const CGEventFlags modifier = modifier_flag(key);
        flags |= modifier;
        sent = post(source, key, true, modifier ? flags : flags | (is_function_key(key) ? kCGEventFlagMaskSecondaryFn : 0)) && sent;
    }
    QThread::msleep(30);
    for (auto it = keys.rbegin(); it != keys.rend(); ++it) {
        const CGEventFlags modifier = modifier_flag(*it);
        if (modifier) flags &= ~modifier;
        sent = post(source, *it, false, modifier ? flags : flags | (is_function_key(*it) ? kCGEventFlagMaskSecondaryFn : 0)) && sent;
    }
    if (source) CFRelease(source);
    return sent;
}

bool click_at(const QPoint & position) {
    if (!may_control_the_computer()) return false;
    const CGPoint point = CGPointMake(position.x(), position.y());
    const CGEventRef move = CGEventCreateMouseEvent(nullptr, kCGEventMouseMoved, point, kCGMouseButtonLeft);
    const CGEventRef down = CGEventCreateMouseEvent(nullptr, kCGEventLeftMouseDown, point, kCGMouseButtonLeft);
    const CGEventRef up = CGEventCreateMouseEvent(nullptr, kCGEventLeftMouseUp, point, kCGMouseButtonLeft);
    const bool made = move && down && up;
    if (made) {
        CGEventPost(kCGHIDEventTap, move);
        QThread::msleep(30);
        CGEventPost(kCGHIDEventTap, down);
        QThread::msleep(30);
        CGEventPost(kCGHIDEventTap, up);
    }
    if (move) CFRelease(move);
    if (down) CFRelease(down);
    if (up) CFRelease(up);
    return made;
}

void ask_to_close(quintptr window) {
    // What the red button of the window does.
    NSView * const view = (__bridge NSView *)reinterpret_cast<void *>(window);
    [view.window performClose:nil];
}

qint64 frontmost_application() { return NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier; }

void send_reopen() {
    NSAppleEventDescriptor * const event = [NSAppleEventDescriptor appleEventWithEventClass:kCoreEventClass
                                                                                    eventID:kAEReopenApplication
                                                                           targetDescriptor:NSAppleEventDescriptor.currentProcessDescriptor
                                                                                   returnID:kAutoGenerateReturnID
                                                                              transactionID:kAnyTransactionID];
    [event sendEventWithOptions:NSAppleEventSendNoReply timeout:5 error:nil];
}

bool stays_when_inactive(quintptr view) {
    NSView * const native = (__bridge NSView *)reinterpret_cast<void *>(view);
    return native.window != nil && !native.window.hidesOnDeactivate;
}

bool is_on_screen(quintptr view) {
    NSView * const native = (__bridge NSView *)reinterpret_cast<void *>(view);
    return native.window != nil && native.window.isVisible;
}

QString describe_window(quintptr view) {
    NSView * const native = (__bridge NSView *)reinterpret_cast<void *>(view);
    NSWindow * const window = native.window;
    if (!window) return QStringLiteral("no window");
    return QStringLiteral("%1, style mask 0x%2, %3, level %4")
        .arg(QString::fromNSString(NSStringFromClass(window.class)))
        .arg(static_cast<qulonglong>(window.styleMask), 0, 16)
        .arg((window.styleMask & NSWindowStyleMaskNonactivatingPanel) ? QStringLiteral("a panel that does not activate") : QStringLiteral("activating"))
        .arg(static_cast<qlonglong>(window.level));
}

// ---- The application in front -------------------------------------------------------------------
// The machine the tests run on has nobody at work in it; the application that was in front is
// given its place back all the same.

Foreground::Foreground(quintptr window) : window_(window), previous_(static_cast<quintptr>(frontmost_application())) {
    NSView * const view = (__bridge NSView *)reinterpret_cast<void *>(window);
    // Since macOS 14 an application that asks to come to the front is only heard when the one
    // in front gives way. The accessibility interface, which acts for the person at the
    // keyboard, can put an application in front, and the tests have its permission.
    if (!NSApp.isActive && AXIsProcessTrusted()) {
        const AXUIElementRef self = AXUIElementCreateApplication(NSRunningApplication.currentApplication.processIdentifier);
        AXUIElementSetAttributeValue(self, kAXFrontmostAttribute, kCFBooleanTrue);
        CFRelease(self);
    }
    [NSApp activateIgnoringOtherApps:YES];
    [view.window makeKeyAndOrderFront:nil];
    wait_until([this] { return held(); }, 5000);
}

Foreground::~Foreground() {
    if (previous_ == 0 || previous_ == static_cast<quintptr>(NSRunningApplication.currentApplication.processIdentifier)) return;
    NSRunningApplication * const previous = [NSRunningApplication runningApplicationWithProcessIdentifier:static_cast<pid_t>(previous_)];
    [previous activateWithOptions:0];
}

bool Foreground::held() const {
    NSView * const view = (__bridge NSView *)reinterpret_cast<void *>(window_);
    return NSApp.isActive && view.window.isKeyWindow;
}

}  // namespace desktoptest
