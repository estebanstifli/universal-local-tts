// Finding the selected text: through accessibility, through the copy keystroke, and what is
// done to leave the clipboard as it was.
//
// The clipboard of whoever runs the tests is saved first and put back at the end. The keystroke
// is only ever sent to a window of this test, and only when Windows lets it come to the front.

#include <doctest/doctest.h>

#include <QPlainTextEdit>
#include <QTextCursor>

#include <atomic>
#include <future>
#include <string>
#include <thread>
#include <vector>

#include <windows.h>

#include "platform/selection.h"
#include "support.h"

using namespace utts::reader;

namespace {

// ---- The clipboard, by hand ---------------------------------------------------------------------

bool open_clipboard() {
    for (int attempt = 0; attempt < 50; ++attempt) {
        if (OpenClipboard(nullptr)) return true;
        Sleep(10);
    }
    return false;
}

void put(UINT format, const void * data, size_t size) {
    const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, size);
    REQUIRE(memory != nullptr);
    memcpy(GlobalLock(memory), data, size);
    GlobalUnlock(memory);
    if (!SetClipboardData(format, memory)) GlobalFree(memory);
}

// Replaces the clipboard with a text and, optionally, a format of our own. Marked as not for
// clipboard histories: these are test values.
void set_clipboard(const std::wstring & text, UINT extra_format = 0, const std::vector<char> & extra = {}) {
    REQUIRE(open_clipboard());
    EmptyClipboard();
    put(CF_UNICODETEXT, text.c_str(), (text.size() + 1) * sizeof(wchar_t));
    if (extra_format) put(extra_format, extra.data(), extra.size());
    const DWORD no = 0;
    put(RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing"), &no, sizeof(no));
    put(RegisterClipboardFormatW(L"CanIncludeInClipboardHistory"), &no, sizeof(no));
    CloseClipboard();
}

std::wstring clipboard_text() {
    std::wstring text;
    if (!open_clipboard()) return text;
    if (const HANDLE handle = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto * const data = static_cast<const wchar_t *>(GlobalLock(handle))) {
            text = data;
            GlobalUnlock(handle);
        }
    }
    CloseClipboard();
    return text;
}

std::vector<char> clipboard_bytes(UINT format) {
    std::vector<char> bytes;
    if (!open_clipboard()) return bytes;
    if (const HANDLE handle = GetClipboardData(format)) {
        if (const auto * const data = static_cast<const char *>(GlobalLock(handle))) {
            bytes.assign(data, data + GlobalSize(handle));
            GlobalUnlock(handle);
        }
    }
    CloseClipboard();
    return bytes;
}

// Keeps what the person running the tests had on the clipboard.
struct UsersClipboard {
    ClipboardSnapshot snapshot;
    bool saved = false;
    UsersClipboard() { saved = snapshot.capture(); }
    ~UsersClipboard() {
        if (saved) snapshot.restore();
    }
};

// ---- A native text box on a thread of its own ----------------------------------------------------
// Accessibility questions are answered by the thread that owns the window, so the window cannot
// belong to the thread that asks and waits.

class NativeWindow {
public:
    NativeWindow(const wchar_t * window_class, DWORD style) {
        std::promise<HWND> created;
        std::future<HWND> window = created.get_future();
        thread_ = std::thread([&created, window_class, style, this] {
            const HWND handle = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, window_class, L"", style, -3000, -3000, 400, 200,
                                                nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
            thread_id_ = GetCurrentThreadId();
            created.set_value(handle);
            MSG message;
            while (GetMessageW(&message, nullptr, 0, 0) > 0) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            if (handle) DestroyWindow(handle);
        });
        window_ = window.get();
    }
    ~NativeWindow() {
        PostThreadMessageW(thread_id_, WM_QUIT, 0, 0);
        thread_.join();
    }
    HWND handle() const { return window_; }
    quintptr id() const { return reinterpret_cast<quintptr>(window_); }

private:
    std::thread thread_;
    std::atomic<DWORD> thread_id_{0};
    HWND window_ = nullptr;
};

// Runs a blocking capture on another thread while this one keeps serving its windows, as the
// application does.
template <typename Function>
auto off_thread(Function function) {
    auto result = std::async(std::launch::async, function);
    desktoptest::wait_until([&] { return result.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }, 15000);
    return result.get();
}

void place(QWidget & widget) {
    widget.setWindowTitle(QStringLiteral("Universal TTS test window"));
    widget.setGeometry(40, 40, 360, 120);
    widget.show();
}

}  // namespace

