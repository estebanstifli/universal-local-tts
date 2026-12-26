// A tool for checking the capture of the selected text against real applications by hand:
//
//   utts_desktop_tests --probe-selection [--wait-ms <n>] [--expect-process <name.exe>[,<name.exe>...]]
//                      [--no-accessibility] [--no-copy] [--select-all]
//
// It waits, looks at the window in front and captures its selection the way the application
// does, and prints what it got and how. With --expect-process nothing is done, and nothing is
// typed, unless the window in front belongs to that program. --select-all first selects the
// whole text of the focused element through UI Automation, for programs in which a selection
// cannot be made without the mouse.

#include <QElapsedTimer>
#include <QString>
#include <QStringList>

#include <cstdio>
#include <string>
#include <thread>

#include <windows.h>

#include <objbase.h>
#include <oleauto.h>
#include <uiautomation.h>
#include <wrl/client.h>

#include "platform/selection.h"
#include "support.h"

using Microsoft::WRL::ComPtr;

namespace desktoptest {

namespace {

std::wstring process_of(HWND window) {
    DWORD process_id = 0;
    GetWindowThreadProcessId(window, &process_id);
    std::wstring name;
    if (const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process_id)) {
        wchar_t path[MAX_PATH] = {};
        DWORD size = MAX_PATH;
        if (QueryFullProcessImageNameW(process, 0, path, &size)) {
            name = path;
            const size_t slash = name.find_last_of(L"\\/");
            if (slash != std::wstring::npos) name = name.substr(slash + 1);
        }
        CloseHandle(process);
    }
    return name;
}

// Selects everything in the element that has the focus, or in the nearest one above it that
// holds text.
QString select_all() {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return QStringLiteral("COM is not available");
    QString result = QStringLiteral("no element with text has the focus");
    {
        ComPtr<IUIAutomation> automation;
        if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&automation)))) {
            CoUninitialize();
            return QStringLiteral("UI Automation is not available");
        }
        ComPtr<IUIAutomationElement> element;
        automation->GetFocusedElement(&element);
        ComPtr<IUIAutomationTreeWalker> walker;
        automation->get_ControlViewWalker(&walker);
        for (int depth = 0; element && depth < 8; ++depth) {
            ComPtr<IUIAutomationTextPattern> pattern;
            if (SUCCEEDED(element->GetCurrentPatternAs(UIA_TextPatternId, IID_PPV_ARGS(&pattern))) && pattern) {
                ComPtr<IUIAutomationTextRange> everything;
                if (SUCCEEDED(pattern->get_DocumentRange(&everything)) && everything) {
                    const HRESULT selected = everything->Select();
                    result = SUCCEEDED(selected) ? QString() : QStringLiteral("Select failed: 0x%1").arg(static_cast<quint32>(selected), 8, 16, QLatin1Char('0'));
                }
                break;
            }
            ComPtr<IUIAutomationElement> parent;
            if (!walker || FAILED(walker->GetParentElement(element.Get(), &parent))) break;
            element = parent;
        }
    }
    CoUninitialize();
    return result;
}

}  // namespace

int run_probe(const QStringList & arguments) {
    int wait_ms = 0;
    QString expected;
    utts::reader::CaptureOptions options;
    bool select = false;
    for (qsizetype i = 0; i < arguments.size(); ++i) {
        const QString & argument = arguments.at(i);
        if (argument == QLatin1String("--wait-ms") && i + 1 < arguments.size()) wait_ms = arguments.at(++i).toInt();
        if (argument == QLatin1String("--expect-process") && i + 1 < arguments.size()) expected = arguments.at(++i);
        if (argument == QLatin1String("--no-accessibility")) options.accessibility = false;
        if (argument == QLatin1String("--no-copy")) options.copy_fallback = false;
        if (argument == QLatin1String("--select-all")) select = true;
    }
    Sleep(static_cast<DWORD>(wait_ms));

    const HWND front = GetForegroundWindow();
    wchar_t window_class[128] = {};
    if (front) GetClassNameW(front, window_class, 128);
    const QString program = QString::fromStdWString(process_of(front));
    std::printf("foreground: class=%s process=%s terminal=%s\n", QString::fromWCharArray(window_class).toUtf8().constData(),
                program.toUtf8().constData(), utts::reader::isTerminalWindow(reinterpret_cast<quintptr>(front)) ? "yes" : "no");
    if (!expected.isEmpty() && !expected.split(QLatin1Char(',')).contains(program, Qt::CaseInsensitive)) {
        std::printf("skipped: the window in front is not %s\n", expected.toUtf8().constData());
        return 3;
    }
    if (select) {
        // On a thread of its own: this one already belongs to Qt's kind of COM apartment.
        QString problem;
        std::thread([&problem] { problem = select_all(); }).join();
        std::printf("select-all: %s\n", problem.isEmpty() ? "done" : problem.toUtf8().constData());
        Sleep(300);
    }

    const DWORD clipboard_before = GetClipboardSequenceNumber();
    QElapsedTimer clock;
    clock.start();
    const utts::reader::Selection selection = utts::reader::captureSelection(options);
    const qint64 took = clock.elapsed();
    const char * const method = selection.method == utts::reader::Selection::Method::Accessibility ? "accessibility"
                                : selection.method == utts::reader::Selection::Method::Copy        ? "copy keystroke"
                                                                                                   : "none";
    std::printf("method: %s\nnote: %s\nmilliseconds: %lld\nclipboard changes: %lu\ncharacters: %lld\ntext: %s\n", method,
                selection.note.toUtf8().constData(), static_cast<long long>(took),
                static_cast<unsigned long>(GetClipboardSequenceNumber() - clipboard_before),
                static_cast<long long>(selection.text.size()), selection.text.left(300).toUtf8().constData());
    return selection.text.isEmpty() ? 1 : 0;
}

}  // namespace desktoptest
