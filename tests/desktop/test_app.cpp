// The application object with its windows: shortcuts as the user configured them, what goes
// into the history, the commands of a second copy, and what the windows offer to people who use
// the keyboard or a screen reader.
//
// The shortcuts used here are combinations no keyboard has, so that the tests never hold, not
// even for a moment, the ones a user would press.

#include <doctest/doctest.h>

#include <QAbstractButton>
#include <QAbstractSlider>
#include <QAbstractSpinBox>
#include <QAccessible>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QPalette>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QScrollBar>
#include <QSpinBox>
#include <QStatusBar>
#include <QStyle>
#include <QStyleOption>
#include <QStyleHints>
#include <QSystemTrayIcon>
#include <QTabBar>
#include <QTabWidget>
#include <QTextCursor>
#include <QTreeWidget>
#include <QUuid>

#include <memory>
#include <string>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

#include "app.h"
#include "platform/system.h"
#include "recordings.h"
#include "support.h"
#include "ui/history_dialog.h"
#include "ui/icons.h"
#include "ui/models_dialog.h"
#include "ui/settings_dialog.h"
#include "ui/voice_picker.h"
#include "ui/voices_dialog.h"
#include "utts.hpp"

using namespace utts::reader;
using desktoptest::wait_until;

namespace {

constexpr int kPatience = 180000;

#ifdef Q_OS_WIN
const QKeySequence kRead(Qt::CTRL | Qt::ALT | Qt::Key_F20);
const QKeySequence kPause(Qt::CTRL | Qt::ALT | Qt::Key_F19);
const QKeySequence kStop(Qt::CTRL | Qt::ALT | Qt::Key_F18);
const QKeySequence kOther(Qt::CTRL | Qt::ALT | Qt::Key_F17);
#else
// The keyboards of X have no F13 to F24: where those keys would be are the multimedia ones.
const QKeySequence kRead(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_F9);
const QKeySequence kPause(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_F10);
const QKeySequence kStop(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_F11);
const QKeySequence kOther(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_F12);
#endif

QString unique_instance() { return QStringLiteral("test-") + QUuid::createUuid().toString(QUuid::Id128); }

// An application on a data directory of its own, with harmless shortcuts and no floating player
// unless a test asks for it.
struct TestApp {
    explicit TestApp(const std::function<void(Settings &)> & configure = {}) : directory(desktoptest::temp_dir()) {
        {
            Settings settings(QDir(directory).filePath(QStringLiteral("settings.ini")));
            settings.setShortcut(Shortcut::ReadSelection, kRead);
            settings.setShortcut(Shortcut::PauseResume, kPause);
            settings.setShortcut(Shortcut::Stop, kStop);
            settings.setShowPlayer(false);
            settings.setFirstRunDone();
            if (configure) configure(settings);
        }
        app = std::make_unique<App>(directory, unique_instance());
    }
    App * operator->() { return app.get(); }

    QString directory;
    std::unique_ptr<App> app;
};

// Whether a key combination is free, found out the way another program would: by taking it.
bool is_free(const QKeySequence & sequence) {
    NativeEvents probe(unique_instance());
    return probe.assign(1, sequence);
}

QString name_of(QWidget * widget) {
    QAccessibleInterface * const interface = QAccessible::queryAccessibleInterface(widget);
    return interface ? interface->text(QAccessible::Name) : QString();
}

// The controls of a window that a person operates.
QList<QWidget *> controls(QWidget * window) {
    QList<QWidget *> found;
    for (QWidget * const widget : window->findChildren<QWidget *>()) {
        // The parts Qt builds complex controls from are reached through the control itself.
        // (the button that empties a text box among them: the keyboard does that with Delete).
        // The arrows of a row of tabs too: the keyboard goes from tab to tab with the arrow keys.
        if (widget->objectName().startsWith(QLatin1String("qt_")) || qobject_cast<QScrollBar *>(widget) ||
            qobject_cast<QLineEdit *>(widget->parentWidget()) || qobject_cast<QTabBar *>(widget->parentWidget())) {
            continue;
        }
        if (qobject_cast<QLineEdit *>(widget) && !qobject_cast<QDialog *>(widget->parentWidget()) &&
            (qobject_cast<QAbstractSpinBox *>(widget->parentWidget()) || qobject_cast<QComboBox *>(widget->parentWidget()) ||
             qobject_cast<QKeySequenceEdit *>(widget->parentWidget()))) {
            continue;
        }
        if (qobject_cast<QAbstractButton *>(widget) || qobject_cast<QComboBox *>(widget) || qobject_cast<QAbstractSlider *>(widget) ||
            qobject_cast<QAbstractSpinBox *>(widget) || qobject_cast<QLineEdit *>(widget) || qobject_cast<QPlainTextEdit *>(widget) ||
            qobject_cast<QListWidget *>(widget) || qobject_cast<QKeySequenceEdit *>(widget) || qobject_cast<QProgressBar *>(widget)) {
            found.append(widget);
        }
    }
    return found;
}

}  // namespace

TEST_CASE("app: the shortcut that starts a reading is held; the ones that pause and stop are not, while idle") {
    TestApp app;
    CHECK(app->shortcutProblem(Shortcut::ReadSelection).isEmpty());
    CHECK_FALSE(is_free(kRead));
    // Nothing is being read, so these two keys are left to other programs.
    CHECK(is_free(kPause));
    CHECK(is_free(kStop));
    CHECK(app->shortcutProblem(Shortcut::PauseResume).isEmpty());

    app.app.reset();
    CHECK(is_free(kRead));  // and nothing is held after the application ends
}

TEST_CASE("app: a shortcut that another program holds is reported instead of failing silently") {
    NativeEvents other(unique_instance());
    REQUIRE(other.assign(1, kRead));

    TestApp app;
    CHECK(app->shortcutProblem(Shortcut::ReadSelection).contains(QLatin1String("already in use")));
    CHECK(app->shortcutProblem(Shortcut::Stop).isEmpty());

    SUBCASE("it starts working when the other program lets go and the settings are applied again") {
        other.release(1);
        app->applySettings();
        CHECK(app->shortcutProblem(Shortcut::ReadSelection).isEmpty());
        CHECK_FALSE(is_free(kRead));
    }
    SUBCASE("choosing another combination frees nothing of the other program's") {
        app->settings().setShortcut(Shortcut::ReadSelection, kOther);
        app->applySettings();
        CHECK(app->shortcutProblem(Shortcut::ReadSelection).isEmpty());
        CHECK_FALSE(is_free(kOther));
        CHECK_FALSE(is_free(kRead));  // still the other program's
        other.release(1);
        CHECK(is_free(kRead));
    }
}

TEST_CASE("app: changing or turning off a shortcut takes effect when the settings are applied") {
    TestApp app;
    app->settings().setShortcut(Shortcut::ReadSelection, kOther);
    app->applySettings();
    CHECK(is_free(kRead));
    CHECK_FALSE(is_free(kOther));

    app->settings().setShortcut(Shortcut::ReadSelection, QKeySequence());
    app->applySettings();
    CHECK(is_free(kOther));
    CHECK(app->shortcutProblem(Shortcut::ReadSelection).isEmpty());  // off is not a problem

    // A combination that cannot be system-wide is reported with what to do about it.
    app->settings().setShortcut(Shortcut::ReadSelection, QKeySequence(Qt::Key_R));
    app->applySettings();
#ifdef Q_OS_MACOS
    CHECK(app->shortcutProblem(Shortcut::ReadSelection).contains(QLatin1String("Command")));
#else
    CHECK(app->shortcutProblem(Shortcut::ReadSelection).contains(QLatin1String("Ctrl")));
#endif
}

TEST_CASE("app: light and dark appearance follow the setting") {
    TestApp app;
    app->settings().setTheme(QStringLiteral("dark"));
    app->applySettings();
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    wait_until([] { return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark; }, 2000);
    CHECK(QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark);
#endif
    CHECK(QApplication::palette().color(QPalette::Window).lightness() < 110);
    CHECK(QApplication::palette().color(QPalette::WindowText).lightness() > 150);
    // An empty check box looks empty: its background is that of a text box, not the accent color.
    desktoptest::wait(100);
    CHECK(QApplication::palette("QCheckBox").color(QPalette::Base) == QApplication::palette().color(QPalette::Base));
    {
        QCheckBox box(QStringLiteral("An option that is off"));
        box.resize(box.sizeHint());
        QStyleOptionButton option;
        option.initFrom(&box);
        const QRect indicator = box.style()->subElementRect(QStyle::SE_CheckBoxIndicator, &option, &box);
        REQUIRE(indicator.isValid());
        const QColor inside = box.grab().toImage().pixelColor(indicator.center());
        CHECK(inside.lightness() < 110);
        CHECK(inside.saturation() < 60);
    }
    // The symbols on the floating player are light on the dark window.
    {
        const QImage player = app->player().grab().toImage();
        int light = 0;
        for (int y = 0; y < player.height(); ++y) {
            for (int x = 0; x < player.width() / 3; ++x) light += player.pixelColor(x, y).lightness() > 150 ? 1 : 0;
        }
        CHECK(light > 20);
    }

    app->settings().setTheme(QStringLiteral("light"));
    app->applySettings();
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    wait_until([] { return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Light; }, 2000);
#endif
    CHECK(QApplication::palette().color(QPalette::Window).lightness() > 150);
    CHECK(QApplication::palette().color(QPalette::WindowText).lightness() < 110);

    app->settings().setTheme(QStringLiteral("system"));
    app->applySettings();
}

// The uninstaller is the one the Windows installer leaves next to the programs. A copy without
// one, like the one these tests run, offers nothing; where there is one, the settings window has
// a button that asks for it, and does nothing else itself.
TEST_CASE("app: a copy that an installer put there offers to remove itself, and no other does") {
    TestApp app;
    CHECK(uninstallerPath().isEmpty());
    const QString folder = QDir(desktoptest::temp_dir()).filePath(QStringLiteral("installed"));
    REQUIRE(QDir().mkpath(folder));
    CHECK(uninstallerPath(folder).isEmpty());
    QFile program(QDir(folder).filePath(QStringLiteral("unins000.exe")));
    REQUIRE(program.open(QIODevice::WriteOnly));
    program.close();
#ifdef Q_OS_WIN
    CHECK(QFileInfo(uninstallerPath(folder)) == QFileInfo(program.fileName()));
#else
    CHECK(uninstallerPath(folder).isEmpty());
#endif

    VoiceCatalog voices;
    ModelStore store;
    SettingsDialog plain(app->settings(), voices, store);
    CHECK(plain.findChild<QPushButton *>(QStringLiteral("uninstall")) == nullptr);

    SettingsDialog installed(app->settings(), voices, store);
    installed.offerUninstall();
    installed.offerUninstall();  // asked twice, offered once
    const QList<QPushButton *> buttons = installed.findChildren<QPushButton *>(QStringLiteral("uninstall"));
    REQUIRE(buttons.size() == 1);
    CHECK_FALSE(buttons.first()->toolTip().isEmpty());
    int asked = 0;
    QObject::connect(&installed, &SettingsDialog::uninstallRequested, &installed, [&asked] { ++asked; });
    buttons.first()->click();
    CHECK(asked == 1);
}