TEST_CASE("clipboard: a snapshot puts back the text and the other formats") {
    const UsersClipboard users;
    REQUIRE(users.saved);

    const UINT format = RegisterClipboardFormatW(L"UniversalTTS.Test.Format");
    const std::vector<char> payload = {'a', '\0', 'b', '\x7f', '\0', '\0', 'z', '\x01'};
    const std::wstring original = L"What was copied before \u2014 \u00f1, \u65e5\u672c\u8a9e, \U0001F3A7";
    set_clipboard(original, format, payload);

    ClipboardSnapshot snapshot;
    REQUIRE(snapshot.capture());
    CHECK(snapshot.formatCount() >= 2);

    set_clipboard(L"something an application copied in between");
    REQUIRE(clipboard_text() == L"something an application copied in between");

    REQUIRE(snapshot.restore());
    CHECK(clipboard_text() == original);
    CHECK(clipboard_bytes(format) == payload);
    // What comes back is marked as not being a new copy, so clipboard histories skip it.
    CHECK(IsClipboardFormatAvailable(RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing")));
    CHECK(IsClipboardFormatAvailable(RegisterClipboardFormatW(L"CanIncludeInClipboardHistory")));
}

TEST_CASE("clipboard: an empty clipboard is empty again afterwards") {
    const UsersClipboard users;
    REQUIRE(users.saved);
    REQUIRE(open_clipboard());
    EmptyClipboard();
    CloseClipboard();

    ClipboardSnapshot snapshot;
    REQUIRE(snapshot.capture());
    CHECK(snapshot.formatCount() == 0);
    set_clipboard(L"borrowed");
    REQUIRE(snapshot.restore());
    CHECK(CountClipboardFormats() == 0);
}

TEST_CASE("accessibility: the selection of a text box is read without touching it") {
    NativeWindow box(L"EDIT", WS_POPUP | ES_MULTILINE | ES_AUTOVSCROLL);
    REQUIRE(box.handle() != nullptr);
    const std::wstring text = L"First sentence of the box. La selecci\u00f3n est\u00e1 aqu\u00ed \u2014 \u65e5\u672c\u8a9e. And the rest.";
    REQUIRE(SendMessageW(box.handle(), WM_SETTEXT, 0, reinterpret_cast<LPARAM>(text.c_str())));
    const DWORD sequence = GetClipboardSequenceNumber();

    SUBCASE("a selection comes back as text") {
        const size_t from = text.find(L"La selecci");
        const size_t to = text.find(L" And the rest");
        SendMessageW(box.handle(), EM_SETSEL, from, to);
        const AccessibleText found = accessibleSelection(box.id(), 5000);
        CAPTURE(found.note.toStdString());
        CHECK(found.exposed);
        CHECK(found.selection.toStdWString() == text.substr(from, to - from));
    }
    SUBCASE("no selection is told apart from a program that exposes nothing") {
        SendMessageW(box.handle(), EM_SETSEL, 5, 5);
        const AccessibleText found = accessibleSelection(box.id(), 5000);
        CHECK(found.exposed);
        CHECK(found.selection.isEmpty());
        CHECK(found.note == QLatin1String("nothing is selected"));
    }
    // Reading through accessibility leaves the clipboard and the text alone.
    CHECK(GetClipboardSequenceNumber() == sequence);
    wchar_t now[256] = {};
    SendMessageW(box.handle(), WM_GETTEXT, 256, reinterpret_cast<LPARAM>(now));
    CHECK(std::wstring(now) == text);
}

TEST_CASE("accessibility: what is typed into a password box is not read") {
    NativeWindow box(L"EDIT", WS_POPUP | ES_PASSWORD);
    REQUIRE(box.handle() != nullptr);
    SendMessageW(box.handle(), WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"correct horse battery staple"));
    SendMessageW(box.handle(), EM_SETSEL, 0, -1);
    const AccessibleText found = accessibleSelection(box.id(), 5000);
    CHECK(found.selection.isEmpty());
    CHECK(found.note == QLatin1String("password fields are not read"));
    // Reported as an application that answered, so that the copy keystroke is not tried either.
    CHECK(found.exposed);
}

TEST_CASE("accessibility: a window without text says so, and one that does not answer is not waited for") {
    SUBCASE("no text") {
        NativeWindow plain(L"STATIC", WS_POPUP | SS_BLACKRECT);
        REQUIRE(plain.handle() != nullptr);
        const AccessibleText found = accessibleSelection(plain.id(), 5000);
        CHECK_FALSE(found.exposed);
        CHECK(found.selection.isEmpty());
        CHECK(found.note == QLatin1String("the application does not expose its text"));
    }
    SUBCASE("no answer") {
        // A text box whose thread is busy: the question cannot be answered until it is free.
        NativeWindow box(L"EDIT", WS_POPUP);
        REQUIRE(box.handle() != nullptr);
        SendMessageW(box.handle(), WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"Some text that is all selected."));
        SendMessageW(box.handle(), EM_SETSEL, 0, -1);
        // Its window procedure is replaced by one that sleeps on every message for a while.
        static WNDPROC original = nullptr;
        static std::atomic<bool> slow{true};
        slow = true;
        original = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
            box.handle(), GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(static_cast<WNDPROC>([](HWND w, UINT m, WPARAM wp, LPARAM lp) -> LRESULT {
                if (slow && m == WM_GETOBJECT) Sleep(1500);
                return CallWindowProcW(original, w, m, wp, lp);
            }))));
        const ULONGLONG started = GetTickCount64();
        const AccessibleText found = accessibleSelection(box.id(), 300);
        const ULONGLONG took = GetTickCount64() - started;
        slow = false;
        CHECK(found.selection.isEmpty());
        CHECK(found.note == QLatin1String("the application did not answer in time"));
        CHECK(took < 1200);
        Sleep(1600);  // let the late answer arrive before the window goes away
        SetWindowLongPtrW(box.handle(), GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(original));
    }
}

