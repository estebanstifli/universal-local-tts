#include "native_events.h"

#include <QCoreApplication>
#include <QThread>

#include <windows.h>

namespace utts::reader {

namespace {

const wchar_t kWindowClass[] = L"UniversalTTSReaderEvents";
constexpr ULONG_PTR kArgumentsTag = 0x55545453;  // "UTTS": marks our WM_COPYDATA messages
constexpr qsizetype kMaxArgumentBytes = 64 * 1024;

std::wstring window_name(const QString & instance) {
    return (QStringLiteral("utts-reader-") + instance).toStdWString();
}

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    auto * const self = reinterpret_cast<NativeEvents *>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (self && message == WM_HOTKEY) {
        self->deliverHotkey(static_cast<int>(wparam));
        return 0;
    }
    if (self && message == WM_COPYDATA) {
        const auto * const data = reinterpret_cast<const COPYDATASTRUCT *>(lparam);
        // Any program of this user can send this message: only the expected shape is accepted,
        // and what arrives is treated as command-line arguments, nothing more.
        if (!data || data->dwData != kArgumentsTag || !data->lpData || data->cbData == 0 ||
            data->cbData > static_cast<DWORD>(kMaxArgumentBytes)) {
            return FALSE;
        }
        const QByteArray bytes(static_cast<const char *>(data->lpData), static_cast<qsizetype>(data->cbData));
        QStringList arguments;
        for (const QByteArray & part : bytes.split('\0')) arguments.append(QString::fromUtf8(part));
        self->deliverArguments(arguments);
        return TRUE;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

void register_window_class() {
    static bool registered = false;
    if (registered) return;
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = window_proc;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = kWindowClass;
    RegisterClassExW(&window_class);
    registered = true;
}

struct NamedKey {
    Qt::Key key;
    UINT virtual_key;
};
constexpr NamedKey kNamedKeys[] = {
    {Qt::Key_Space, VK_SPACE},           {Qt::Key_Insert, VK_INSERT},
    {Qt::Key_Delete, VK_DELETE},         {Qt::Key_Home, VK_HOME},
    {Qt::Key_End, VK_END},               {Qt::Key_PageUp, VK_PRIOR},
    {Qt::Key_PageDown, VK_NEXT},         {Qt::Key_Left, VK_LEFT},
    {Qt::Key_Right, VK_RIGHT},           {Qt::Key_Up, VK_UP},
    {Qt::Key_Down, VK_DOWN},             {Qt::Key_Return, VK_RETURN},
    {Qt::Key_Enter, VK_RETURN},          {Qt::Key_Backspace, VK_BACK},
    {Qt::Key_Pause, VK_PAUSE},           {Qt::Key_MediaTogglePlayPause, VK_MEDIA_PLAY_PAUSE},
    {Qt::Key_MediaPlay, VK_MEDIA_PLAY_PAUSE}, {Qt::Key_MediaStop, VK_MEDIA_STOP},
    {Qt::Key_MediaNext, VK_MEDIA_NEXT_TRACK}, {Qt::Key_MediaPrevious, VK_MEDIA_PREV_TRACK},
};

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

    UINT virtual_key = 0;
    bool stands_alone = false;  // a key that types nothing, so it may be a shortcut without modifiers
    if (pressed >= Qt::Key_A && pressed <= Qt::Key_Z) {
        virtual_key = static_cast<UINT>('A' + (pressed - Qt::Key_A));
    } else if (pressed >= Qt::Key_0 && pressed <= Qt::Key_9) {
        virtual_key = static_cast<UINT>('0' + (pressed - Qt::Key_0));
    } else if (pressed >= Qt::Key_F1 && pressed <= Qt::Key_F24) {
        virtual_key = static_cast<UINT>(VK_F1 + (pressed - Qt::Key_F1));
        stands_alone = true;
    } else {
        for (const NamedKey & named : kNamedKeys) {
            if (named.key != pressed) continue;
            virtual_key = named.virtual_key;
            stands_alone = pressed == Qt::Key_Pause || (virtual_key >= VK_MEDIA_NEXT_TRACK && virtual_key <= VK_MEDIA_PLAY_PAUSE);
        }
    }
    if (virtual_key == 0) {
        return fail(QCoreApplication::translate("Shortcut", "This key cannot be part of a system-wide shortcut."));
    }

    UINT native = MOD_NOREPEAT;
    if (held & Qt::ControlModifier) native |= MOD_CONTROL;
    if (held & Qt::AltModifier) native |= MOD_ALT;
    if (held & Qt::ShiftModifier) native |= MOD_SHIFT;
    if (held & Qt::MetaModifier) native |= MOD_WIN;
    if (!stands_alone && !(held & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))) {
        return fail(QCoreApplication::translate(
            "Shortcut", "Add Ctrl, Alt or the Windows key: on its own this key is needed for typing."));
    }
    modifiers = native;
    key = virtual_key;
    return true;
}

NativeEvents::NativeEvents(const QString & instance, QObject * parent) : QObject(parent) {
    register_window_class();
    // A top-level window that is never shown. It owns the shortcuts, so they keep arriving while
    // a system dialog runs its own message loop, and other copies find it by its name.
    const HWND window = CreateWindowExW(0, kWindowClass, window_name(instance).c_str(), WS_OVERLAPPED, 0, 0, 0, 0,
                                        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (window) SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    window_ = window;
}

NativeEvents::~NativeEvents() {
    const HWND window = static_cast<HWND>(window_);
    if (!window) return;
    for (auto it = assigned_.cbegin(); it != assigned_.cend(); ++it) UnregisterHotKey(window, it.key());
    SetWindowLongPtrW(window, GWLP_USERDATA, 0);
    DestroyWindow(window);
}

bool NativeEvents::assign(int id, const QKeySequence & sequence, QString * error) {
    release(id);
    if (sequence.isEmpty()) return true;
    quint32 modifiers = 0;
    quint32 key = 0;
    if (!nativeShortcut(sequence, modifiers, key, error)) return false;
    const HWND window = static_cast<HWND>(window_);
    if (!window || !RegisterHotKey(window, id, modifiers, key)) {
        if (error) {
            const DWORD code = GetLastError();
            *error = code == ERROR_HOTKEY_ALREADY_REGISTERED
                         ? tr("%1 is already in use by another program.").arg(sequence.toString(QKeySequence::NativeText))
                         : tr("The system refused %1 (error %2).").arg(sequence.toString(QKeySequence::NativeText)).arg(code);
        }
        return false;
    }
    assigned_.insert(id, sequence);
    return true;
}

void NativeEvents::release(int id) {
    if (!assigned_.contains(id)) return;
    UnregisterHotKey(static_cast<HWND>(window_), id);
    assigned_.remove(id);
}

QKeySequence NativeEvents::assigned(int id) const { return assigned_.value(id); }

bool NativeEvents::sendToRunning(const QString & instance, const QStringList & arguments, int wait_ms) {
    const std::wstring name = window_name(instance);
    HWND window = nullptr;
    for (int waited = 0;; waited += 50) {
        window = FindWindowW(kWindowClass, name.c_str());
        if (window || waited >= wait_ms) break;
        QThread::msleep(50);
    }
    if (!window) return false;
    QByteArray bytes;
    for (const QString & argument : arguments) {
        if (!bytes.isEmpty()) bytes.append('\0');
        bytes.append(argument.toUtf8());
    }
    if (bytes.isEmpty()) bytes.append("--show");
    if (bytes.size() > kMaxArgumentBytes) return false;
    COPYDATASTRUCT data{};
    data.dwData = kArgumentsTag;
    data.cbData = static_cast<DWORD>(bytes.size());
    data.lpData = bytes.data();
    DWORD_PTR result = 0;
    // The running copy may bring a window to the front in answer: it needs our permission.
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    AllowSetForegroundWindow(process);
    return SendMessageTimeoutW(window, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data), SMTO_ABORTIFHUNG, 5000, &result) != 0 &&
           result != 0;
}

SingleInstance::SingleInstance(const QString & instance) {
    const std::wstring name = (QStringLiteral("Local\\UniversalTTSReader-") + instance).toStdWString();
    const HANDLE mutex = CreateMutexW(nullptr, TRUE, name.c_str());
    if (!mutex) return;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mutex);
        return;
    }
    mutex_ = mutex;
    acquired_ = true;
}

SingleInstance::~SingleInstance() {
    if (!mutex_) return;
    ReleaseMutex(static_cast<HANDLE>(mutex_));
    CloseHandle(static_cast<HANDLE>(mutex_));
}

}  // namespace utts::reader