TEST_CASE("app: every control has a name for screen readers, and the windows work from the keyboard") {
    TestApp app;
    History history(QDir(desktoptest::temp_dir()).filePath(QStringLiteral("history.sqlite")));
    history.add(QStringLiteral("An entry to show."), QString(), QStringLiteral("selection"));
    VoiceCatalog voices;
    ModelStore store;
    SettingsDialog settings(app->settings(), voices, store);
    HistoryDialog entries(history, voices);
    entries.reload();
    VoicePicker picker(voices, QString());
    ModelsDialog models(store);
    Recordings recordings;
    VoicesDialog recorded(recordings, voices);
    const QStringList languages{QStringLiteral("en-US"), QStringLiteral("es-ES")};
    AddVoiceDialog record(AddVoiceDialog::Source::Microphone, languages);
    AddVoiceDialog add(AddVoiceDialog::Source::File, languages);

    struct Window {
        const char * name;
        QWidget * widget;
        bool keyboard;  // the floating player never takes the focus: the same controls are elsewhere
    };
    const Window windows[] = {{"main window", &app->window(), true},
                              {"floating player", &app->player(), false},
                              {"settings", &settings, true},
                              {"history", &entries, true},
                              {"voice picker", &picker, true},
                              {"models", &models, true},
                              {"recorded voices", &recorded, true},
                              {"record a voice", &record, true},
                              {"add a recording", &add, true}};
    int checked = 0;
    for (const Window & window : windows) {
        const QList<QWidget *> found = controls(window.widget);
        CHECK_MESSAGE(found.size() >= 2, std::string(window.name));
        for (QWidget * const control : found) {
            INFO(std::string(window.name) << ": " << std::string(control->metaObject()->className()) << " \""
                                          << control->objectName().toStdString() << "\" in "
                                          << std::string(control->parentWidget() ? control->parentWidget()->metaObject()->className() : ""));
            CHECK_FALSE(name_of(control).isEmpty());
            if (window.keyboard && !qobject_cast<QProgressBar *>(control)) CHECK((control->focusPolicy() & Qt::TabFocus) != 0);
            ++checked;
        }
        CHECK_FALSE(window.widget->windowTitle().isEmpty());
    }
    MESSAGE(checked << " controls in " << std::size(windows) << " windows have accessible names");

    // What the floating player offers is in the main window's menus too, for the keyboard.
    QStringList menu_actions;
    for (const QMenu * const menu : app->window().menuBar()->findChildren<QMenu *>()) {
        for (const QAction * const action : menu->actions()) menu_actions.append(action->text().remove(QLatin1Char('&')));
    }
    for (const std::string wanted : {"Pause", "Stop", "Previous sentence", "Next sentence", "Settings...", "History...", "Models...",
                                     "Recorded voices...", "Read this text", "Save as audio..."}) {
        CAPTURE(wanted);
        CHECK(menu_actions.contains(QString::fromStdString(wanted)));
    }
}

TEST_CASE("app: closing the window leaves the program running, where it can be found again") {
    TestApp app;
    app->window().show();
    REQUIRE(wait_until([&] { return app->window().isVisible(); }, 5000));

    // With a notification area the window goes away, and the icon there brings it back.
    app->window().setNotificationAreaCheck([] { return true; });
    desktoptest::ask_to_close(static_cast<quintptr>(app->window().winId()));
    CHECK(wait_until([&] { return !app->window().isVisible(); }, 5000));
    app->handleArguments({QStringLiteral("--show")});
    REQUIRE(wait_until([&] { return app->window().isVisible() && !app->window().isMinimized(); }, 5000));

    // Without one (GNOME, as it comes) a hidden window would be lost: it is minimized instead.
    app->window().setNotificationAreaCheck([] { return false; });
    desktoptest::ask_to_close(static_cast<quintptr>(app->window().winId()));
    CHECK(wait_until([&] { return app->window().isMinimized(); }, 5000));
    CHECK(app->window().isVisible());
    app->handleArguments({QStringLiteral("--show")});
    CHECK(wait_until([&] { return app->window().isVisible() && !app->window().isMinimized(); }, 5000));

    // The program's own request to close, which is what quitting and the end of the session
    // make, is never refused: a window that refused it would keep the program from ending.
    CHECK(app->window().close());
    CHECK_FALSE(app->window().isVisible());
}

TEST_CASE("app: the text typed in the window is what gets read, or just the selected part") {
    TestApp app;
    app->window().setText(QStringLiteral("First sentence here. Second sentence here."));
    qsizetype start = -1;
    CHECK(app->window().textToRead(&start) == QStringLiteral("First sentence here. Second sentence here."));
    CHECK(start == 0);

    auto * const editor = app->window().findChild<QPlainTextEdit *>();
    REQUIRE(editor != nullptr);
    QTextCursor cursor = editor->textCursor();
    cursor.setPosition(21);
    cursor.setPosition(42, QTextCursor::KeepAnchor);
    editor->setTextCursor(cursor);
    CHECK(app->window().textToRead(&start) == QStringLiteral("Second sentence here."));
    CHECK(start == 21);
}

TEST_CASE("app: the empty window says how to hear a text, and makes way for one") {
    // The picture is inside the program: a build that left it out would show the plain bubble.
    CHECK(mascotPixmap(128).size() == QSize(128, 128));
    TestApp app;
    auto * const editor = app->window().findChild<QPlainTextEdit *>();
    auto * const welcome = app->window().findChild<QWidget *>(QStringLiteral("welcome"));
    REQUIRE(editor != nullptr);
    REQUIRE(welcome != nullptr);
    CHECK_FALSE(welcome->isHidden());
    app->window().setReadShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+F22")));
    CHECK(editor->accessibleDescription().contains(QKeySequence(QStringLiteral("Ctrl+Alt+F22")).toString(QKeySequence::NativeText)));
    app->window().setReadShortcut({});
    CHECK(editor->accessibleDescription().contains(QLatin1String("press Read")));

    app->window().setText(QStringLiteral("A text."));
    CHECK(welcome->isHidden());
    app->window().setText(QString());
    CHECK_FALSE(welcome->isHidden());
}

TEST_CASE("app: nothing to read is said so, and nothing is sent to the service") {
    TestApp app;
    app->read(QStringLiteral("  \n\t "), QStringLiteral("clipboard"));
    CHECK_FALSE(app->reader().active());
    CHECK(app->window().statusBar()->currentMessage() == QLatin1String("There is no text to read."));
    REQUIRE(app->history() != nullptr);
    CHECK(app->history()->count() == 0);

    app->readFile(QDir(app.directory).filePath(QStringLiteral("not-there.txt")));
    CHECK_FALSE(app->reader().active());
    CHECK(app->window().statusBar()->currentMessage().startsWith(QLatin1String("The file could not be opened")));
    app->player().hide();

    // Commands that have nothing to act on do nothing.
    app->handleArguments({QStringLiteral("--pause"), QStringLiteral("--stop"), QStringLiteral("--unknown-option"),
                          QStringLiteral("--read-file")});
    CHECK_FALSE(app->reader().active());
}

TEST_CASE("app: the floating player shows up without taking the keyboard from the user's program") {
    TestApp app;
#ifdef Q_OS_WIN
    const HWND before = GetForegroundWindow();
    const HWND focus_before = GetFocus();
    app->player().setState(Reader::State::Speaking);
    app->player().setSentence(QStringLiteral("A sentence on the floating player."));
    app->player().present(QPoint());
    desktoptest::wait(300);
    REQUIRE(app->player().isVisible());
    const HWND window = reinterpret_cast<HWND>(app->player().winId());
    const LONG_PTR style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    CHECK((style & WS_EX_NOACTIVATE) != 0);
    CHECK((style & WS_EX_TOPMOST) != 0);
    CHECK((style & WS_EX_TOOLWINDOW) != 0);  // no button on the taskbar, not in Alt+Tab
    CHECK(GetForegroundWindow() == before);
    CHECK(GetForegroundWindow() != window);
    CHECK(GetFocus() == focus_before);
    // A click on it would not activate it either: this is what Windows asks before it does.
    const LRESULT on_click = SendMessageW(window, WM_MOUSEACTIVATE, reinterpret_cast<WPARAM>(window), MAKELPARAM(HTCLIENT, WM_LBUTTONDOWN));
    CHECK((on_click == MA_NOACTIVATE || on_click == MA_NOACTIVATEANDEAT));
#else
    // The user's program is played by a window of this test, with the keyboard in it.
    QPlainTextEdit users;
    users.setGeometry(40, 40, 300, 100);
    users.show();
    users.activateWindow();
    // (On a Mac the test program itself has to come to the front for one of its windows to be
    // the active one.)
    desktoptest::Foreground users_in_front(static_cast<quintptr>(users.winId()));
    users.setFocus();
    REQUIRE(wait_until([&] { return QApplication::activeWindow() == &users; }, 5000));
    app->player().setState(Reader::State::Speaking);
    app->player().setSentence(QStringLiteral("A sentence on the floating player."));
    app->player().present(QPoint());
    desktoptest::wait(500);
    REQUIRE(app->player().isVisible());
    CHECK(QApplication::activeWindow() == &users);
    CHECK(QApplication::focusWidget() == &users);
    const Qt::WindowFlags flags = app->player().windowFlags();
    CHECK(flags.testFlag(Qt::WindowDoesNotAcceptFocus));
    CHECK(flags.testFlag(Qt::WindowStaysOnTopHint));
    CHECK((flags & Qt::WindowType_Mask) == Qt::Tool);  // no entry in the task bar
    // A click on it does not take the keyboard either.
    REQUIRE(desktoptest::click_at(app->player().mapToGlobal(QPoint(6, 6))));
    desktoptest::wait(200);
    CHECK(QApplication::activeWindow() == &users);
#endif
#ifdef Q_OS_MACOS
    // On a Mac the user's program is another application. With one in front (the Finder), the
    // player stays on the screen, and a click on it leaves that application in front.
    CHECK(desktoptest::stays_when_inactive(static_cast<quintptr>(app->player().winId())));
    if (desktoptest::may_control_the_computer()) {
        const qint64 self = QCoreApplication::applicationPid();
        REQUIRE(QProcess::execute(QStringLiteral("/usr/bin/open"), {QStringLiteral("-a"), QStringLiteral("Finder")}) == 0);
        REQUIRE(wait_until([&] { return desktoptest::frontmost_application() != self; }, 20000));
        desktoptest::wait(500);
        CHECK(desktoptest::is_on_screen(static_cast<quintptr>(app->player().winId())));
        MESSAGE("the floating player is: " << desktoptest::describe_window(static_cast<quintptr>(app->player().winId())).toStdString());
        REQUIRE(desktoptest::click_at(app->player().mapToGlobal(app->player().rect().center())));
        desktoptest::wait(700);
        CHECK(desktoptest::frontmost_application() != self);
        CHECK(desktoptest::is_on_screen(static_cast<quintptr>(app->player().winId())));
    } else {
        MESSAGE("this program may not click (no Accessibility permission): the click on the player is not checked");
    }
#endif

    // Where the user dragged it to is where it comes back, as long as that is on a screen.
    app->player().hide();
    // (A point inside the part of the screen that panels leave free; and an X window manager
    // places the window a moment after it is asked to.)
    const QPoint dragged = QGuiApplication::primaryScreen()->availableGeometry().topLeft() + QPoint(60, 70);
    app->player().present(dragged);
    CHECK(wait_until([&] { return app->player().pos() == dragged; }, 2000));
    app->player().hide();
    app->player().present(QPoint(-90000, 123456));  // a monitor that is no longer there
    CHECK(QGuiApplication::primaryScreen()->availableGeometry().contains(app->player().geometry()));
    app->player().hide();
}

// ---- With the service ----------------------------------------------------------------------------

