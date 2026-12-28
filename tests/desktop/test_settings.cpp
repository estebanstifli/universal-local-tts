// The settings file: defaults, what survives a restart, and values kept inside their limits.

#include <doctest/doctest.h>

#include <QDir>
#include <QFile>

#include "platform/native_events.h"
#include "settings.h"
#include "support.h"

using namespace utts::reader;

namespace {

QString settings_file() { return QDir(desktoptest::temp_dir()).filePath(QStringLiteral("settings.ini")); }

// The keys held with the letters of the shortcuts the program comes with. On a Mac they are
// Control and Option, which Qt calls Meta and Alt: with Command, the letters are menu commands
// in many applications.
#ifdef Q_OS_MACOS
constexpr Qt::KeyboardModifiers kHeld = Qt::MetaModifier | Qt::AltModifier;
#else
constexpr Qt::KeyboardModifiers kHeld = Qt::ControlModifier | Qt::AltModifier;
#endif

}  // namespace

TEST_CASE("settings: the data folder is in the local profile, next to the service's") {
#ifdef Q_OS_WIN
    const QString local = QDir::cleanPath(QDir::fromNativeSeparators(qEnvironmentVariable("LOCALAPPDATA")));
    REQUIRE(!local.isEmpty());
    const QString expected = local + QStringLiteral("/UniversalTTS/Reader");
    const QString folder = QStringLiteral("/Reader");
#elif defined(Q_OS_MACOS)
    const QString local = QDir::cleanPath(QDir::homePath() + QStringLiteral("/Library/Application Support"));
    const QString expected = local + QStringLiteral("/UniversalTTS/Reader");
    const QString folder = QStringLiteral("/Reader");
#else
    // $XDG_DATA_HOME, or ~/.local/share without it.
    const QString given = qEnvironmentVariable("XDG_DATA_HOME");
    const QString local = QDir::cleanPath(given.isEmpty() ? QDir::homePath() + QStringLiteral("/.local/share") : given);
    const QString expected = local + QStringLiteral("/universal-tts/reader");
    const QString folder = QStringLiteral("/reader");
#endif
    CHECK(QDir::cleanPath(defaultDataDir()).compare(expected, Qt::CaseInsensitive) == 0);

    // UTTS_DATA_DIR moves it, with everything else the programs keep, when it is a full path.
    const QString elsewhere = QDir::cleanPath(QDir::tempPath() + QStringLiteral("/utts carried"));
    qputenv("UTTS_DATA_DIR", QDir::toNativeSeparators(elsewhere).toUtf8());
    CHECK(QDir::cleanPath(defaultDataDir()) == elsewhere + folder);
    qputenv("UTTS_DATA_DIR", "somewhere");
    CHECK(QDir::cleanPath(defaultDataDir()).compare(expected, Qt::CaseInsensitive) == 0);
    qunsetenv("UTTS_DATA_DIR");
    CHECK(QDir::cleanPath(defaultDataDir()).compare(expected, Qt::CaseInsensitive) == 0);
}

TEST_CASE("settings: a new file gives the documented defaults") {
    const Settings settings(settings_file());
    CHECK(settings.voice().isEmpty());
    CHECK(settings.speed() == doctest::Approx(1.0));
    CHECK(settings.shortcut(Shortcut::ReadSelection) == QKeySequence(kHeld | Qt::Key_R));
    CHECK(settings.shortcut(Shortcut::PauseResume) == QKeySequence(kHeld | Qt::Key_P));
    CHECK(settings.shortcut(Shortcut::Stop) == QKeySequence(kHeld | Qt::Key_S));
    CHECK(settings.copyFallback());
    CHECK(settings.showPlayer());
    CHECK(settings.playerPosition().isNull());
    CHECK(settings.historyEnabled());
    CHECK(settings.historyDays() == 30);
    CHECK(settings.theme() == QLatin1String("system"));
    CHECK(settings.exportFormat() == QLatin1String("mp3"));
    CHECK(settings.firstRun());
}

