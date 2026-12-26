#include "selection.h"

#include <QElapsedTimer>
#include <QThread>

#include <algorithm>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <future>
#include <memory>
#include <string>
#include <thread>

#include <windows.h>

#include <objbase.h>
#include <oleauto.h>
#include <uiautomation.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace utts::reader {

namespace {

// More than anyone listens to in one go, and a bound on what one request can ask of a program.
constexpr int kMaxSelectionChars = 2'000'000;
constexpr qsizetype kMaxClipboardFormatBytes = 256ll * 1024 * 1024;

// ---- Accessibility (UI Automation) ------------------------------------------------------------

// One look at the element with the focus (or at `window`) and the ones above it.
AccessibleText look_for_selection(IUIAutomation * automation, HWND window) {
    AccessibleText result;
    ComPtr<IUIAutomationElement> element;
    const HRESULT found = window ? automation->ElementFromHandle(window, &element) : automation->GetFocusedElement(&element);
    if (FAILED(found) || !element) {
        result.note = QStringLiteral("no element has the keyboard focus");
        return result;
    }
    // What is typed into a password box is never read, by any means.
    BOOL password = FALSE;
    if (SUCCEEDED(element->get_CurrentIsPassword(&password)) && password) {
        result.exposed = true;  // so that the copy keystroke is not tried either
        result.note = QStringLiteral("password fields are not read");
        return result;
    }
    ComPtr<IUIAutomationTreeWalker> walker;
    automation->get_ControlViewWalker(&walker);

    // The focused element, or the nearest one above it that holds a selection: in a browser the
    // focus may sit on a link inside the document that owns the text.
    for (int depth = 0; element && depth < 8; ++depth) {
        ComPtr<IUIAutomationTextPattern> pattern;
        if (SUCCEEDED(element->GetCurrentPatternAs(UIA_TextPatternId, IID_PPV_ARGS(&pattern))) && pattern) {
            result.exposed = true;
            ComPtr<IUIAutomationTextRangeArray> ranges;
            int count = 0;
            if (SUCCEEDED(pattern->GetSelection(&ranges)) && ranges) ranges->get_Length(&count);
            QString text;
            for (int i = 0; i < count; ++i) {
                ComPtr<IUIAutomationTextRange> range;
                if (FAILED(ranges->GetElement(i, &range)) || !range) continue;
                BSTR raw = nullptr;
                if (SUCCEEDED(range->GetText(kMaxSelectionChars, &raw)) && raw) {
                    if (!text.isEmpty()) text += QLatin1Char('\n');
                    text += QString::fromWCharArray(raw, static_cast<qsizetype>(SysStringLen(raw)));
                    SysFreeString(raw);
                }
            }
            if (!text.trimmed().isEmpty()) {
                result.selection = text;
                return result;
            }
        }
        if (!walker) break;
        ComPtr<IUIAutomationElement> parent;
        if (FAILED(walker->GetParentElement(element.Get(), &parent))) break;
        element = parent;
    }
    result.note = result.exposed ? QStringLiteral("nothing is selected")
                                 : QStringLiteral("the application does not expose its text");
    return result;
}

// Edge, Chrome and the applications built on them (Electron) share these window classes.
bool is_chromium_window(HWND window) {
    wchar_t name[64] = {};
    if (!window || GetClassNameW(window, name, 64) == 0) return false;
    return wcsncmp(name, L"Chrome_", 7) == 0;
}

AccessibleText read_accessible_selection(HWND window) {
    AccessibleText result;
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    struct Uninitialize {
        bool needed;
        ~Uninitialize() {
            if (needed) CoUninitialize();
        }
    } uninitialize{SUCCEEDED(initialized)};

    // The newer of the two client objects first. It is the one that serves the classic Windows
    // text box (Notepad's, and most of the dialogs') through a provider with text ranges; with
    // the older one those boxes only give their whole content.
    ComPtr<IUIAutomation> automation;
    if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&automation))) &&
        FAILED(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&automation)))) {
        result.note = QStringLiteral("UI Automation is not available");
        return result;
    }
    result = look_for_selection(automation.Get(), window);
    // A browser builds what it tells accessibility clients when the first of them asks, so the
    // first answer has no text in it. It is asked again a few times, a moment apart.
    const HWND target = window ? window : GetForegroundWindow();
    for (int again = 0; again < 4 && !result.exposed && is_chromium_window(target); ++again) {
        Sleep(150);
        result = look_for_selection(automation.Get(), window);
    }
    return result;
}

// ---- Clipboard --------------------------------------------------------------------------------