TEST_CASE("app: what is read is kept in the history, unless the user turned that off") {
    NEEDS_SERVICE();
    TestApp app;
    REQUIRE(app->history() != nullptr);
    app->read(QStringLiteral("A text that came from the clipboard."), QStringLiteral("clipboard"));
    CHECK(app->reader().active());
    CHECK(app->reader().request().text == QStringLiteral("A text that came from the clipboard."));
    REQUIRE(app->history()->count() == 1);
    CHECK(app->history()->list().first().source == QLatin1String("clipboard"));
    CHECK(app->history()->list().first().text == QStringLiteral("A text that came from the clipboard."));

    // Trying a voice in the settings, and reading an entry of the history again, add nothing.
    app->read(QStringLiteral("Hello, this is the voice you have chosen."), QStringLiteral("test"));
    app->read(QStringLiteral("A text that came from the clipboard."), QStringLiteral("history"));
    CHECK(app->history()->count() == 1);

    app->settings().setHistoryEnabled(false);
    app->read(QStringLiteral("This one must leave no trace."), QStringLiteral("selection"));
    CHECK(app->reader().request().text == QStringLiteral("This one must leave no trace."));
    CHECK(app->history()->count() == 1);
    app->reader().stop();

    // The file on the disk agrees.
    QFile file(QDir(app.directory).filePath(QStringLiteral("history.sqlite")));
    REQUIRE(file.open(QIODevice::ReadOnly));
    CHECK_FALSE(file.readAll().contains("must leave no trace"));
}

TEST_CASE("app: the keys that pause and stop are taken only while there is something to pause or stop") {
    NEEDS_SERVICE();
    TestApp app;
    REQUIRE(is_free(kPause));
    app->read(QStringLiteral("A sentence to hold the keys with. And another one after it. And a third."), QStringLiteral("window"));
    CHECK_FALSE(is_free(kPause));
    CHECK_FALSE(is_free(kStop));
    REQUIRE(wait_until([&] { return app->reader().state() == Reader::State::Speaking; }, kPatience));

    // The commands another copy would hand over, and what the keys themselves do.
    app->handleArguments({QStringLiteral("--pause")});
    CHECK(app->reader().state() == Reader::State::Paused);
    CHECK_FALSE(is_free(kPause));  // paused is still something to resume
    app->handleArguments({QStringLiteral("--pause")});
    CHECK(app->reader().state() == Reader::State::Speaking);
    app->handleArguments({QStringLiteral("--stop")});
    CHECK(app->reader().state() == Reader::State::Idle);
    CHECK(is_free(kPause));
    CHECK(is_free(kStop));
    CHECK_FALSE(is_free(kRead));
}

TEST_CASE("app: the sentence being read is marked in the window and shown on the floating player") {
    NEEDS_SERVICE();
    TestApp app([](Settings & settings) { settings.setShowPlayer(true); });
    const QString first = QStringLiteral("The first sentence is marked first.");
    const QString second = QStringLiteral("Then the mark moves to the second one.");
    app->window().setText(first + QLatin1Char(' ') + second);
    auto * const editor = app->window().findChild<QPlainTextEdit *>();
    REQUIRE(editor != nullptr);
#ifdef Q_OS_WIN
    const HWND before = GetForegroundWindow();
#endif

    app->read(app->window().text(), QStringLiteral("window"));
    const auto marked = [&] {
        const QList<QTextEdit::ExtraSelection> marks = editor->extraSelections();
        return marks.isEmpty() ? QString() : marks.first().cursor.selectedText();
    };
    REQUIRE(wait_until([&] { return marked() == first; }, kPatience));
    CHECK(app->player().isVisible());
#ifdef Q_OS_WIN
    CHECK(GetForegroundWindow() == before);  // the reading started and nothing came to the front
#endif
    QString shown;
    for (const QLabel * const label : app->player().findChildren<QLabel *>()) {
        if (label->accessibleName() == QLatin1String("Sentence being read")) shown = label->text();
    }
    CHECK(shown == first);
    REQUIRE(wait_until([&] { return marked() == second; }, kPatience));
    REQUIRE(wait_until([&] { return !app->reader().active(); }, kPatience));
    CHECK(marked().isEmpty());
    // The player stays a moment after the last word and then goes away by itself.
    CHECK(wait_until([&] { return !app->player().isVisible(); }, 5000));
}

TEST_CASE("app: started minimized, it waits in the notification area with the voices of the service") {
    NEEDS_SERVICE();
    TestApp app;
    app->start({QStringLiteral("--minimized")});
    if (!QSystemTrayIcon::isSystemTrayAvailable()) {
        MESSAGE("this session has no notification area: the window is shown instead");
        CHECK(app->window().isVisible());
        app->window().hide();
    } else {
        CHECK(app->trayVisible());
        CHECK_FALSE(app->window().isVisible());
    }
    CHECK_FALSE(app->player().isVisible());
    CHECK_FALSE(app->reader().active());

    REQUIRE(wait_until([&] { return app->voices().loaded(); }, kPatience));
    const QList<VoiceInfo> & voices = app->voices().voices();
    REQUIRE_FALSE(voices.isEmpty());
    int defaults = 0;
    QStringList languages;
    QStringList models;
    for (const VoiceInfo & voice : voices) {
        CHECK_FALSE(voice.id.isEmpty());
        CHECK_FALSE(voice.name.isEmpty());
        if (voice.is_default) ++defaults;
        if (!languages.contains(voice.language)) languages.append(voice.language);
        if (!models.contains(voice.model)) models.append(voice.model);
    }
    CHECK(defaults == models.size());  // each installed model has one default voice
    CHECK(app->voices().severalModels() == (models.size() > 1));
    // The window shows the voice on a button, and the window it opens lists the default voice
    // and every voice of the service, each under its language.
    auto * const button = app->window().findChild<VoiceButton *>();
    REQUIRE(button != nullptr);
    CHECK(button->voice().isEmpty());
    CHECK(button->text() == QLatin1String("Default voice..."));
    {
        VoicePicker picker(app->voices(), QString());
        auto * const tree = picker.findChild<QTreeWidget *>();
        REQUIRE(tree != nullptr);
        CHECK(picker.chosen().isEmpty());
        CHECK(tree->currentItem()->text(0) == QLatin1String("Default voice"));
        int listed = 0;
        QStringList groups;
        for (int i = 1; i < tree->topLevelItemCount(); ++i) {
            QTreeWidgetItem * const language = tree->topLevelItem(i);
            CHECK(language->childCount() > 0);
            groups.append(language->text(0));
            listed += language->childCount();
            // A language says how many voices it has.
            CHECK(language->text(0).endsWith(QStringLiteral("(%1)").arg(language->childCount())));
        }
        CHECK(listed == voices.size());
        CHECK(groups.size() == languages.size());
        // With many voices the languages start closed: the list is as long as the languages are.
        if (voices.size() > 12) CHECK_FALSE(tree->topLevelItem(1)->isExpanded());
        // A language cannot be chosen: OK waits for a voice.
        auto * const ok = picker.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
        tree->setCurrentItem(tree->topLevelItem(1));
        CHECK_FALSE(ok->isEnabled());
        CHECK(picker.chosen().isEmpty());

        // Searching leaves the voices that match, under their languages, open.
        auto * const search = picker.findChild<QLineEdit *>();
        REQUIRE(search != nullptr);
        const VoiceInfo & wanted = voices.last();
        search->setText(wanted.name);
        int found = 0;
        bool there = false;
        for (int i = 0; i < tree->topLevelItemCount(); ++i) {
            QTreeWidgetItem * const language = tree->topLevelItem(i);
            if (language->childCount() > 0) CHECK(language->isExpanded());
            for (int j = 0; j < language->childCount(); ++j) {
                ++found;
                there = there || language->child(j)->data(0, Qt::UserRole).toString() == wanted.id;
            }
        }
        CHECK(there);
        CHECK(found >= 1);
        CHECK(found <= voices.size());
        search->setText(QStringLiteral("no voice is called this"));
        CHECK(tree->topLevelItemCount() == 0);
        CHECK_FALSE(ok->isEnabled());
        search->clear();

        // Opened with a voice chosen, its language is open and the voice is the selected row.
        VoicePicker again(app->voices(), wanted.id);
        auto * const second = again.findChild<QTreeWidget *>();
        REQUIRE(second->currentItem() != nullptr);
        CHECK(second->currentItem()->data(0, Qt::UserRole).toString() == wanted.id);
        REQUIRE(second->currentItem()->parent() != nullptr);
        CHECK(second->currentItem()->parent()->isExpanded());
        CHECK(again.chosen() == wanted.id);
    }
    CHECK(app->voices().displayName(QString()) == QLatin1String("Default voice"));
    CHECK(app->voices().displayName(voices.first().id).contains(voices.first().name));
    MESSAGE(voices.size() << " voices in " << languages.size() << " languages are offered");

    // Choosing a voice in the window is remembered and used for the next reading.
    const QString chosen = voices.last().id;
    emit app->window().voiceChosen(chosen);
    CHECK(app->settings().voice() == chosen);
    CHECK(button->voice() == chosen);
    CHECK(button->text().contains(voices.last().name));
    app->read(QStringLiteral("Uno."), QStringLiteral("window"));
    CHECK(app->reader().request().voice == chosen);
    app->reader().stop();
}

// What someone sees who starts the reader before any model is installed. The private service is
// started over an empty models folder for this, and put back as it was.
TEST_CASE("app: without a model, the window says how to install one, and finds it once it is there") {
    NEEDS_SERVICE();
    struct NoModels {
        NoModels() : folder(desktoptest::temp_dir()) {
            desktoptest::stop_service();
            started = desktoptest::start_service(folder);
        }
        ~NoModels() { restore(); }
        bool restore() {
            if (restored) return true;
            restored = true;
            desktoptest::stop_service();
            return desktoptest::start_service();
        }
        QString folder;
        bool started = false;
        bool restored = false;
    } service;
    REQUIRE(service.started);

    // Not started in the notification area: nothing of this is to pop up on the desktop.
    TestApp app;
    app->voices().refresh();
    REQUIRE(wait_until([&] { return app->voices().loaded(); }, kPatience));
    CHECK(app->voices().modelMissing());
    CHECK(app->voices().voices().isEmpty());
    const MissingModel missing = app->voices().missingModel();
    CHECK_FALSE(missing.name.isEmpty());
    CHECK_FALSE(missing.license.isEmpty());
    CHECK(missing.bytes > 50'000'000);
    CHECK(QDir(missing.folder) == QDir(service.folder));

    auto * const note = app->window().findChild<QWidget *>(QStringLiteral("model_note"));
    auto * const text = app->window().findChild<QLabel *>(QStringLiteral("model_note_text"));
    auto * const check = app->window().findChild<QPushButton *>(QStringLiteral("model_check"));
    REQUIRE(note != nullptr);
    REQUIRE(text != nullptr);
    REQUIRE(check != nullptr);
    CHECK_FALSE(note->isHidden());
    CHECK(text->text().contains(QLatin1String("No voice model is installed")));
    CHECK(text->text().contains(QLatin1String("Choose Download to get ")));
    CHECK(text->text().contains(missing.name));
    CHECK(text->text().contains(missing.folder));
    // The button says what it is about to someone who cannot see the note next to it.
    CHECK(check->accessibleDescription() == text->text());
    if (const QString pictures = qEnvironmentVariable("UTTS_TEST_PICTURES"); !pictures.isEmpty()) {
        REQUIRE(QDir().mkpath(pictures));
        app->window().resize(720, 420);
        CHECK(app->window().grab().save(QDir(pictures).filePath(QStringLiteral("main-window-no-model.png"))));
    }

    // A reading fails for that reason, and says so in words that lead somewhere.
    desktoptest::Spy<QString, bool> failures(&app->reader(), &Reader::failed);
    app->read(QStringLiteral("Nothing can read this yet."), QStringLiteral("window"));
    REQUIRE(wait_until([&] { return failures.count() == 1; }, kPatience));
    CHECK(std::get<1>(failures.calls[0]));
    CHECK(std::get<0>(failures.calls[0]).contains(QLatin1String("not installed")));
    CHECK(app->window().statusBar()->currentMessage().startsWith(QLatin1String("No voice model is installed")));
    CHECK_FALSE(app->reader().active());
    app->player().hide();

    // Looking again with nothing new says where it looked.
    check->click();
    REQUIRE(wait_until(
        [&] { return app->window().statusBar()->currentMessage().startsWith(QLatin1String("No model was found in")); }, kPatience));
    CHECK(app->voices().modelMissing());
    CHECK_FALSE(note->isHidden());

    // With the model in its folder the same button finds it, and the voices are there.
    REQUIRE(service.restore());
    check->click();
    REQUIRE(wait_until([&] { return !app->voices().modelMissing(); }, kPatience));
    CHECK(note->isHidden());
    CHECK_FALSE(app->voices().voices().isEmpty());
    auto * const button = app->window().findChild<VoiceButton *>();
    REQUIRE(button != nullptr);
    CHECK(button->isEnabled());
    CHECK(app->window().statusBar()->currentMessage() == QLatin1String("A model is installed: the voices are ready."));
}