TEST_CASE("accessibility: the text box of another program (Notepad)") {
    wchar_t system[MAX_PATH] = {};
    GetSystemDirectoryW(system, MAX_PATH);
    const std::wstring program = std::wstring(system) + L"\\notepad.exe";
    std::wstring command = L"\"" + program + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_SHOWMINNOACTIVE;  // nobody's work is interrupted by it
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) {
        MESSAGE("Notepad could not be started here: not checked");
        return;
    }
    CloseHandle(process.hThread);
    struct Close {
        HANDLE process;
        ~Close() {
            TerminateProcess(process, 0);  // ours, with nothing to save
            CloseHandle(process);
        }
    } close{process.hProcess};

    // The classic Notepad is a window with one EDIT control in it. Newer ones are built
    // differently and are not what this test knows how to drive.
    struct Search {
        DWORD process;
        HWND edit;
    } search{process.dwProcessId, nullptr};
    desktoptest::wait_until(
        [&] {
            EnumWindows(
                [](HWND window, LPARAM parameter) -> BOOL {
                    auto * const wanted = reinterpret_cast<Search *>(parameter);
                    DWORD owner = 0;
                    GetWindowThreadProcessId(window, &owner);
                    if (owner != wanted->process) return TRUE;
                    wanted->edit = FindWindowExW(window, nullptr, L"Edit", nullptr);
                    return wanted->edit == nullptr;
                },
                reinterpret_cast<LPARAM>(&search));
            return search.edit != nullptr;
        },
        8000);
    if (!search.edit) {
        MESSAGE("this system's Notepad has no classic text box: not checked");
        return;
    }
    const std::wstring text = L"Notepad holds this line. Only these words are selected. Not these.";
    REQUIRE(SendMessageW(search.edit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(text.c_str())));
    const size_t from = text.find(L"Only");
    const size_t to = text.find(L" Not these");
    SendMessageW(search.edit, EM_SETSEL, from, to);

    const AccessibleText found = accessibleSelection(reinterpret_cast<quintptr>(search.edit), 8000);
    CAPTURE(found.note.toStdString());
    CHECK(found.exposed);
    CHECK(found.selection.toStdWString() == L"Only these words are selected.");
    MESSAGE("Notepad's selection was read through UI Automation");
}

TEST_CASE("terminals are recognized, so that the copy keystroke is never sent to them") {
    WNDCLASSW console{};
    console.lpfnWndProc = DefWindowProcW;
    console.hInstance = GetModuleHandleW(nullptr);
    console.lpszClassName = L"ConsoleWindowClass";  // the class of the classic console window
    RegisterClassW(&console);
    NativeWindow terminal(L"ConsoleWindowClass", WS_POPUP);
    REQUIRE(terminal.handle() != nullptr);
    CHECK(isTerminalWindow(terminal.id()));

    NativeWindow ordinary(L"EDIT", WS_POPUP);
    CHECK_FALSE(isTerminalWindow(ordinary.id()));
    CHECK_FALSE(isTerminalWindow(0));
}