TEST_CASE("settings: the format last saved in is remembered, and nonsense is not") {
    const QString file = settings_file();
    {
        Settings settings(file);
        settings.setExportFormat(QStringLiteral("wav"));
    }
    {
        Settings settings(file);
        CHECK(settings.exportFormat() == QLatin1String("wav"));
        settings.setExportFormat(QStringLiteral("ogg"));
        CHECK(settings.exportFormat() == QLatin1String("mp3"));
    }
}

TEST_CASE("settings: what is set is there after a restart") {
    const QString file = settings_file();
    {
        Settings settings(file);
        settings.setVoice(QStringLiteral("ef_dora"));
        settings.setSpeed(1.4);
        settings.setShortcut(Shortcut::ReadSelection, QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F9));
        settings.setShortcut(Shortcut::Stop, QKeySequence());
        settings.setCopyFallback(false);
        settings.setShowPlayer(false);
        settings.setPlayerPosition(QPoint(-1200, 340));  // a monitor to the left of the main one
        settings.setHistoryEnabled(false);
        settings.setHistoryDays(7);
        settings.setTheme(QStringLiteral("dark"));
        settings.setFirstRunDone();
    }
    const Settings settings(file);
    CHECK(settings.voice() == QLatin1String("ef_dora"));
    CHECK(settings.speed() == doctest::Approx(1.4));
    CHECK(settings.shortcut(Shortcut::ReadSelection) == QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F9));
    CHECK(settings.shortcut(Shortcut::PauseResume) == QKeySequence(kHeld | Qt::Key_P));
    // Turned off is not the same as never set: the default does not come back.
    CHECK(settings.shortcut(Shortcut::Stop).isEmpty());
    CHECK_FALSE(settings.copyFallback());
    CHECK_FALSE(settings.showPlayer());
    CHECK(settings.playerPosition() == QPoint(-1200, 340));
    CHECK_FALSE(settings.historyEnabled());
    CHECK(settings.historyDays() == 7);
    CHECK(settings.theme() == QLatin1String("dark"));
    CHECK_FALSE(settings.firstRun());
}

TEST_CASE("settings: values outside their limits are brought back inside") {
    const QString file = settings_file();
    Settings settings(file);
    settings.setSpeed(9.0);
    CHECK(settings.speed() == doctest::Approx(Settings::kMaxSpeed));
    settings.setSpeed(0.01);
    CHECK(settings.speed() == doctest::Approx(Settings::kMinSpeed));
    settings.setHistoryDays(-5);
    CHECK(settings.historyDays() == 0);
    settings.setHistoryDays(1000000);
    CHECK(settings.historyDays() == 3650);

    SUBCASE("also when the file was edited by hand") {
        {
            QFile raw(file);
            REQUIRE(raw.open(QIODevice::WriteOnly | QIODevice::Truncate));
            raw.write("[reading]\nspeed=250\n[history]\ndays=-3\n[appearance]\ntheme=neon\n[shortcuts]\nstop=not a key\n");
        }
        const Settings edited(file);
        CHECK(edited.speed() == doctest::Approx(Settings::kMaxSpeed));
        CHECK(edited.historyDays() == 0);
        CHECK(edited.theme() == QLatin1String("system"));
        CHECK(edited.shortcut(Shortcut::ReadSelection) == Settings::defaultShortcut(Shortcut::ReadSelection));
        // Nonsense in a shortcut never becomes a registered key.
        quint32 modifiers = 0;
        quint32 key = 0;
        CHECK_FALSE(nativeShortcut(edited.shortcut(Shortcut::Stop), modifiers, key));
    }
}

TEST_CASE("settings: changed() is sent for a new value only") {
    Settings settings(settings_file());
    desktoptest::Spy<> spy(&settings, &Settings::changed);
    settings.setSpeed(1.2);
    CHECK(spy.count() == 1);
    settings.setSpeed(1.2);
    CHECK(spy.count() == 1);
    settings.setVoice(QStringLiteral("af_heart"));
    CHECK(spy.count() == 2);
}