// Pictures of the windows, drawn off the screen, for whoever wants to look at them: set
// UTTS_TEST_PICTURES to a folder.
// A private service whose catalog has one small "model", downloaded from a web server on this
// machine: the real service, its real HTTP client and its real checks, and no network.
struct TinyModelService {
    TinyModelService() : folder(desktoptest::temp_dir()), models(QDir(folder).filePath(QStringLiteral("models"))) {
        const QString digest = QString::fromLatin1(QCryptographicHash::hash(origin.body(), QCryptographicHash::Sha256).toHex());
        const QString catalog = QDir(folder).filePath(QStringLiteral("catalog.json"));
        const QString config = QDir(folder).filePath(QStringLiteral("config.json"));
        QFile catalog_file(catalog);
        QFile config_file(config);
        if (!catalog_file.open(QIODevice::WriteOnly) || !config_file.open(QIODevice::WriteOnly)) return;
        catalog_file.write(QStringLiteral(R"({"schema_version": 1, "default_model": "tiny", "models": [
              {"id": "tiny", "name": "Tiny test model", "description": "A file that stands in for a model.",
               "family": "kokoro_tts", "entry": "tiny.bin", "default_voice": "tina", "verified": true,
               "license": {"spdx": "CC0-1.0", "url": "https://example.org/tiny", "commercial_use": "yes",
                           "notes": "Made up for the tests."},
               "languages": ["en-US"],
               "voices": [{"id": "tina", "name": "Tina", "language": "en-US", "engine_language": "en-us"}],
               "download": {"repo": "org/tiny", "revision": "r1", "files": [
                 {"repo_path": "tiny.bin", "path": "tiny.bin", "size": %1, "sha256": "%2"}]}}]})")
                               .arg(origin.body().size())
                               .arg(digest)
                               .toUtf8());
        config_file.write(QStringLiteral(R"({"download_base_url": "%1"})").arg(origin.base()).toUtf8());
        catalog_file.close();
        config_file.close();
        QDir().mkpath(models);
        desktoptest::stop_service();
        started = desktoptest::start_service(models, {QStringLiteral("--catalog"), QDir::toNativeSeparators(catalog),
                                                      QStringLiteral("--config"), QDir::toNativeSeparators(config)});
    }
    ~TinyModelService() {
        origin.hold(false);
        desktoptest::stop_service();
        desktoptest::start_service();
    }

    desktoptest::ModelOrigin origin;
    QString folder;
    QString models;
    bool started = false;
};

// A service with two installed "models" that are never loaded, and a configuration file of its
// own: for what only asks the service about its settings and changes them.
struct TwoModelService {
    TwoModelService() : folder(desktoptest::temp_dir()), config(QDir(folder).filePath(QStringLiteral("config.json"))) {
        const QString models = QDir(folder).filePath(QStringLiteral("models"));
        const QString catalog = QDir(folder).filePath(QStringLiteral("catalog.json"));
        QDir().mkpath(models);
        const auto write = [](const QString & path, const QByteArray & content) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
        };
        const QByteArray entry = R"({"id": "%1", "name": "%2", "family": "kokoro_tts", "entry": "%1.bin", "default_voice": "%1-voice",
               "license": {"spdx": "CC0-1.0", "commercial_use": "yes"}, "languages": ["en-US"],
               "voices": [{"id": "%1-voice", "name": "Voice of %1", "language": "en-US", "engine_language": "en-us"}]})";
        const QString text = QStringLiteral(R"({"schema_version": 1, "default_model": "tiny", "models": [%1, %2]})")
                                 .arg(QString::fromLatin1(entry).arg(QStringLiteral("tiny"), QStringLiteral("Tiny test model")),
                                      QString::fromLatin1(entry).arg(QStringLiteral("small"), QStringLiteral("Small test model")));
        if (!write(catalog, text.toUtf8()) || !write(config, R"({"threads": 2, "note": "kept"})") ||
            !write(QDir(models).filePath(QStringLiteral("tiny.bin")), "weights") ||
            !write(QDir(models).filePath(QStringLiteral("small.bin")), "weights")) {
            return;
        }
        desktoptest::stop_service();
        started = desktoptest::start_service(models, {QStringLiteral("--catalog"), QDir::toNativeSeparators(catalog),
                                                      QStringLiteral("--config"), QDir::toNativeSeparators(config)});
    }
    ~TwoModelService() {
        desktoptest::stop_service();
        desktoptest::start_service();
    }

    QJsonObject written() const {
        QFile file(config);
        return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
    }

    QString folder;
    QString config;
    bool started = false;
};

TEST_CASE("app: the settings window shows the speech service's own settings and changes them") {
    NEEDS_SERVICE();
    TwoModelService service;
    REQUIRE(service.started);

    TestApp app;
    ModelStore & store = app->models();
    // Never put on the screen; nothing here asks with a message box.
    SettingsDialog dialog(app->settings(), app->voices(), store);
    dialog.setAttribute(Qt::WA_DontShowOnScreen);
    auto * const pages = dialog.findChild<QTabWidget *>(QStringLiteral("settings_pages"));
    auto * const state = dialog.findChild<QLabel *>(QStringLiteral("engine_state"));
    auto * const model = dialog.findChild<QComboBox *>(QStringLiteral("engine_model"));
    auto * const backend = dialog.findChild<QComboBox *>(QStringLiteral("engine_backend"));
    auto * const backend_note = dialog.findChild<QLabel *>(QStringLiteral("engine_backend_note"));
    auto * const device = dialog.findChild<QComboBox *>(QStringLiteral("engine_device"));
    auto * const threads = dialog.findChild<QSpinBox *>(QStringLiteral("engine_threads"));
    auto * const max_models = dialog.findChild<QSpinBox *>(QStringLiteral("engine_max_models"));
    auto * const idle = dialog.findChild<QSpinBox *>(QStringLiteral("engine_idle"));
    auto * const min_free = dialog.findChild<QSpinBox *>(QStringLiteral("engine_min_free"));
    auto * const computer = dialog.findChild<QLabel *>(QStringLiteral("engine_computer"));
    auto * const file = dialog.findChild<QLabel *>(QStringLiteral("engine_file"));
    auto * const problem = dialog.findChild<QLabel *>(QStringLiteral("engine_problem"));
    auto * const buttons = dialog.findChild<QDialogButtonBox *>();
    REQUIRE(pages != nullptr);
    REQUIRE(state != nullptr);
    REQUIRE(model != nullptr);
    REQUIRE(backend != nullptr);
    REQUIRE(backend_note != nullptr);
    REQUIRE(device != nullptr);
    REQUIRE(threads != nullptr);
    REQUIRE(max_models != nullptr);
    REQUIRE(idle != nullptr);
    REQUIRE(min_free != nullptr);
    REQUIRE(computer != nullptr);
    REQUIRE(file != nullptr);
    REQUIRE(problem != nullptr);
    REQUIRE(buttons != nullptr);
    QPushButton * const apply = buttons->button(QDialogButtonBox::Apply);
    REQUIRE(apply != nullptr);
    REQUIRE(pages->count() == 4);
    CHECK(pages->tabText(3) == QLatin1String("Speech engine"));
    CHECK(pages->currentIndex() == 0);

    // Until the service has answered there is nothing to change.
    CHECK(state->text() == QLatin1String("Asking the speech service..."));
    CHECK_FALSE(threads->isEnabledTo(&dialog));
    apply->click();  // and nothing is sent
    store.refresh();
    REQUIRE(wait_until([&] { return store.hasSettings(); }, kPatience));
    CHECK(threads->isEnabledTo(&dialog));
    CHECK(state->text().contains(QLatin1String("every program that speaks through it shares them")));

    // What the service has: its defaults, and the two threads of its configuration file.
    REQUIRE(model->count() == 2);
    CHECK(model->itemText(0) == QLatin1String("Tiny test model"));
    CHECK(model->itemText(1) == QLatin1String("Small test model"));
    CHECK(model->currentData().toString() == QLatin1String("tiny"));
    CHECK(backend->currentData().toString() == QLatin1String("cpu"));
    CHECK(backend->currentText() == QLatin1String("The processor (CPU)"));
    CHECK(threads->value() == 2);
    CHECK(max_models->value() == 1);
    CHECK(idle->value() == 300);
    CHECK(min_free->value() == 256);
    CHECK(file->text() == QLatin1String("Changes are kept in ") + QDir::toNativeSeparators(service.config));
    CHECK(computer->text().contains(QLatin1String("processor core")));
    CHECK(computer->text().contains(QLatin1String("of memory")));
    CHECK(computer->text().contains(QLatin1String("The speech service holds")));
    CHECK(computer->text().contains(QLatin1String("No model is in memory.")));
    if (store.settings().engine_backends == QStringList{QStringLiteral("cpu")}) {
        // An engine without GPU support offers nothing it cannot do, and says why.
        CHECK(backend->count() == 1);
        CHECK(backend_note->text() == QLatin1String("This build of the speech engine runs on the processor only."));
        CHECK_FALSE(backend_note->isHidden());
        CHECK_FALSE(device->isEnabled());
    }
    // Which card is left to the service until somebody names one.
    CHECK(store.settings().device == -1);
    CHECK(device->currentData().toString() == QLatin1String("-1"));
    CHECK(device->currentText().startsWith(QLatin1String("Automatic")));
    CHECK(service.written().size() == 2);  // looking changes nothing

    // Changed here. News from the service in the middle of it takes nothing away.
    model->setCurrentIndex(model->findData(QStringLiteral("small")));
    threads->setValue(3);
    max_models->setValue(2);
    idle->setValue(120);
    min_free->setValue(512);
    {
        desktoptest::Spy<> news(&store, &ModelStore::changed);
        store.refresh();
        REQUIRE(wait_until([&] { return news.count() > 0; }, kPatience));
    }
    CHECK(model->currentData().toString() == QLatin1String("small"));
    CHECK(threads->value() == 3);
    CHECK(store.settings().threads == 2);

    desktoptest::Spy<> default_changed(&store, &ModelStore::defaultModelChanged);
    apply->click();
    REQUIRE(wait_until([&] { return store.settings().threads == 3; }, kPatience));
    CHECK(store.settings().default_model == QLatin1String("small"));
    CHECK(store.settings().max_loaded_models == 2);
    CHECK(store.settings().idle_unload_seconds == 120);
    CHECK(store.settings().min_free_memory_mb == 512);
    CHECK(default_changed.count() == 1);
    REQUIRE(store.defaultModel() != nullptr);
    CHECK(store.defaultModel()->id == QLatin1String("small"));
    CHECK(problem->isHidden());
    CHECK(model->currentData().toString() == QLatin1String("small"));
    // The service says the same to anybody else, and wrote it next to what its file had.
    {
        utts::sdk::Client client;
        const QJsonObject told = QJsonDocument::fromJson(QByteArray::fromStdString(client.call("config"))).object();
        CHECK(told.value(QLatin1String("default_model")).toString() == QLatin1String("small"));
        CHECK(told.value(QLatin1String("threads")).toInt() == 3);
        CHECK(told.value(QLatin1String("effective_threads")).toInt() == 3);
    }
    QJsonObject written = service.written();
    CHECK(written.value(QLatin1String("default_model")).toString() == QLatin1String("small"));
    CHECK(written.value(QLatin1String("threads")).toInt() == 3);
    CHECK(written.value(QLatin1String("max_loaded_models")).toInt() == 2);
    CHECK(written.value(QLatin1String("idle_unload_seconds")).toInt() == 120);
    CHECK(written.value(QLatin1String("min_free_memory_mb")).toInt() == 512);
    CHECK(written.value(QLatin1String("note")).toString() == QLatin1String("kept"));
    CHECK(written.size() == 6);

    // Applying again without touching anything sends nothing.
    apply->click();
    {
        desktoptest::Spy<> news(&store, &ModelStore::changed);
        store.refresh();
        REQUIRE(wait_until([&] { return news.count() > 0; }, kPatience));
    }
    CHECK(service.written() == written);

    // Changed from somewhere else, as the command line does: the page follows.
    {
        utts::sdk::Client client;
        client.call("set_config", R"({"threads": 5, "backend": "vulkan"})");
    }
    store.refresh();
    REQUIRE(wait_until([&] { return threads->value() == 5; }, kPatience));
    if (store.settings().engine_backends == QStringList{QStringLiteral("cpu")}) {
        // A backend this engine was not built with is shown as what it is, with what happens.
        CHECK(backend->count() == 2);
        CHECK(backend->currentData().toString() == QLatin1String("vulkan"));
        CHECK(backend->currentText() == QLatin1String("Graphics card (Vulkan) - not in this build of the engine"));
        CHECK(backend_note->text() == QLatin1String("This build of the speech engine cannot do that: the models are loaded on the processor."));
        CHECK(device->isEnabled());
        backend->setCurrentIndex(backend->findData(QStringLiteral("cpu")));
        CHECK_FALSE(device->isEnabled());
        apply->click();
        REQUIRE(wait_until([&] { return store.settings().backend == QLatin1String("cpu"); }, kPatience));
        CHECK(backend->count() == 1);
    }

    // A change the service cannot keep is not made, and the page says so and leaves what was
    // asked for where it can be corrected.
    {
        QFile broken(service.config);
        REQUIRE(broken.open(QIODevice::WriteOnly | QIODevice::Truncate));
        broken.write("{ this is not json");
    }
    desktoptest::Spy<QString> refused(&store, &ModelStore::settingsRefused);
    threads->setValue(7);
    apply->click();
    REQUIRE(wait_until([&] { return refused.count() == 1; }, kPatience));
    CHECK_FALSE(problem->isHidden());
    CHECK(problem->text().startsWith(QLatin1String("The speech service did not change its settings: ")));
    CHECK(problem->text().contains(QLatin1String("left alone")));
    REQUIRE(wait_until([&] { return !store.settings().file.isEmpty() && store.settings().threads == 5; }, kPatience));
    CHECK(threads->value() == 7);
    {
        utts::sdk::Client client;
        CHECK(QJsonDocument::fromJson(QByteArray::fromStdString(client.call("config"))).object().value(QLatin1String("threads")).toInt() == 5);
    }
}