bool open_clipboard() {
    for (int attempt = 0; attempt < 20; ++attempt) {
        if (OpenClipboard(nullptr)) return true;
        Sleep(15);  // another program is looking at it right now
    }
    return false;
}

// Formats whose data is a handle to something other than a block of memory, and cannot be
// copied as bytes. The system rebuilds the bitmap ones from the device-independent bitmap.
bool is_handle_format(UINT format) {
    switch (format) {
    case CF_BITMAP:
    case CF_PALETTE:
    case CF_METAFILEPICT:
    case CF_ENHMETAFILE:
    case CF_OWNERDISPLAY:
    case CF_DSPBITMAP:
    case CF_DSPMETAFILEPICT:
    case CF_DSPENHMETAFILE:
        return true;
    default:
        return (format >= CF_PRIVATEFIRST && format <= CF_PRIVATELAST) ||
               (format >= CF_GDIOBJFIRST && format <= CF_GDIOBJLAST);
    }
}

QString clipboard_text() {
    QString text;
    if (!open_clipboard()) return text;
    if (const HANDLE handle = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto * const data = static_cast<const wchar_t *>(GlobalLock(handle))) {
            const size_t capacity = GlobalSize(handle) / sizeof(wchar_t);
            text = QString::fromWCharArray(data, static_cast<qsizetype>(wcsnlen(data, capacity)));
            GlobalUnlock(handle);
        }
    }
    CloseClipboard();
    return text;
}

bool key_is_down(int virtual_key) { return (GetAsyncKeyState(virtual_key) & 0x8000) != 0; }

void add_key(std::vector<INPUT> & inputs, WORD virtual_key, bool down, bool extended = false) {
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = virtual_key;
    input.ki.dwFlags = (down ? 0 : KEYEVENTF_KEYUP) | (extended ? KEYEVENTF_EXTENDEDKEY : 0);
    inputs.push_back(input);
}

std::wstring class_name(HWND window) {
    wchar_t name[128] = L"";
    GetClassNameW(window, name, 128);
    return name;
}

std::wstring process_name(HWND window) {
    DWORD process_id = 0;
    GetWindowThreadProcessId(window, &process_id);
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process_id);
    if (!process) return {};
    wchar_t path[MAX_PATH] = L"";
    DWORD length = MAX_PATH;
    const BOOL ok = QueryFullProcessImageNameW(process, 0, path, &length);
    CloseHandle(process);
    if (!ok) return {};
    std::wstring name(path, length);
    const size_t slash = name.find_last_of(L"\\/");
    if (slash != std::wstring::npos) name.erase(0, slash + 1);
    std::transform(name.begin(), name.end(), name.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    return name;
}

}  // namespace

AccessibleText accessibleSelection(quintptr window, int timeout_ms) {
    // The question goes to another program, which may take its time or never answer. It is asked
    // from a thread of its own, and after the timeout nobody waits for the answer any more.
    auto promise = std::make_shared<std::promise<AccessibleText>>();
    std::future<AccessibleText> answer = promise->get_future();
    std::thread([promise, window] {
        AccessibleText result;
        try {
            result = read_accessible_selection(reinterpret_cast<HWND>(window));
        } catch (...) {
            result.note = QStringLiteral("UI Automation failed");
        }
        promise->set_value(std::move(result));
    }).detach();
    if (answer.wait_for(std::chrono::milliseconds(timeout_ms)) != std::future_status::ready) {
        AccessibleText late;
        late.note = QStringLiteral("the application did not answer in time");
        return late;
    }
    return answer.get();
}

bool ClipboardSnapshot::capture() {
    formats_.clear();
    if (!open_clipboard()) return false;
    for (UINT format = EnumClipboardFormats(0); format != 0; format = EnumClipboardFormats(format)) {
        if (is_handle_format(format)) continue;
        const HANDLE handle = GetClipboardData(format);
        if (!handle) continue;
        const SIZE_T size = GlobalSize(handle);
        if (size == 0 || size > static_cast<SIZE_T>(kMaxClipboardFormatBytes)) continue;
        const void * const data = GlobalLock(handle);
        if (!data) continue;
        formats_.push_back(Format{format, QByteArray(static_cast<const char *>(data), static_cast<qsizetype>(size))});
        GlobalUnlock(handle);
    }
    CloseClipboard();
    return true;
}

