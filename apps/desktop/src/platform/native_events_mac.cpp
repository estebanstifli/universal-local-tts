// macOS: system-wide shortcuts through the system's hot keys. The commands of a second copy come
// through a socket of the user's own, which macOS shares with Linux: instance_unix.cpp.
//
// A hot key is asked of the window server, which then gives the key to this program whatever
// application is in front. It needs no permission. It is asked "exclusively", which is the only
// way the system refuses a combination that is already taken, and it refuses it only when the
// other program asked the same way: most do not, and then both are given the combination and
// nothing tells this one. (Measured on macOS 15.)
//
// Qt names the keys the way the Mac keyboard does: its "Ctrl" is the Command key, its "Meta" is
// the Control key and its "Alt" is Option.
#include "native_events.h"

#include <QCoreApplication>
#include <QHash>

#include <memory>

#include <Carbon/Carbon.h>

#include "instance_unix.h"
#include "keys_mac.h"

namespace utts::reader {

namespace {

constexpr OSType kSignature = 'utts';

struct NamedKey {
    Qt::Key key;
    quint32 code;
};
constexpr NamedKey kNamedKeys[] = {
    {Qt::Key_Space, kVK_Space},         {Qt::Key_Delete, kVK_ForwardDelete}, {Qt::Key_Home, kVK_Home},
    {Qt::Key_End, kVK_End},             {Qt::Key_PageUp, kVK_PageUp},        {Qt::Key_PageDown, kVK_PageDown},
    {Qt::Key_Left, kVK_LeftArrow},      {Qt::Key_Right, kVK_RightArrow},     {Qt::Key_Up, kVK_UpArrow},
    {Qt::Key_Down, kVK_DownArrow},      {Qt::Key_Return, kVK_Return},        {Qt::Key_Enter, kVK_ANSI_KeypadEnter},
    {Qt::Key_Backspace, kVK_Delete},
};
// F1 to F20: the Mac keyboards have no more, and their codes are in no order.
constexpr quint32 kFunctionKeys[] = {kVK_F1,  kVK_F2,  kVK_F3,  kVK_F4,  kVK_F5,  kVK_F6,  kVK_F7,  kVK_F8,  kVK_F9,  kVK_F10,
                                     kVK_F11, kVK_F12, kVK_F13, kVK_F14, kVK_F15, kVK_F16, kVK_F17, kVK_F18, kVK_F19, kVK_F20};
constexpr quint32 kLetterKeys[] = {kVK_ANSI_A, kVK_ANSI_B, kVK_ANSI_C, kVK_ANSI_D, kVK_ANSI_E, kVK_ANSI_F, kVK_ANSI_G,
                                   kVK_ANSI_H, kVK_ANSI_I, kVK_ANSI_J, kVK_ANSI_K, kVK_ANSI_L, kVK_ANSI_M, kVK_ANSI_N,
                                   kVK_ANSI_O, kVK_ANSI_P, kVK_ANSI_Q, kVK_ANSI_R, kVK_ANSI_S, kVK_ANSI_T, kVK_ANSI_U,
                                   kVK_ANSI_V, kVK_ANSI_W, kVK_ANSI_X, kVK_ANSI_Y, kVK_ANSI_Z};
constexpr quint32 kDigitKeys[] = {kVK_ANSI_0, kVK_ANSI_1, kVK_ANSI_2, kVK_ANSI_3, kVK_ANSI_4,
                                  kVK_ANSI_5, kVK_ANSI_6, kVK_ANSI_7, kVK_ANSI_8, kVK_ANSI_9};

// The key that types `wanted` in a keyboard layout, or -1.
int key_in_layout(TISInputSourceRef source, UniChar wanted) {
    if (!source) return -1;
    const auto data = static_cast<CFDataRef>(TISGetInputSourceProperty(source, kTISPropertyUnicodeKeyLayoutData));
    if (!data) return -1;
    const auto * const layout = reinterpret_cast<const UCKeyboardLayout *>(CFDataGetBytePtr(data));
    // The keys of the main block come before those of the numeric keypad.
    for (UInt16 code = 0; code < 128; ++code) {
        UInt32 dead = 0;
        UniChar typed[4] = {};
        UniCharCount length = 0;
        if (UCKeyTranslate(layout, code, kUCKeyActionDisplay, 0, LMGetKbdType(), kUCKeyTranslateNoDeadKeysMask, &dead, 4, &length,
                           typed) == noErr &&
            length == 1 && typed[0] == wanted) {
            return code;
        }
    }
    return -1;
}

struct Held {
    EventHotKeyRef reference = nullptr;
    quint32 number = 0;
};

// What the events object keeps: the socket other copies talk to, and the hot keys it holds.
struct Private {
    std::unique_ptr<InstanceServer> server;
    QHash<int, Held> held;
};

Private * state(void * pointer) { return static_cast<Private *>(pointer); }

// Every hot key of this process, by the number the system gives back when its keys are pressed.
struct Registered {
    NativeEvents * owner = nullptr;
    int id = 0;
};
QHash<quint32, Registered> & registry() {
    static QHash<quint32, Registered> all;
    return all;
}
quint32 g_next_number = 1;

OSStatus pressed(EventHandlerCallRef, EventRef event, void *) {
    EventHotKeyID which{};
    if (GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID, nullptr, sizeof(which), nullptr, &which) != noErr ||
        which.signature != kSignature) {
        return eventNotHandledErr;
    }
    const auto found = registry().constFind(which.id);
    if (found == registry().cend()) return eventNotHandledErr;
    NativeEvents * const owner = found->owner;
    const int id = found->id;
    // After this handler has returned, and not at all when the owner is gone by then.
    QMetaObject::invokeMethod(owner, [owner, id] { owner->deliverHotkey(id); }, Qt::QueuedConnection);
    return noErr;
}

void listen_for_hot_keys() {
    static bool listening = false;
    if (listening) return;
    listening = true;
    const EventTypeSpec kind{kEventClassKeyboard, kEventHotKeyPressed};
    InstallApplicationEventHandler(&pressed, 1, &kind, nullptr, nullptr);
}

}  // namespace