// The check of the computer, from the page of the service's settings. With models that are only
// names nothing can speak, which is an answer too, and one that comes at once.
TEST_CASE("app: the settings window checks the computer, and says so when the model speaks on nothing") {
    NEEDS_SERVICE();
    TwoModelService service;
    REQUIRE(service.started);
#ifdef Q_OS_WIN
    ClipboardSnapshot users;
    REQUIRE(users.capture());
#endif

    TestApp app;
    ModelStore & store = app->models();
    SettingsDialog dialog(app->settings(), app->voices(), store);
    dialog.setAttribute(Qt::WA_DontShowOnScreen);
    auto * const note = dialog.findChild<QLabel *>(QStringLiteral("check_note"));
    auto * const run = dialog.findChild<QPushButton *>(QStringLiteral("check_run"));
    auto * const use = dialog.findChild<QPushButton *>(QStringLiteral("check_use"));
    auto * const copy = dialog.findChild<QPushButton *>(QStringLiteral("check_copy"));
    auto * const problem = dialog.findChild<QLabel *>(QStringLiteral("engine_problem"));
    REQUIRE(note != nullptr);
    REQUIRE(run != nullptr);
    REQUIRE(use != nullptr);
    REQUIRE(copy != nullptr);
    REQUIRE(problem != nullptr);

    store.refresh();
    REQUIRE(wait_until([&] { return store.hasSettings(); }, kPatience));
    // Never checked: what a check is, and the one thing to do about it.
    CHECK(store.check().state == QLatin1String("none"));
    CHECK(run->text() == QLatin1String("&Check this computer"));
    CHECK(note->text().contains(QLatin1String("tells which is the fastest")));
    CHECK(use->isHidden());
    CHECK(copy->isHidden());

    run->click();
    REQUIRE(wait_until([&] { return store.check().state == QLatin1String("done"); }, kPatience));
    CHECK(problem->isHidden());
    CHECK(store.check().model == QLatin1String("tiny"));
    REQUIRE(store.check().rows.size() >= 1);
    for (const ComputerCheck::Row & row : store.check().rows) {
        CHECK_FALSE(row.ok);
        CHECK_FALSE(row.error.isEmpty());
    }
    CHECK(store.check().rows.first().label.startsWith(QLatin1String("the processor, 2 threads")));
    CHECK(store.check().recommended.isEmpty());
    CHECK(note->text().startsWith(QLatin1String("Tiny test model on this computer:")));
    CHECK(note->text().contains(QLatin1String("the processor, 2 threads: it did not speak (")));
    CHECK(note->text().endsWith(QLatin1String("The model spoke on none of them.")));
    CHECK(run->text() == QLatin1String("&Check again"));
    // Nothing to change to; what was found can still be passed on.
    CHECK(use->isHidden());
    CHECK_FALSE(copy->isHidden());
    copy->click();
    const QString report = QGuiApplication::clipboard()->text();
    CHECK(report == store.check().report);
    CHECK(report.contains(QLatin1String("Model: tiny, voice tiny-voice")));
    CHECK(report.contains(QLatin1String("the processor, 2 threads")));
    // Nothing of whoever uses the computer goes with it.
    CHECK_FALSE(report.contains(QDir::toNativeSeparators(service.folder)));
    CHECK_FALSE(report.contains(service.folder));
    CHECK_FALSE(report.contains(QDir::home().dirName()));

    // A model that is not installed is not checked, and the page says why.
    {
        utts::sdk::Client client;
        CHECK_THROWS_AS(client.call("check", R"({"model": "no-such-model"})"), utts::sdk::Error);
    }
    app->settings().setVoice(QStringLiteral("no-such-model/nobody"));
    SettingsDialog other(app->settings(), app->voices(), store);
    other.setAttribute(Qt::WA_DontShowOnScreen);
    desktoptest::Spy<QString> refused(&store, &ModelStore::checkRefused);
    other.findChild<QPushButton *>(QStringLiteral("check_run"))->click();
    REQUIRE(wait_until([&] { return refused.count() == 1; }, kPatience));
    auto * const said = other.findChild<QLabel *>(QStringLiteral("engine_problem"));
    CHECK_FALSE(said->isHidden());
    CHECK(said->text().startsWith(QLatin1String("This computer was not checked: ")));
    // What the last check found is still there.
    CHECK(store.check().state == QLatin1String("done"));
    app->settings().setVoice(QString());
#ifdef Q_OS_WIN
    users.restore();
#endif
}

// With the model the tests read with: it speaks, and what it is fastest on is what the service
// can be set to from the page.
TEST_CASE("app: the check of the computer measures the reader's model, and the fastest is one click away") {
    NEEDS_SERVICE();
    TestApp app;
    ModelStore & store = app->models();
    SettingsDialog dialog(app->settings(), app->voices(), store);
    dialog.setAttribute(Qt::WA_DontShowOnScreen);
    auto * const note = dialog.findChild<QLabel *>(QStringLiteral("check_note"));
    auto * const run = dialog.findChild<QPushButton *>(QStringLiteral("check_run"));
    auto * const use = dialog.findChild<QPushButton *>(QStringLiteral("check_use"));
    REQUIRE(note != nullptr);
    REQUIRE(run != nullptr);
    REQUIRE(use != nullptr);

    utts::sdk::Client client;
    const QJsonObject before = QJsonDocument::fromJson(QByteArray::fromStdString(client.call("config"))).object();
    store.refresh();
    REQUIRE(wait_until([&] { return store.hasSettings() && store.defaultModel() != nullptr; }, kPatience));
    const QString name = store.defaultModel()->name;

    // While it runs the same button stops it, and the page says how far it is.
    run->click();
    REQUIRE(wait_until([&] { return store.check().running(); }, kPatience));
    CHECK(run->text() == QLatin1String("&Stop the check"));
    CHECK(note->text().startsWith(QStringLiteral("Checking this computer with %1").arg(name)));
    CHECK(use->isHidden());
    run->click();
    REQUIRE(wait_until([&] { return store.check().state == QLatin1String("cancelled"); }, kPatience));
    CHECK(note->text().startsWith(QLatin1String("The check was stopped.")));
    CHECK(run->text() == QLatin1String("&Check this computer"));

    run->click();
    REQUIRE(wait_until([&] { return store.check().state == QLatin1String("done"); }, 5 * kPatience));
    const ComputerCheck found = store.check();
    MESSAGE(found.report.toStdString());
    REQUIRE(found.rows.size() >= 1);
    CHECK(found.rows.first().ok);
    CHECK(found.rows.first().rtf > 0);
    REQUIRE_FALSE(found.recommended.isEmpty());
    CHECK(note->text().startsWith(QStringLiteral("%1 on this computer:").arg(name)));
    CHECK(note->text().contains(QLatin1String(" - the fastest")));
    CHECK(use->isHidden() == found.in_use);
    if (!found.in_use) {
        CHECK(note->text().contains(QLatin1String("The service is not set to the fastest, which is ")));
        use->click();
        REQUIRE(wait_until([&] { return store.check().in_use; }, kPatience));
        CHECK(use->isHidden());
        CHECK(store.settings().backend == found.recommended.value(QLatin1String("backend")).toString());
        CHECK(store.settings().threads == found.recommended.value(QLatin1String("threads")).toInt());
    }
    CHECK_FALSE(note->text().contains(QLatin1String("The service is not set to the fastest")));

    // Left as it was found, for the tests that follow.
    const QJsonObject restore{{QStringLiteral("backend"), before.value(QLatin1String("backend"))},
                              {QStringLiteral("device"), before.value(QLatin1String("device"))},
                              {QStringLiteral("threads"), before.value(QLatin1String("threads"))}};
    client.call("set_config", QJsonDocument(restore).toJson(QJsonDocument::Compact).toStdString());
    client.unload_model();
}