bool ClipboardSnapshot::restore() const {
    if (!open_clipboard()) return false;
    EmptyClipboard();
    const auto put = [](UINT format, const void * data, size_t size) {
        const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, size);
        if (!memory) return;
        if (void * const target = GlobalLock(memory)) {
            memcpy(target, data, size);
            GlobalUnlock(memory);
            if (SetClipboardData(format, memory)) return;  // the clipboard owns it now
        }
        GlobalFree(memory);
    };
    for (const Format & format : formats_) put(format.id, format.data.constData(), static_cast<size_t>(format.data.size()));
    if (!formats_.empty()) {
        // This is the old content coming back, not something the user copied: clipboard
        // histories and cloud clipboards are asked to leave it alone.
        const DWORD no = 0;
        put(RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing"), &no, sizeof(no));
        put(RegisterClipboardFormatW(L"CanIncludeInClipboardHistory"), &no, sizeof(no));
        put(RegisterClipboardFormatW(L"CanUploadToCloudClipboard"), &no, sizeof(no));
    }
    CloseClipboard();
    return true;
}

bool isTerminalWindow(quintptr window_handle) {
    const HWND window = reinterpret_cast<HWND>(window_handle);
    if (!window) return false;
    static const wchar_t * const kClasses[] = {L"ConsoleWindowClass", L"CASCADIA_HOSTING_WINDOW_CLASS", L"mintty",
                                               L"VirtualConsoleClass", L"PuTTY", L"KiTTY"};
    const std::wstring name = class_name(window);
    for (const wchar_t * const candidate : kClasses) {
        if (name == candidate) return true;
    }
    static const wchar_t * const kPrograms[] = {L"windowsterminal.exe", L"conhost.exe",   L"openconsole.exe", L"cmd.exe",
                                                L"powershell.exe",      L"pwsh.exe",      L"wezterm-gui.exe", L"alacritty.exe",
                                                L"mintty.exe",          L"putty.exe",     L"kitty.exe",       L"conemu64.exe",
                                                L"conemu.exe",          L"tabby.exe",     L"hyper.exe",       L"mobaxterm.exe"};
    const std::wstring program = process_name(window);
    for (const wchar_t * const candidate : kPrograms) {
        if (program == candidate) return true;
    }
    return false;
}

QString copySelection(QString * note) {
    const auto none = [note](const QString & why) {
        if (note) *note = why;
        return QString();
    };
    const HWND foreground = GetForegroundWindow();
    if (!foreground) return none(QStringLiteral("no window is in the foreground"));
    if (isTerminalWindow(reinterpret_cast<quintptr>(foreground))) {
        return none(QStringLiteral("the copy keystroke is not sent to terminals"));
    }

    ClipboardSnapshot before;
    if (!before.capture()) return none(QStringLiteral("the clipboard is busy"));

    // The user may still be holding the keys of the shortcut that brought us here, and they
    // would turn the copy keystroke into something else. They get a moment to let go; whatever
    // is still down after that is released for them.
    static const int kModifiers[] = {VK_SHIFT, VK_MENU, VK_LWIN, VK_RWIN};
    QElapsedTimer waited;
    waited.start();
    while (waited.elapsed() < 600 &&
           std::any_of(std::begin(kModifiers), std::end(kModifiers), [](int key) { return key_is_down(key); })) {
        Sleep(10);
    }
    std::vector<INPUT> inputs;
    for (const int key : {VK_LSHIFT, VK_RSHIFT, VK_LMENU, VK_RMENU, VK_LWIN, VK_RWIN}) {
        if (key_is_down(key)) add_key(inputs, static_cast<WORD>(key), false, key == VK_RMENU || key == VK_LWIN || key == VK_RWIN);
    }
    // Ctrl+Insert, the older of the two standard copy shortcuts: an application that does not
    // know it does nothing, where Ctrl+C can mean "interrupt".
    add_key(inputs, VK_CONTROL, true);
    add_key(inputs, VK_INSERT, true, true);
    add_key(inputs, VK_INSERT, false, true);
    add_key(inputs, VK_CONTROL, false);

    const DWORD sequence = GetClipboardSequenceNumber();
    if (GetForegroundWindow() != foreground) return none(QStringLiteral("the foreground window changed"));
    if (SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT)) != inputs.size()) {
        return none(QStringLiteral("the system refused the keystroke"));
    }
    bool copied = false;
    for (int waited_ms = 0; waited_ms < 500 && !copied; waited_ms += 10) {
        Sleep(10);
        copied = GetClipboardSequenceNumber() != sequence;
    }
    if (!copied) return none(QStringLiteral("the application copied nothing"));

    Sleep(30);  // applications fill in the formats one after another
    const QString text = clipboard_text();
    before.restore();
    if (text.trimmed().isEmpty()) return none(QStringLiteral("what the application copied is not text"));
    return text;
}

Selection captureSelection(const CaptureOptions & options) {
    Selection selection;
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
    if (exposed || !options.copy_fallback) return selection;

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