int macAnsiKeyForCharacter(char16_t character) {
    if (character >= u'a' && character <= u'z') return static_cast<int>(kLetterKeys[character - u'a']);
    if (character >= u'0' && character <= u'9') return static_cast<int>(kDigitKeys[character - u'0']);
    return -1;
}

int macKeyForCharacter(char16_t character) {
    const TISInputSourceRef current = TISCopyCurrentKeyboardLayoutInputSource();
    int code = key_in_layout(current, character);
    if (current) CFRelease(current);
    if (code < 0) {
        const TISInputSourceRef latin = TISCopyCurrentASCIICapableKeyboardLayoutInputSource();
        code = key_in_layout(latin, character);
        if (latin) CFRelease(latin);
    }
    return code;
}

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
    const Qt::Key pressed_key = combination.key();
    const Qt::KeyboardModifiers held = combination.keyboardModifiers();

    int code = -1;
    bool stands_alone = false;  // a key that types nothing, so it may be a shortcut without modifiers
    if (pressed_key >= Qt::Key_A && pressed_key <= Qt::Key_Z) {
        const char16_t letter = static_cast<char16_t>(u'a' + (pressed_key - Qt::Key_A));
        code = macKeyForCharacter(letter);
        if (code < 0) code = macAnsiKeyForCharacter(letter);
    } else if (pressed_key >= Qt::Key_0 && pressed_key <= Qt::Key_9) {
        const char16_t digit = static_cast<char16_t>(u'0' + (pressed_key - Qt::Key_0));
        code = macKeyForCharacter(digit);
        if (code < 0) code = macAnsiKeyForCharacter(digit);
    } else if (pressed_key >= Qt::Key_F1 && pressed_key <= Qt::Key_F20) {
        code = static_cast<int>(kFunctionKeys[pressed_key - Qt::Key_F1]);
        stands_alone = true;
    } else {
        for (const NamedKey & named : kNamedKeys) {
            if (named.key == pressed_key) code = static_cast<int>(named.code);
        }
    }
    if (code < 0) {
        return fail(QCoreApplication::translate("Shortcut", "This key cannot be part of a system-wide shortcut."));
    }

    quint32 native = 0;
    if (held & Qt::ControlModifier) native |= cmdKey;
    if (held & Qt::MetaModifier) native |= controlKey;
    if (held & Qt::AltModifier) native |= optionKey;
    if (held & Qt::ShiftModifier) native |= shiftKey;
    // With Option, alone or with Shift, the keys of a Mac type other characters.
    if (!stands_alone && !(held & (Qt::ControlModifier | Qt::MetaModifier))) {
        return fail(QCoreApplication::translate("Shortcut", "Add Command or Control: without them this key is needed for typing."));
    }
    modifiers = native;
    key = static_cast<quint32>(code);
    return true;
}

NativeEvents::NativeEvents(const QString & instance, QObject * parent) : QObject(parent) {
    auto * const self = new Private;
    window_ = self;
    self->server = std::make_unique<InstanceServer>(instance, this, [this](const QStringList & arguments) { deliverArguments(arguments); });
}

NativeEvents::~NativeEvents() {
    Private * const self = state(window_);
    for (const Held & held : std::as_const(self->held)) {
        UnregisterEventHotKey(held.reference);
        registry().remove(held.number);
    }
    self->server->close();
    delete self;
}

bool NativeEvents::assign(int id, const QKeySequence & sequence, QString * error) {
    release(id);
    if (sequence.isEmpty()) return true;
    quint32 modifiers = 0;
    quint32 key = 0;
    if (!nativeShortcut(sequence, modifiers, key, error)) return false;
    listen_for_hot_keys();

    Held held;
    held.number = g_next_number++;
    const EventHotKeyID name{kSignature, held.number};
    const OSStatus status = RegisterEventHotKey(key, modifiers, name, GetApplicationEventTarget(), kEventHotKeyExclusive, &held.reference);
    if (status != noErr) {
        if (error) {
            *error = status == eventHotKeyExistsErr
                         ? tr("%1 is already in use by another program.").arg(sequence.toString(QKeySequence::NativeText))
                         : tr("The system refused %1 as a shortcut (error %2).").arg(sequence.toString(QKeySequence::NativeText)).arg(status);
        }
        return false;
    }
    registry().insert(held.number, Registered{this, id});
    state(window_)->held.insert(id, held);
    assigned_.insert(id, sequence);
    return true;
}

void NativeEvents::release(int id) {
    if (!assigned_.contains(id)) return;
    Private * const self = state(window_);
    const Held held = self->held.take(id);
    if (held.reference) UnregisterEventHotKey(held.reference);
    registry().remove(held.number);
    assigned_.remove(id);
}

QKeySequence NativeEvents::assigned(int id) const { return assigned_.value(id); }

}  // namespace utts::reader