#ifdef Q_OS_WIN
// The voices Windows brings, which the service offers as a model of its own when it is not told
// otherwise (the other tests tell it otherwise: which voices a computer has is not theirs to
// depend on).
TEST_CASE("app: the voices of Windows are offered next to the models, with nothing to download or to delete") {
    NEEDS_SERVICE();
    struct WithSystemVoices {
        WithSystemVoices() {
            desktoptest::stop_service();
            started = desktoptest::start_service(QString(), {QStringLiteral("--system-voices")});
        }
        ~WithSystemVoices() {
            desktoptest::stop_service();
            desktoptest::start_service();
        }
        bool started = false;
    } service;
    REQUIRE(service.started);

    TestApp app;
    ModelStore & store = app->models();
    store.refresh();
    REQUIRE(wait_until([&] { return store.loaded(); }, kPatience));
    const ModelEntry * const system = store.find(QStringLiteral("system-voices"));
    if (!system) {
        MESSAGE("this Windows lists no voice: the service offers no such model");
        return;
    }
    CHECK(system->built_in);
    CHECK(system->installed);
    CHECK(system->voices > 0);
    CHECK(system->name == QLatin1String("Voices of Windows"));
    CHECK(system->source.isEmpty());
    CHECK_FALSE(system->preparing());
    CHECK_FALSE(system->unusable());
    CHECK(ModelsDialog::stateText(*system) == QLatin1String("Part of the system"));

    // They are voices like the others in the list of the reader, each asked for with its model
    // or by a name no other model has.
    app->voices().refresh();
    REQUIRE(wait_until([&] { return app->voices().loaded(); }, kPatience));
    int listed = 0;
    for (const VoiceInfo & voice : app->voices().voices()) {
        if (voice.model != QLatin1String("system-voices")) continue;
        ++listed;
        CHECK_FALSE(voice.name.isEmpty());
    }
    CHECK(listed == system->voices);
    // A model of the reader's own is installed here, so nothing is missing; that the voices of
    // the system do not count as one is checked where there is none (the unit tests).
    CHECK_FALSE(app->voices().modelMissing());

    // The service refuses what the window does not offer.
    utts::sdk::Client client;
    CHECK_THROWS_AS(client.call("remove", R"({"model": "system-voices"})"), utts::sdk::Error);
    CHECK_THROWS_AS(client.call("download", R"({"model": "system-voices"})"), utts::sdk::Error);
    MESSAGE(listed << " voices of Windows in the reader's list");
}
#endif

// A page that has never been shown is not laid out by Qt until it is, and a list that was filled
// after it was made keeps the width of an empty one until then: left at that, the window changed
// its size the first time such a page was opened. Whichever page the window opens on, the others
// must already ask for the room they will need.
TEST_CASE("app: the settings window has one size, whichever page it opens on and whichever is opened next") {
    NEEDS_SERVICE();
    TestApp app;
    app->voices().refresh();
    REQUIRE(wait_until([&] { return app->voices().loaded(); }, kPatience));
    app->models().refresh();
    REQUIRE(wait_until([&] { return app->models().hasSettings(); }, kPatience));

    for (int first = 0; first < 4; ++first) {
        SettingsDialog settings(app->settings(), app->voices(), app->models());
        auto * const pages = settings.findChild<QTabWidget *>(QStringLiteral("settings_pages"));
        REQUIRE(pages != nullptr);
        REQUIRE(pages->count() == 4);
        pages->setCurrentIndex(first);
        settings.setAttribute(Qt::WA_DontShowOnScreen);
        settings.show();
        desktoptest::wait(100);

        const QSize size = settings.size();
        QList<QSize> asked;
        for (int page = 0; page < pages->count(); ++page) asked.append(pages->widget(page)->sizeHint());
        for (int page = 0; page < pages->count(); ++page) {
            pages->setCurrentIndex(page);
            desktoptest::wait(50);
            const QSize now = pages->widget(page)->sizeHint();
            INFO("opened on page ", first, ", now on page ", page, ": the window is ", settings.width(), "x", settings.height(),
                 " and was ", size.width(), "x", size.height(), "; the page asks for ", now.width(), "x", now.height(),
                 " and asked for ", asked.at(page).width(), "x", asked.at(page).height());
            CHECK(now == asked.at(page));
            CHECK(settings.size() == size);
        }
    }
}

TEST_CASE("app: the settings say which model is in memory and what it runs on, and move it to the graphics card") {
    NEEDS_SERVICE();
    TestApp app;
    ModelStore & store = app->models();
    SettingsDialog dialog(app->settings(), app->voices(), store);
    dialog.setAttribute(Qt::WA_DontShowOnScreen);
    auto * const backend = dialog.findChild<QComboBox *>(QStringLiteral("engine_backend"));
    auto * const backend_note = dialog.findChild<QLabel *>(QStringLiteral("engine_backend_note"));
    auto * const device = dialog.findChild<QComboBox *>(QStringLiteral("engine_device"));
    auto * const computer = dialog.findChild<QLabel *>(QStringLiteral("engine_computer"));
    auto * const buttons = dialog.findChild<QDialogButtonBox *>();
    REQUIRE(backend != nullptr);
    REQUIRE(backend_note != nullptr);
    REQUIRE(device != nullptr);
    REQUIRE(computer != nullptr);
    REQUIRE(buttons != nullptr);
    QPushButton * const apply = buttons->button(QDialogButtonBox::Apply);

    utts::sdk::Client client;
    client.unload_model();
    // Asks the service again and waits for its answer.
    const auto refresh = [&] {
        desktoptest::Spy<> news(&store, &ModelStore::changed);
        store.refresh();
        return wait_until([&] { return news.count() > 0; }, kPatience);
    };
    REQUIRE(refresh());
    REQUIRE(store.hasSettings());
    REQUIRE(store.defaultModel() != nullptr);
    const QString name = store.defaultModel()->name;
    CHECK(store.settings().backend == QLatin1String("cpu"));
    CHECK(computer->text().contains(QLatin1String("No model is in memory.")));

    client.load_model(store.defaultModel()->id.toStdString());
    REQUIRE(refresh());
    CHECK(computer->text().contains(QStringLiteral("In memory: %1 on the processor.").arg(name)));

    const QStringList engine_backends = store.settings().engine_backends;
    if (!engine_backends.contains(QLatin1String("cuda"))) {
        MESSAGE("this engine library has no CUDA backend: the model was only seen on the processor");
        return;
    }
    // An engine built for the graphics card offers it, and the best it finds, and needs no note.
    CHECK(backend->count() == engine_backends.size() + 1);
    CHECK(backend->findData(QStringLiteral("best")) >= 0);
    CHECK(backend_note->isHidden());
    CHECK_FALSE(device->isEnabled());
    backend->setCurrentIndex(backend->findData(QStringLiteral("cuda")));
    CHECK(backend->currentText() == QLatin1String("NVIDIA graphics card (CUDA)"));
    CHECK(device->isEnabled());
    apply->click();
    REQUIRE(wait_until([&] { return store.settings().backend == QLatin1String("cuda"); }, kPatience));
    // The model that was on the processor left the memory; the next time it is on the card.
    CHECK(computer->text().contains(QLatin1String("No model is in memory.")));
    client.load_model(store.defaultModel()->id.toStdString());
    REQUIRE(refresh());
    CHECK(computer->text().contains(QStringLiteral("In memory: %1 on the NVIDIA graphics card.").arg(name)));
    MESSAGE(computer->text().toStdString());

    // A card that is not there cannot be chosen here, where the cards go by their names; a
    // settings file can still name one. The service says so in its log and uses the processor,
    // and the page shows the number that was asked for and what happened.
    CHECK(device->currentData().toString() == QLatin1String("-1"));
    CHECK(device->findData(QStringLiteral("63")) < 0);
    client.call("set_config", R"({"device": 63})");
    REQUIRE(refresh());
    REQUIRE(store.settings().device == 63);
    CHECK(device->currentData().toString() == QLatin1String("63"));
    CHECK(device->currentText() == QLatin1String("Card 63"));
    client.load_model(store.defaultModel()->id.toStdString());
    REQUIRE(refresh());
    CHECK(computer->text().contains(QStringLiteral("In memory: %1 on the processor.").arg(name)));

    // Left as it was found, for the tests that follow: another backend counts its cards its own
    // way, so the choice of one goes back to the service with it.
    backend->setCurrentIndex(backend->findData(QStringLiteral("cpu")));
    CHECK(device->currentData().toString() == QLatin1String("-1"));
    apply->click();
    REQUIRE(wait_until([&] { return store.settings().backend == QLatin1String("cpu") && store.settings().device == -1; }, kPatience));
    client.unload_model();
}