TEST_CASE("selection in a window of this program: accessibility first, the copy keystroke as a fallback") {
    QPlainTextEdit editor;
    editor.setPlainText(QString::fromUtf8("Not selected. The selected sentence \xE2\x80\x94 con e\xC3\xB1" "e. Not selected either."));
    place(editor);
    QTextCursor cursor = editor.textCursor();
    const QString wanted = QString::fromUtf8("The selected sentence \xE2\x80\x94 con e\xC3\xB1" "e.");
    cursor.setPosition(static_cast<int>(editor.toPlainText().indexOf(wanted)));
    cursor.setPosition(cursor.position() + static_cast<int>(wanted.size()), QTextCursor::KeepAnchor);
    editor.setTextCursor(cursor);

    const UsersClipboard users;
    REQUIRE(users.saved);
    const std::wstring before = L"the clipboard before the capture";
    set_clipboard(before);

    desktoptest::Foreground front(static_cast<quintptr>(editor.winId()));
    if (!front.held()) {
        MESSAGE("Windows did not let the test window come to the front: the keystroke is not sent, not checked");
        return;
    }
    editor.setFocus();
    desktoptest::wait(100);

    SUBCASE("through accessibility, without touching the clipboard") {
        const DWORD sequence = GetClipboardSequenceNumber();
        const Selection selection = off_thread([] { return captureSelection(); });
        CAPTURE(selection.note.toStdString());
        CHECK(selection.method == Selection::Method::Accessibility);
        CHECK(selection.text == wanted);
        CHECK(GetClipboardSequenceNumber() == sequence);
    }
    SUBCASE("through the copy keystroke, with the clipboard put back") {
        CaptureOptions options;
        options.accessibility = false;
        const Selection selection = off_thread([options] { return captureSelection(options); });
        CAPTURE(selection.note.toStdString());
        CHECK(selection.method == Selection::Method::Copy);
        CHECK(selection.text == wanted);
        CHECK(clipboard_text() == before);
        MESSAGE("Ctrl+Insert copied the selection of the test window and the clipboard was restored");
    }
    SUBCASE("nothing selected: nothing is copied, because the window says it has no selection") {
        cursor.clearSelection();
        editor.setTextCursor(cursor);
        desktoptest::wait(50);
        const DWORD sequence = GetClipboardSequenceNumber();
        const Selection selection = off_thread([] { return captureSelection(); });
        CHECK(selection.method == Selection::Method::None);
        CHECK(selection.text.isEmpty());
        CHECK(selection.note == QLatin1String("nothing is selected"));
        CHECK(GetClipboardSequenceNumber() == sequence);
    }
    SUBCASE("the fallback turned off: nothing is typed") {
        CaptureOptions options;
        options.accessibility = false;
        options.copy_fallback = false;
        const DWORD sequence = GetClipboardSequenceNumber();
        const Selection selection = off_thread([options] { return captureSelection(options); });
        CHECK(selection.method == Selection::Method::None);
        CHECK(GetClipboardSequenceNumber() == sequence);
    }
}

TEST_CASE("the copy keystroke is not sent to a terminal in front") {
    WNDCLASSW console{};
    console.lpfnWndProc = DefWindowProcW;
    console.hInstance = GetModuleHandleW(nullptr);
    console.lpszClassName = L"ConsoleWindowClass";
    RegisterClassW(&console);
    const HWND terminal = CreateWindowExW(WS_EX_TOOLWINDOW, L"ConsoleWindowClass", L"Universal TTS test terminal",
                                          WS_POPUP | WS_VISIBLE, 40, 40, 200, 80, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    REQUIRE(terminal != nullptr);
    {
        desktoptest::Foreground front(reinterpret_cast<quintptr>(terminal));
        if (!front.held()) {
            MESSAGE("Windows did not let the test window come to the front: not checked");
        } else {
            const DWORD sequence = GetClipboardSequenceNumber();
            QString note;
            const QString copied = off_thread([&note] { return copySelection(&note); });
            CHECK(copied.isEmpty());
            CHECK(note == QLatin1String("the copy keystroke is not sent to terminals"));
            CHECK(GetClipboardSequenceNumber() == sequence);
        }
    }
    DestroyWindow(terminal);
}