TEST_CASE("app: a model is downloaded from the window, stopped, continued, and deleted again") {
    NEEDS_SERVICE();
    TinyModelService service;
    REQUIRE(service.started);

    // Not started in the notification area, and no window is shown: nothing pops up on the desktop.
    TestApp app;
    app->voices().refresh();
    REQUIRE(wait_until([&] { return app->voices().loaded(); }, kPatience));
    REQUIRE(app->voices().modelMissing());

    // The window says that there is no model and offers to download the default one.
    auto * const note_text = app->window().findChild<QLabel *>(QStringLiteral("model_note_text"));
    auto * const note_download = app->window().findChild<QPushButton *>(QStringLiteral("model_download"));
    REQUIRE(note_text != nullptr);
    REQUIRE(note_download != nullptr);
    CHECK(note_text->text().contains(QLatin1String("Choose Download to get Tiny test model")));
    CHECK(note_download->isEnabled());
    CHECK(note_download->accessibleDescription() == note_text->text());

    // The button opens the window with the models and asks at once. Here that window is never
    // put on the screen, and its questions are answered by the test instead of in a message box.
    ModelsDialog & dialog = *app->modelsDialog();
    dialog.setAttribute(Qt::WA_DontShowOnScreen);
    struct Question {
        QString title;
        QString text;
        QString action;
    };
    QList<Question> questions;
    bool agree = false;
    dialog.setConfirm([&](const QString & title, const QString & text, const QString & action) {
        questions.append({title, text, action});
        return agree;
    });
    auto * const list = dialog.findChild<QListWidget *>(QStringLiteral("models_list"));
    auto * const details = dialog.findChild<QLabel *>(QStringLiteral("model_details"));
    auto * const download = dialog.findChild<QPushButton *>(QStringLiteral("model_download"));
    auto * const cancel = dialog.findChild<QPushButton *>(QStringLiteral("model_cancel"));
    auto * const remove = dialog.findChild<QPushButton *>(QStringLiteral("model_remove"));
    auto * const progress = dialog.findChild<QProgressBar *>(QStringLiteral("model_progress"));
    auto * const folder = dialog.findChild<QLabel *>(QStringLiteral("models_folder"));
    REQUIRE(list != nullptr);
    REQUIRE(details != nullptr);
    REQUIRE(download != nullptr);
    REQUIRE(cancel != nullptr);
    REQUIRE(remove != nullptr);
    REQUIRE(progress != nullptr);
    REQUIRE(folder != nullptr);
    const auto tiny = [&]() -> ModelEntry {
        const ModelEntry * const model = app->models().find(QStringLiteral("tiny"));
        return model ? *model : ModelEntry{};
    };

    note_download->click();
    REQUIRE(wait_until([&] { return questions.size() == 1; }, kPatience));
    CHECK(dialog.isVisible());  // as far as the program knows
    CHECK(dialog.selectedId() == QLatin1String("tiny"));
    REQUIRE(list->count() == 1);
    CHECK(list->item(0)->text() == QLatin1String("Tiny test model - Not installed"));
    CHECK(details->text().contains(QLatin1String("A file that stands in for a model.")));
    CHECK(details->text().contains(QLatin1String("License: CC0-1.0")));
    CHECK(details->text().contains(QLatin1String("Languages: English (United States)")));
    CHECK(details->text().contains(QLatin1String("Voices: 1")));
    CHECK(list->item(0)->data(Qt::AccessibleDescriptionRole).toString() == details->text());
    CHECK(QDir(folder->text().section(QLatin1String(" in "), 1)) == QDir(service.models));
    // What is asked says what would be downloaded, how big, under which license, from where
    // and into which folder.
    CHECK(questions[0].title == QLatin1String("Download a model"));
    CHECK(questions[0].action == QLatin1String("Download"));
    CHECK(questions[0].text.contains(QLatin1String("Download Tiny test model?")));
    CHECK(questions[0].text.contains(QLatin1String("Size: 600 kB")));
    CHECK(questions[0].text.contains(QLatin1String("License: CC0-1.0")));
    CHECK(questions[0].text.contains(QStringLiteral("From: %1/org/tiny").arg(service.origin.base())));
    CHECK(questions[0].text.contains(QDir::toNativeSeparators(service.models)));
    CHECK(questions[0].text.contains(QLatin1String("Made up for the tests.")));
    // The answer was no: nothing was asked of the server.
    desktoptest::wait(300);
    CHECK(service.origin.ranges().isEmpty());
    CHECK_FALSE(tiny().downloading());
    CHECK(download->isEnabled());
    CHECK_FALSE(cancel->isEnabled());
    CHECK_FALSE(remove->isEnabled());
    CHECK(progress->isHidden());

    // Yes: the download starts, and shows how far it is. The server stops a third of the way.
    service.origin.hold(true);
    agree = true;
    download->click();
    REQUIRE(questions.size() == 2);
    REQUIRE(wait_until([&] { return tiny().download == QLatin1String("downloading") && tiny().bytes_done >= 100'000; }, kPatience));
    CHECK(tiny().bytes_total == 600'000);
    CHECK(list->item(0)->text().startsWith(QLatin1String("Tiny test model - Downloading, ")));
    CHECK_FALSE(progress->isHidden());
    CHECK(progress->value() > 0);
    CHECK(progress->value() < 1000);
    CHECK_FALSE(download->isEnabled());
    CHECK(cancel->isEnabled());
    CHECK_FALSE(remove->isEnabled());
    // The main window's note says so too, and does not offer a second download.
    CHECK(note_text->text().contains(QLatin1String("Tiny test model: Downloading, ")));
    CHECK_FALSE(note_download->isEnabled());
    CHECK_FALSE(QFile::exists(QDir(service.models).filePath(QStringLiteral("tiny.bin"))));

    // Stopped: what came stays, and the same button continues.
    cancel->click();
    REQUIRE(wait_until([&] { return tiny().download == QLatin1String("cancelled"); }, kPatience));
    CHECK(list->item(0)->text().startsWith(QLatin1String("Tiny test model - Not installed, download stopped at ")));
    CHECK(download->isEnabled());
    CHECK(download->text() == QLatin1String("Continue the &download..."));
    CHECK(remove->isEnabled());
    CHECK(progress->isHidden());
    CHECK(note_download->isEnabled());
    CHECK(QFile::exists(QDir(service.models).filePath(QStringLiteral("tiny.bin.part"))));
    CHECK(app->voices().modelMissing());

    // Continued: only the rest is asked for, the file is checked and the voices are there.
    desktoptest::Spy<QString, QString, bool, QString> ended(&app->models(), &ModelStore::downloadEnded);
    service.origin.hold(false);
    download->click();
    REQUIRE(questions.size() == 3);
    REQUIRE(wait_until([&] { return ended.count() == 1; }, kPatience));
    REQUIRE(wait_until([&] { return !app->voices().modelMissing(); }, kPatience));
    CHECK(tiny().installed);
    CHECK(std::get<1>(ended.calls[0]) == QLatin1String("Tiny test model"));
    CHECK(std::get<2>(ended.calls[0]));
    CHECK(list->item(0)->text() == QLatin1String("Tiny test model - Installed"));
    CHECK_FALSE(download->isEnabled());
    CHECK(remove->isEnabled());
    CHECK(app->window().statusBar()->currentMessage() == QLatin1String("Tiny test model is installed."));
    const QStringList ranges = service.origin.ranges();
    REQUIRE(ranges.size() == 2);
    CHECK(ranges[0].isEmpty());
    CHECK(ranges[1].startsWith(QLatin1String("bytes=")));
    CHECK(ranges[1] != QLatin1String("bytes=0-"));
    QFile installed(QDir(service.models).filePath(QStringLiteral("tiny.bin")));
    REQUIRE(installed.open(QIODevice::ReadOnly));
    CHECK(installed.readAll() == service.origin.body());
    installed.close();
    CHECK_FALSE(QFile::exists(QDir(service.models).filePath(QStringLiteral("tiny.bin.part"))));
    auto * const note = app->window().findChild<QWidget *>(QStringLiteral("model_note"));
    REQUIRE(note != nullptr);
    CHECK(note->isHidden());
    REQUIRE(app->voices().voices().size() == 1);
    CHECK(app->voices().voices().first().name == QLatin1String("Tina"));

    // Deleting asks first, and "no" deletes nothing.
    agree = false;
    remove->click();
    REQUIRE(questions.size() == 4);
    CHECK(questions[3].title == QLatin1String("Delete a model"));
    CHECK(questions[3].text.contains(QLatin1String("Delete Tiny test model from this computer?")));
    CHECK(questions[3].text.contains(QDir::toNativeSeparators(service.models)));
    desktoptest::wait(300);
    CHECK(tiny().installed);
    agree = true;
    remove->click();
    REQUIRE(wait_until([&] { return !tiny().installed; }, kPatience));
    REQUIRE(wait_until([&] { return app->voices().modelMissing(); }, kPatience));
    CHECK_FALSE(QFile::exists(QDir(service.models).filePath(QStringLiteral("tiny.bin"))));
    CHECK(list->item(0)->text() == QLatin1String("Tiny test model - Not installed"));
    CHECK_FALSE(note->isHidden());

    // A download that fails says why, in the window.
    service.origin.fail(true);
    download->click();
    REQUIRE(wait_until([&] { return tiny().download == QLatin1String("failed"); }, kPatience));
    CHECK(ended.count() == 2);
    CHECK_FALSE(std::get<2>(ended.calls[1]));
    CHECK(list->item(0)->text() == QLatin1String("Tiny test model - Not installed, the download failed"));
    CHECK(details->text().contains(QLatin1String("The download failed:")));
    CHECK(details->text().contains(QLatin1String("404")));
    CHECK(app->window().statusBar()->currentMessage().startsWith(QLatin1String("The download of Tiny test model failed:")));
    CHECK(download->isEnabled());
}

TEST_CASE("app: the models folder is changed from the window, and the installed models move with it") {
    NEEDS_SERVICE();
    TinyModelService service;
    REQUIRE(service.started);
    TestApp app;
    ModelStore & store = app->models();
    ModelsDialog & dialog = *app->modelsDialog();
    dialog.setAttribute(Qt::WA_DontShowOnScreen);

    // The questions and the folder dialog are answered here: nothing is put on the screen.
    struct Question {
        QString title;
        QString text;
        QString action;
    };
    QList<Question> questions;
    bool agree = true;
    dialog.setConfirm([&](const QString & title, const QString & text, const QString & action) {
        questions.append({title, text, action});
        return agree;
    });
    QStringList started_at;
    QString chosen;
    dialog.setChooseFolder([&](const QString & current) {
        started_at.append(current);
        return chosen;
    });
    auto * const list = dialog.findChild<QListWidget *>(QStringLiteral("models_list"));
    auto * const folder = dialog.findChild<QLabel *>(QStringLiteral("models_folder"));
    auto * const message = dialog.findChild<QLabel *>(QStringLiteral("model_problem"));
    auto * const change = dialog.findChild<QPushButton *>(QStringLiteral("models_change_folder"));
    auto * const download = dialog.findChild<QPushButton *>(QStringLiteral("model_download"));
    REQUIRE(list != nullptr);
    REQUIRE(folder != nullptr);
    REQUIRE(message != nullptr);
    REQUIRE(change != nullptr);
    REQUIRE(download != nullptr);
    CHECK_FALSE(change->isEnabled());  // not before the service has said where the models are

    dialog.show();
    store.refresh();
    REQUIRE(wait_until([&] { return store.loaded(); }, kPatience));
    REQUIRE(wait_until([&] { return change->isEnabled(); }, kPatience));
    const QString old_folder = QDir::toNativeSeparators(service.models);
    CHECK(QDir(store.folder()) == QDir(service.models));

    // With nothing installed the folder just changes: there is nothing to move.
    const QString first = QDir(service.folder).filePath(QStringLiteral("first place"));
    chosen = first;
    change->click();
    REQUIRE(started_at.size() == 1);
    CHECK(QDir(started_at[0]) == QDir(service.models));  // the dialog opens where the models are
    REQUIRE(questions.size() == 1);
    CHECK(questions[0].title == QLatin1String("Folder for the models"));
    CHECK(questions[0].action == QLatin1String("Use this folder"));
    CHECK(questions[0].text.contains(QDir::toNativeSeparators(first)));
    CHECK(questions[0].text.contains(QLatin1String("Models that are downloaded from now on are installed there.")));
    REQUIRE(wait_until([&] { return QDir(store.folder()) == QDir(first); }, kPatience));
    CHECK(folder->text() == QStringLiteral("Models are installed in %1").arg(QDir::toNativeSeparators(first)));
    CHECK(message->text() == QStringLiteral("Models are installed in %1 from now on.").arg(QDir::toNativeSeparators(first)));
    CHECK(QDir(first).exists());
    CHECK_FALSE(store.moving());

    // A download lands in it.
    desktoptest::Spy<QString, QString, bool, QString> ended(&store, &ModelStore::downloadEnded);
    download->click();
    REQUIRE(questions.size() == 2);
    CHECK(questions[1].text.contains(QDir::toNativeSeparators(first)));
    REQUIRE(wait_until([&] { return ended.count() == 1; }, kPatience));
    REQUIRE(wait_until([&] { return !app->voices().modelMissing(); }, kPatience));
    CHECK(QFile::exists(QDir(first).filePath(QStringLiteral("tiny.bin"))));
    CHECK_FALSE(QFile::exists(QDir(service.models).filePath(QStringLiteral("tiny.bin"))));

    // No folder chosen, or the one the models are in: nothing is asked and nothing happens.
    chosen.clear();
    change->click();
    chosen = first + QStringLiteral("/../first place/");
    change->click();
    CHECK(started_at.size() == 3);
    CHECK(questions.size() == 2);

    // Another folder, and "no": the model stays.
    const QString second = QDir(service.folder).filePath(QStringLiteral("second/place"));
    chosen = second;
    agree = false;
    change->click();
    REQUIRE(questions.size() == 3);
    CHECK(questions[2].action == QLatin1String("Move"));
    CHECK(questions[2].text.contains(QStringLiteral("Keep the models in %1?").arg(QDir::toNativeSeparators(second))));
    CHECK(questions[2].text.contains(QLatin1String("Tiny test model, 600 kB")));
    CHECK(questions[2].text.contains(QDir::toNativeSeparators(first)));
    desktoptest::wait(300);
    CHECK(QFile::exists(QDir(first).filePath(QStringLiteral("tiny.bin"))));
    CHECK_FALSE(QDir(second).exists());

    // "Yes": the model is in the new folder, still installed, and its voice is still offered.
    desktoptest::Spy<FolderMove> moves(&store, &ModelStore::folderMoved);
    agree = true;
    change->click();
    REQUIRE(questions.size() == 4);
    CHECK(store.moving());
    CHECK_FALSE(change->isEnabled());  // one move at a time
    REQUIRE(wait_until([&] { return moves.count() == 1; }, kPatience));
    CHECK_FALSE(store.moving());
    CHECK(change->isEnabled());
    const FolderMove moved = std::get<0>(moves.calls[0]);
    CHECK(moved.changed);
    CHECK(moved.moved == QStringList{QStringLiteral("tiny")});
    CHECK(moved.left.isEmpty());
    CHECK(moved.bytes == 600'000);
    CHECK(QDir(store.folder()) == QDir(second));
    QFile installed(QDir(second).filePath(QStringLiteral("tiny.bin")));
    REQUIRE(installed.open(QIODevice::ReadOnly));
    CHECK(installed.readAll() == service.origin.body());
    installed.close();
    CHECK_FALSE(QFile::exists(QDir(first).filePath(QStringLiteral("tiny.bin"))));
    CHECK(list->item(0)->text() == QLatin1String("Tiny test model - Installed"));
    CHECK(folder->text() == QStringLiteral("Models are installed in %1").arg(QDir::toNativeSeparators(second)));
    CHECK(message->text() == QStringLiteral("Moved to %1: Tiny test model (600 kB).").arg(QDir::toNativeSeparators(second)));
    CHECK_FALSE(message->isHidden());
    CHECK_FALSE(app->voices().modelMissing());

    // A folder that cannot be made is refused, with the reason, and the models stay.
    QFile in_the_way(QDir(service.folder).filePath(QStringLiteral("a file")));
    REQUIRE(in_the_way.open(QIODevice::WriteOnly));
    in_the_way.close();
    desktoptest::Spy<QString> refusals(&store, &ModelStore::folderRefused);
    chosen = in_the_way.fileName() + QStringLiteral("/models");
    change->click();
    REQUIRE(questions.size() == 5);
    REQUIRE(wait_until([&] { return refusals.count() == 1; }, kPatience));
    CAPTURE(message->text().toStdString());
    CHECK(message->text().startsWith(QLatin1String("The folder was not changed: ")));
    CHECK(QDir(store.folder()) == QDir(second));
    CHECK(QFile::exists(QDir(second).filePath(QStringLiteral("tiny.bin"))));
    CHECK(change->isEnabled());

    // The service wrote the folder into its own configuration, which here is the test's.
    QFile config(QDir(service.folder).filePath(QStringLiteral("config.json")));
    REQUIRE(config.open(QIODevice::ReadOnly));
    const QJsonObject written = QJsonDocument::fromJson(config.readAll()).object();
    REQUIRE(written.value(QLatin1String("model_dirs")).toArray().size() == 1);
    CHECK(QDir(written.value(QLatin1String("model_dirs")).toArray().at(0).toString()) == QDir(second));
    CHECK(written.contains(QLatin1String("download_base_url")));
    dialog.hide();
    static_cast<void>(old_folder);
}

TEST_CASE("app: pictures of the windows") {
    NEEDS_SERVICE();
    const QString folder = qEnvironmentVariable("UTTS_TEST_PICTURES");
    if (folder.isEmpty()) return;
    REQUIRE(QDir().mkpath(folder));
    for (const char * const theme : {"light", "dark"}) {
        const QString suffix = QStringLiteral("-") + QLatin1String(theme) + QStringLiteral(".png");
        TestApp app([theme](Settings & settings) { settings.setTheme(QLatin1String(theme)); });
        app->applySettings();
        desktoptest::wait(200);
        app->voices().refresh();
        REQUIRE(wait_until([&] { return app->voices().loaded(); }, kPatience));

        app->window().resize(720, 520);
        app->window().setReadShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+R")));
        CHECK(app->window().grab().save(QDir(folder).filePath(QStringLiteral("main-window-empty") + suffix)));

        const QString first = QStringLiteral("Universal TTS Reader reads any text aloud with a neural voice that runs on this computer.");
        app->window().setText(first + QStringLiteral(" Select text in any application and press the shortcut, or type it here.\n\n"
                                                     "Nothing that is read leaves the computer."));
        app->window().resize(720, 420);
        app->window().setState(Reader::State::Speaking);
        app->window().highlight(0, first.size());
        CHECK(app->window().grab().save(QDir(folder).filePath(QStringLiteral("main-window") + suffix)));

        app->player().setVoiceName(app->voices().displayName(app->voices().voices().first().id));
        app->player().setState(Reader::State::Speaking);
        app->player().setSentence(first);
        app->player().setProgress(0.35);
        app->player().setSpeed(1.2);
        app->player().adjustSize();
        CHECK(app->player().grab().save(QDir(folder).filePath(QStringLiteral("player") + suffix)));

        SettingsDialog settings(app->settings(), app->voices(), app->models());
        settings.setShortcutProblem(Shortcut::Stop, QStringLiteral("Ctrl+Alt+S is already in use by another program."));
        settings.setHistoryCount(12);
        // Shown the way the application shows it, except that it never reaches the screen: the
        // window takes the size its pages ask for once they are laid out.
        settings.setAttribute(Qt::WA_DontShowOnScreen);
        settings.show();
        desktoptest::wait(100);
        app->models().refresh();
        REQUIRE(wait_until([&] { return app->models().hasSettings(); }, kPatience));
        // The page with the shortcuts came to the front by itself, because one of them was refused.
        auto * const pages = settings.findChild<QTabWidget *>(QStringLiteral("settings_pages"));
        REQUIRE(pages != nullptr);
        CHECK(pages->tabText(pages->currentIndex()) == QLatin1String("Shortcuts"));
        // The window has one size, whichever page is open: the one its tallest page needs, now
        // that the service has said what there is to show.
        desktoptest::wait(100);
        const QSize size = settings.size();
        CHECK(size.height() == settings.sizeHint().height());
        CHECK(settings.grab().save(QDir(folder).filePath(QStringLiteral("settings-shortcuts") + suffix)));
        const char * const names[] = {"settings", "settings-shortcuts", "settings-history", "settings-engine"};
        for (const int page : {0, 2, 3}) {
            pages->setCurrentIndex(page);
            desktoptest::wait(100);
            INFO("page ", page, ": ", settings.width(), "x", settings.height(), ", was ", size.width(), "x", size.height());
            CHECK(settings.size() == size);
            CHECK(settings.grab().save(QDir(folder).filePath(QLatin1String(names[page]) + suffix)));
        }

        REQUIRE(app->history() != nullptr);
        app->history()->add(QStringLiteral("An article about the history of printing, copied from a web page."), QString(), QStringLiteral("selection"));
        app->history()->add(first, QString(), QStringLiteral("window"));
        HistoryDialog entries(*app->history(), app->voices());
        entries.reload();
        entries.resize(760, 420);
        CHECK(entries.grab().save(QDir(folder).filePath(QStringLiteral("history") + suffix)));

        // As it opens with the default voice, the languages closed; and with a voice chosen.
        VoicePicker picker(app->voices(), QString());
        picker.offerListening();
        CHECK(picker.grab().save(QDir(folder).filePath(QStringLiteral("voice-picker") + suffix)));
        QString spanish;
        for (const VoiceInfo & voice : app->voices().voices()) {
            if (voice.language.startsWith(QLatin1String("es"))) spanish = voice.id;
        }
        VoicePicker chosen(app->voices(), spanish.isEmpty() ? app->voices().voices().last().id : spanish);
        chosen.offerListening();
        CHECK(chosen.grab().save(QDir(folder).filePath(QStringLiteral("voice-picker-chosen") + suffix)));

        ModelsDialog models(app->models());
        app->models().refresh();
        REQUIRE(wait_until([&] { return app->models().loaded(); }, kPatience));
        models.resize(780, 460);
        CHECK(models.grab().save(QDir(folder).filePath(QStringLiteral("models") + suffix)));
    }
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Unknown);
#else
    QApplication::setPalette(QPalette());
#endif
}

TEST_CASE("app: a request to quit that an installer makes is for the copy in its folder only") {
    const QString here = QCoreApplication::applicationDirPath();
    CHECK(App::isThisCopy(here));
    CHECK(App::isThisCopy(QDir::toNativeSeparators(here) + QDir::separator()));
#ifdef Q_OS_WIN
    CHECK(App::isThisCopy(here.toUpper()));
#endif
    CHECK_FALSE(App::isThisCopy(QDir(here).absoluteFilePath(QStringLiteral(".."))));
    CHECK_FALSE(App::isThisCopy(QDir::tempPath()));
    CHECK_FALSE(App::isThisCopy(QString()));
}

TEST_CASE("app: the clipboard is read on request") {
    NEEDS_SERVICE();
#ifdef Q_OS_WIN
    ClipboardSnapshot users;
    REQUIRE(users.capture());
#endif
    TestApp app;
    QGuiApplication::clipboard()->setText(QStringLiteral("This sentence was copied a moment ago."));
    app->handleArguments({QStringLiteral("--read-clipboard")});
    CHECK(app->reader().active());
    CHECK(app->reader().request().text == QStringLiteral("This sentence was copied a moment ago."));
    CHECK(app->reader().request().source == QLatin1String("clipboard"));
    app->reader().stop();
#ifdef Q_OS_WIN
    users.restore();
#endif
}

TEST_CASE("app: the shortcut reads what is selected in the program in front") {
    NEEDS_SERVICE();
    TestApp app;
    QPlainTextEdit editor;
    editor.setWindowTitle(QStringLiteral("Universal TTS test window"));
    editor.setPlainText(QStringLiteral("Before. These words are selected for reading. After."));
    editor.setGeometry(40, 40, 360, 120);
    editor.show();
    const QString wanted = QStringLiteral("These words are selected for reading.");
    QTextCursor cursor = editor.textCursor();
    cursor.setPosition(static_cast<int>(editor.toPlainText().indexOf(wanted)));
    cursor.setPosition(cursor.position() + static_cast<int>(wanted.size()), QTextCursor::KeepAnchor);
    editor.setTextCursor(cursor);
#ifdef Q_OS_LINUX
    // Selecting with the mouse or the keyboard is what makes an X11 program offer its selection;
    // a selection set by code is offered by hand.
    QGuiApplication::clipboard()->setText(wanted, QClipboard::Selection);
#endif

    desktoptest::Foreground front(static_cast<quintptr>(editor.winId()));
    if (!front.held()) {
#ifdef Q_OS_MACOS
        // The machines of the continuous integration let it: there, not checking is a failure.
        if (qEnvironmentVariableIsSet("CI")) FAIL("the test window did not come to the front");
#endif
        MESSAGE("the system did not let the test window come to the front: the shortcut is not pressed, not checked");
        return;
    }
    editor.setFocus();
    desktoptest::wait(100);
    desktoptest::Spy<Selection> captured(app.app.get(), &App::selectionCaptured);

    // The shortcut, typed: Ctrl+Alt+F20 on Windows, Ctrl+Alt+Shift+F9 on X, and on a Mac
    // Command+Option+Shift+F9, which is how Qt reads the same sequence there.
#ifdef Q_OS_WIN
    INPUT keys[6] = {};
    const WORD sequence[6] = {VK_CONTROL, VK_MENU, VK_F20, VK_F20, VK_MENU, VK_CONTROL};
    for (int i = 0; i < 6; ++i) {
        keys[i].type = INPUT_KEYBOARD;
        keys[i].ki.wVk = sequence[i];
        keys[i].ki.dwFlags = i >= 3 ? KEYEVENTF_KEYUP : 0;
    }
    REQUIRE(SendInput(6, keys, sizeof(INPUT)) == 6);
#elif defined(Q_OS_MACOS)
    REQUIRE(desktoptest::type_keys({55 /* Command */, 58 /* Option */, 56 /* Shift */, 101 /* F9 */}));
#else
    REQUIRE(desktoptest::type_keys({0xffe3 /* Control_L */, 0xffe9 /* Alt_L */, 0xffe1 /* Shift_L */, 0xffc6 /* F9 */}));
#endif
    REQUIRE(wait_until([&] { return captured.count() == 1; }, 15000));
    const Selection & selection = std::get<0>(captured.calls.at(0));
    CAPTURE(selection.note.toStdString());
    CHECK(selection.text == wanted);
    CHECK(app->reader().active());
    CHECK(app->reader().request().text == wanted);
    CHECK(app->reader().request().source == QLatin1String("selection"));
    REQUIRE(app->history() != nullptr);
    CHECK(app->history()->list().first().source == QLatin1String("selection"));
    REQUIRE(wait_until([&] { return app->reader().state() == Reader::State::Speaking; }, kPatience));
    app->reader().stop();
    MESSAGE("the shortcut read the selection of the window in front (through "
            << std::string(selection.method == Selection::Method::Accessibility ? "accessibility"
                           : selection.method == Selection::Method::Primary     ? "the primary selection"
                                                                                : "the copy keystroke")
            << ")");
}
