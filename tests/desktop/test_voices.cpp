// The recorded voices: making a recording fit to copy a voice from, the window that records or
// takes a file and asks what the law asks, and adding and deleting through the real service.
// And the pictures of the menus, the toolbar and the buttons.

#include <doctest/doctest.h>

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QToolBar>
#include <QToolButton>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <memory>

#include "app.h"
#include "recordings.h"
#include "support.h"
#include "ui/icons.h"
#include "ui/models_dialog.h"
#include "ui/voices_dialog.h"
#include "ui/waveform_view.h"
#include "utts/core/audio/pcm.h"
#include "utts/core/models/voice_store.h"
#include "utts/core/platform/platform.h"

using namespace utts::reader;
using desktoptest::wait_until;

namespace {

constexpr int kPatience = 60000;

// A voice as a microphone would hear it: silence, a tone that swells and fades, silence.
Clip spoken(double seconds, int sample_rate = 24000, double loudness = 0.25, double lead = 0.5) {
    Clip clip;
    clip.sample_rate = sample_rate;
    const auto quiet = static_cast<size_t>(lead * sample_rate);
    const auto voiced = static_cast<size_t>(seconds * sample_rate);
    clip.samples.assign(quiet, 0);
    for (size_t i = 0; i < voiced; ++i) {
        const double edge = std::min({1.0, i / (0.02 * sample_rate), (voiced - i) / (0.02 * sample_rate)});
        clip.samples.push_back(
            static_cast<std::int16_t>(32767.0 * loudness * edge * std::sin(2.0 * 3.14159265358979 * 180.0 * static_cast<double>(i) / sample_rate)));
    }
    clip.samples.insert(clip.samples.end(), quiet, 0);
    return clip;
}

int peak_of(const Clip & clip) {
    int peak = 0;
    for (const std::int16_t sample : clip.samples) peak = std::max(peak, std::abs(static_cast<int>(sample)));
    return peak;
}

// A microphone that hears what the test gives it.
class FakeMicrophone : public Microphone {
public:
    explicit FakeMicrophone(Clip heard, bool available = true) : heard_(std::move(heard)), available_(available) {}
    void start(int sample_rate, double max_seconds) override {
        if (!available_) throw std::runtime_error("no microphone");
        rate = sample_rate;
        longest = max_seconds;
        running = true;
    }
    std::vector<std::int16_t> stop() override {
        running = false;
        return heard_.samples;
    }
    double seconds() const override { return running ? 1.0 : 0.0; }
    bool full() const override { return false; }
    float level() const override { return 0.3f; }

    int rate = 0;
    double longest = 0;
    bool running = false;

private:
    Clip heard_;
    bool available_;
};

// The pointer and the keys, given to a widget as the system would give them.
void pointer(QWidget & widget, QEvent::Type type, int x, Qt::MouseButton button, Qt::MouseButtons held) {
    const QPointF at(x, widget.height() / 2.0);
    QMouseEvent event(type, at, widget.mapToGlobal(at), button, held, Qt::NoModifier);
    QCoreApplication::sendEvent(&widget, &event);
}

void drag(QWidget & widget, int from, int to) {
    pointer(widget, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    pointer(widget, QEvent::MouseMove, (from + to) / 2, Qt::NoButton, Qt::LeftButton);
    pointer(widget, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
    pointer(widget, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
}

void press_key(QWidget & widget, int key, Qt::KeyboardModifiers with = Qt::NoModifier) {
    QKeyEvent event(QEvent::KeyPress, key, with);
    QCoreApplication::sendEvent(&widget, &event);
}

void write_wav(const QString & path, int sample_rate, int channels, const std::vector<std::int16_t> & samples) {
    utts::AudioFormat format;
    format.sample_rate = sample_rate;
    format.channels = channels;
    utts::audio::write_wav_file(utts::platform::path_from_utf8(path.toStdString()), format, samples);
}

struct TestApp {
    TestApp() : directory(desktoptest::temp_dir()) {
        {
            Settings settings(QDir(directory).filePath(QStringLiteral("settings.ini")));
#ifdef Q_OS_WIN
            settings.setShortcut(Shortcut::ReadSelection, QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_F16));
            settings.setShortcut(Shortcut::PauseResume, QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_F15));
            settings.setShortcut(Shortcut::Stop, QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_F14));
#else
            settings.setShortcut(Shortcut::ReadSelection, QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_F5));
            settings.setShortcut(Shortcut::PauseResume, QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_F6));
            settings.setShortcut(Shortcut::Stop, QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_F7));
#endif
            settings.setShowPlayer(false);
            settings.setFirstRunDone();
        }
        app = std::make_unique<App>(directory, QStringLiteral("test-") + QUuid::createUuid().toString(QUuid::Id128));
    }
    App * operator->() { return app.get(); }

    QString directory;
    std::unique_ptr<App> app;
};

}  // namespace

TEST_CASE("pictures: every picture the program shows is inside it, at every size it is asked for") {
    for (const Picture picture : {Picture::Open,   Picture::Clipboard, Picture::Selection, Picture::SaveAudio,  Picture::History,
                                  Picture::Models, Picture::Voices,    Picture::Settings,  Picture::Play,       Picture::Pause,
                                  Picture::Stop,   Picture::Record,    Picture::Import,    Picture::Folder,     Picture::Speaker,
                                  Picture::Trash,  Picture::Artificial, Picture::Consent,  Picture::Download,   Picture::Done}) {
        CAPTURE(static_cast<int>(picture));
        const QIcon icon = pictureIcon(picture);
        CHECK_FALSE(icon.isNull());
        CHECK(icon.availableSizes().contains(QSize(16, 16)));
        CHECK(icon.availableSizes().contains(QSize(32, 32)));
        const QPixmap pixmap = picturePixmap(picture, 48);
        REQUIRE(pixmap.size() == QSize(48, 48));
        // Drawn on nothing: the corners show the window through, the middle is the drawing.
        const QImage image = pixmap.toImage();
        CHECK(qAlpha(image.pixel(0, 0)) == 0);
        CHECK(qAlpha(image.pixel(24, 24)) > 200);
    }
    CHECK(mascotAtMicrophonePixmap(96).size() == QSize(96, 96));
}

TEST_CASE("pictures: the window has a toolbar with what is done most, and its menus show the same pictures") {
    TestApp app;
    auto * const bar = app->window().findChild<QToolBar *>(QStringLiteral("toolbar"));
    REQUIRE(bar != nullptr);
    CHECK_FALSE(bar->isMovable());
    QStringList words;
    for (const QAction * const action : bar->actions()) {
        if (action->isSeparator()) continue;
        CAPTURE(action->text().toStdString());
        CHECK_FALSE(action->icon().isNull());
        CHECK_FALSE(action->toolTip().isEmpty());
        // A word or two under the picture, not the text of the menu with its shortcut.
        CHECK(action->iconText().size() <= 12);
        CHECK_FALSE(action->iconText().contains(QLatin1Char('&')));
        words << action->iconText();
        // A button of the toolbar is reached with the keyboard and named to a screen reader.
        auto * const button = qobject_cast<QToolButton *>(bar->widgetForAction(const_cast<QAction *>(action)));
        REQUIRE(button != nullptr);
        CHECK(button->text() == action->iconText());
        CHECK((button->focusPolicy() & Qt::TabFocus) != 0);
    }
    CHECK(words == QStringList{QStringLiteral("Open"), QStringLiteral("Clipboard"), QStringLiteral("Selection"), QStringLiteral("Save audio"),
                               QStringLiteral("Voices"), QStringLiteral("Models"), QStringLiteral("History"), QStringLiteral("Settings")});
    // The menus offer the recorded voices and what the program says about artificial speech.
    QStringList entries;
    for (const QAction * const menu : app->window().menuBar()->actions()) {
        if (!menu->menu()) continue;
        for (const QAction * const action : menu->menu()->actions()) entries << action->text();
    }
    CHECK(entries.contains(QStringLiteral("Recorded &voices...")));
    CHECK(entries.contains(QStringLiteral("Artificial &voices and the law...")));
    CHECK(artificialSpeechNotice().contains(QLatin1String("Regulation (EU) 2024/1689")));
    CHECK(artificialSpeechNotice().contains(QLatin1String("permission")));
}

TEST_CASE("recorded voices: the name of a voice's files is made of the letters of its name") {
    CHECK(recordingId(QStringLiteral("Abuela Ana")) == QLatin1String("abuela-ana"));
    CHECK(recordingId(QString::fromUtf8("  Jos\u00e9  Mar\u00eda!  ")) == QLatin1String("jose-maria"));
    CHECK(recordingId(QString::fromUtf8("Fran\u00e7ois (2)")) == QLatin1String("francois-2"));
    CHECK(recordingId(QStringLiteral("a/b+c|d")) == QLatin1String("a-b-c-d"));
    CHECK(recordingId(QStringLiteral("???")) == QLatin1String("voice"));
    CHECK(recordingId(QString()) == QLatin1String("voice"));
    // Letters of other alphabets stay: a folder holds them.
    CHECK(recordingId(QString::fromUtf8("\u0411\u0430\u0431\u0443\u0448\u043a\u0430 2")) ==
          QString::fromUtf8("\u0431\u0430\u0431\u0443\u0448\u043a\u0430-2"));
    for (const QString & name : {QStringLiteral("Abuela Ana"), QString::fromUtf8("\u0411\u0430\u0431\u0443\u0448\u043a\u0430"), QStringLiteral("???")}) {
        CHECK(utts::usable_voice_id(recordingId(name).toStdString()));
    }
    // A script to read aloud in the language of the recording, English when there is none.
    CHECK(recordingScript(QStringLiteral("es-MX")).startsWith(QLatin1String("Hola")));
    CHECK(recordingScript(QStringLiteral("fr-FR")).startsWith(QLatin1String("Bonjour")));
    CHECK(recordingScript(QStringLiteral("ja-JP")).startsWith(QLatin1String("Hello")));
}

TEST_CASE("recorded voices: a recording is made fit to copy a voice from, or said to be no use") {
    // The silence around the voice goes, but for a breath of it, and a quiet voice is made louder.
    Clip clip = spoken(6.0, 24000, 0.1, 1.0);
    ClipCheck check = tidyClip(clip);
    CHECK(check.problem == ClipCheck::Problem::None);
    CHECK_FALSE(check.clipped);
    CHECK_FALSE(check.shortened);
    CHECK(clip.seconds() > 6.0);
    CHECK(clip.seconds() < 6.6);
    CHECK(peak_of(clip) > 26000);
    CHECK(peak_of(clip) < 32000);

    // A voice that is loud enough is left as loud as it was.
    clip = spoken(6.0, 24000, 0.8);
    tidyClip(clip);
    CHECK(peak_of(clip) == doctest::Approx(0.8 * 32767).epsilon(0.01));

    // Nothing but the hiss of a microphone that is off: no voice.
    clip = spoken(6.0, 24000, 0.004);
    CHECK(tidyClip(clip).problem == ClipCheck::Problem::Silent);
    Clip nothing;
    CHECK(tidyClip(nothing).problem == ClipCheck::Problem::Silent);

    // Too little of a voice to copy it.
    clip = spoken(1.0);
    CHECK(tidyClip(clip).problem == ClipCheck::Problem::TooShort);

    // More than a voice is copied from: the first thirty seconds.
    clip = spoken(41.0, 8000);
    check = tidyClip(clip);
    CHECK(check.problem == ClipCheck::Problem::None);
    CHECK(check.shortened);
    CHECK(clip.seconds() == doctest::Approx(utts::kLongestVoiceSeconds).epsilon(0.001));

    // Louder than the microphone could hold.
    clip = spoken(6.0, 24000, 1.6);
    for (std::int16_t & sample : clip.samples) sample = static_cast<std::int16_t>(std::clamp(static_cast<int>(sample) * 4, -32767, 32767));
    CHECK(tidyClip(clip).clipped);
}

TEST_CASE("recorded voices: where the voice is in a recording is found without changing it, and any part of it can be kept") {
    // A second of silence, six of voice, a second of silence.
    const Clip heard = spoken(6.0, 24000, 0.1, 1.0);
    Clip clip = heard;
    const ClipCheck check = examineClip(clip);
    CHECK(clip.samples == heard.samples);
    CHECK(check.problem == ClipCheck::Problem::None);
    // The voice, with a breath of room before it and after it.
    CHECK(check.voice.begin == doctest::Approx(0.85 * 24000).epsilon(0.01));
    CHECK(check.voice.end == doctest::Approx(7.25 * 24000).epsilon(0.01));

    // The part found, as it is kept: louder, since it was quiet.
    Clip kept = cutClip(clip, check.voice);
    CHECK(kept.sample_rate == 24000);
    CHECK(kept.samples.size() == check.voice.size());
    CHECK(peak_of(kept) > 26000);

    // A part cut out of the middle of the voice begins and ends without a click: from nothing.
    kept = cutClip(clip, ClipRange{3 * 24000, 5 * 24000});
    CHECK(kept.samples.size() == static_cast<size_t>(2 * 24000));
    CHECK(kept.samples.front() == 0);
    CHECK(kept.samples.back() == 0);
    CHECK(std::abs(kept.samples[10]) < 6000);
    CHECK(peak_of(kept) > 26000);

    // A part that reaches past the end stops at the end, and no part at all is no sound.
    CHECK(cutClip(clip, ClipRange{7 * 24000, 100 * 24000}).samples.size() == clip.samples.size() - static_cast<size_t>(7 * 24000));
    CHECK(cutClip(clip, ClipRange{500, 500}).empty());
    CHECK(cutClip(clip, ClipRange{900, 500}).empty());

    // Of a recording longer than a voice is copied from, the first thirty seconds of the voice.
    const ClipCheck longer = examineClip(spoken(41.0, 8000));
    CHECK(longer.shortened);
    CHECK(longer.voice.size() == static_cast<size_t>(30 * 8000));
    CHECK(examineClip(Clip()).problem == ClipCheck::Problem::Silent);
}

TEST_CASE("recorded voices: the box over the sound is dragged by its edges, moved, drawn anew and moved with the keys") {
    WaveformView view;
    view.setAttribute(Qt::WA_DontShowOnScreen);
    // Two pixels of frame on each side: 400 to draw in, and with twenty seconds at a thousand
    // samples a second, fifty samples to a pixel.
    view.resize(404, 100);
    view.setLimits(2.0, 30.0);
    view.setPlaceholder(QStringLiteral("Nothing yet."));
    int changes = 0;
    QObject::connect(&view, &WaveformView::selectionChanged, [&] { ++changes; });
    CHECK(view.clip().empty());
    CHECK_FALSE(view.grab().isNull());
    // With nothing in it, the pointer and the keys do nothing.
    drag(view, 50, 300);
    press_key(view, Qt::Key_Right);
    CHECK(changes == 0);

    view.setClip(spoken(18.0, 1000, 0.3, 1.0), ClipRange{1000, 19000});
    CHECK(view.clip().samples.size() == 20000);
    CHECK(view.selection() == ClipRange{1000, 19000});
    CHECK(changes == 1);
    CHECK(view.xOf(0) == 2);
    CHECK(view.xOf(20000) == 402);
    CHECK(view.sampleAt(202) == 10000);
    CHECK_FALSE(view.grab().isNull());

    // Each edge is dragged to where the voice begins and ends.
    drag(view, view.xOf(1000), view.xOf(5000));
    CHECK(view.selection() == ClipRange{5000, 19000});
    drag(view, view.xOf(19000), view.xOf(15000));
    CHECK(view.selection() == ClipRange{5000, 15000});
    // An edge does not cross the other: two seconds are the least that is kept.
    drag(view, view.xOf(5000), 400);
    CHECK(view.selection() == ClipRange{13000, 15000});
    // And it stops at the end of the recording, wherever the pointer goes.
    drag(view, view.xOf(15000), 500);
    CHECK(view.selection() == ClipRange{13000, 20000});

    // Taken by its middle, the box moves whole, and stays inside the recording.
    drag(view, view.xOf(16500), view.xOf(6500));
    CHECK(view.selection() == ClipRange{3000, 10000});
    drag(view, view.xOf(6500), -300);
    CHECK(view.selection() == ClipRange{0, 7000});

    // A click outside it changes nothing; a drag there draws another box, in either direction.
    const int before = changes;
    pointer(view, QEvent::MouseButtonPress, 350, Qt::LeftButton, Qt::LeftButton);
    pointer(view, QEvent::MouseMove, 351, Qt::NoButton, Qt::LeftButton);
    pointer(view, QEvent::MouseButtonRelease, 351, Qt::LeftButton, Qt::NoButton);
    CHECK(view.selection() == ClipRange{0, 7000});
    CHECK(changes == before);
    drag(view, view.xOf(15000), view.xOf(18000));
    CHECK(view.selection() == ClipRange{15000, 18000});
    drag(view, view.xOf(10000), view.xOf(9500));  // half a second, backwards: the least there may be
    CHECK(view.selection() == ClipRange{8000, 10000});
    CHECK(changes > before);

    // No more is kept than a voice is copied from.
    view.setLimits(2.0, 8.0);
    CHECK(view.selection() == ClipRange{8000, 10000});
    drag(view, view.xOf(10000), 402);
    CHECK(view.selection() == ClipRange{8000, 16000});
    view.setSelection(ClipRange{0, 20000});
    CHECK(view.selection() == ClipRange{0, 8000});

    // The keys: Left and Right move where it begins, with Shift where it ends, a tenth of a
    // second at a time and a second with Ctrl.
    press_key(view, Qt::Key_Right);
    CHECK(view.selection() == ClipRange{100, 8000});
    press_key(view, Qt::Key_Right, Qt::ShiftModifier);
    CHECK(view.selection() == ClipRange{100, 8100});
    press_key(view, Qt::Key_Left, Qt::ControlModifier);  // it is as long as it may be already
    CHECK(view.selection() == ClipRange{100, 8100});
    press_key(view, Qt::Key_Left, Qt::ShiftModifier | Qt::ControlModifier);
    CHECK(view.selection() == ClipRange{100, 7100});
    press_key(view, Qt::Key_Left, Qt::ControlModifier);
    CHECK(view.selection() == ClipRange{0, 7100});
    press_key(view, Qt::Key_Left);  // there is nothing before the beginning
    CHECK(view.selection() == ClipRange{0, 7100});

    // Where the sound being listened to is.
    view.setPlayhead(3.5);
    CHECK(view.playhead() == 3.5);
    CHECK_FALSE(view.grab().isNull());

    // While a recording is made there is no box, only what the microphone hears so far.
    view.startLive(30.0);
    CHECK(view.live());
    CHECK(view.clip().empty());
    CHECK(view.selection() == ClipRange{});
    view.addLevel(0.1, 0.2f);
    view.addLevel(0.2, 0.5f);
    CHECK(view.levelCount() == 2);
    CHECK_FALSE(view.grab().isNull());
    drag(view, 50, 300);
    CHECK(view.selection() == ClipRange{});
    view.setClip(spoken(4.0, 1000), ClipRange{0, 5000});
    CHECK_FALSE(view.live());
    CHECK(view.levelCount() == 0);
    CHECK(view.selection() == ClipRange{0, 5000});
    view.clear();
    CHECK(view.clip().empty());
}

TEST_CASE("recorded voices: listening says how far into the recording the sound is") {
    // The tests play into a device that makes no sound, at the pace of one that does.
    REQUIRE(qgetenv("UTTS_AUDIO_BACKEND") == "null");
    ClipPlayer player;
    CHECK(player.position() == 0.0);
    player.play(spoken(1.0, 24000, 0.25, 0.1));
    CHECK(player.playing());
    REQUIRE(wait_until([&] { return player.position() > 0.2; }, 10000));
    CHECK(player.position() < 1.3);
    REQUIRE(wait_until([&] { return !player.playing(); }, 10000));
    CHECK(player.position() == 0.0);
}

TEST_CASE("recorded voices: the program's own microphone records, here from a device that hears nothing") {
    // The tests run with miniaudio's null device (UTTS_AUDIO_BACKEND=null), which gives silence
    // at the pace of a clock: what is checked is that a device is opened, that its samples are
    // kept at the rate asked for, that a recording ends at its longest, and that it starts again.
    REQUIRE(qgetenv("UTTS_AUDIO_BACKEND") == "null");
    const std::unique_ptr<Microphone> microphone = defaultMicrophone();
    CHECK(microphone->seconds() == 0.0);
    CHECK(microphone->stop().empty());

    microphone->start(AddVoiceDialog::kSampleRate, 30.0);
    REQUIRE(wait_until([&] { return microphone->seconds() >= 0.3; }, 10000));
    CHECK_FALSE(microphone->full());
    std::vector<std::int16_t> heard = microphone->stop();
    CHECK(heard.size() >= static_cast<size_t>(AddVoiceDialog::kSampleRate * 3 / 10));
    CHECK(heard.size() < static_cast<size_t>(AddVoiceDialog::kSampleRate * 10));
    CHECK(std::all_of(heard.begin(), heard.end(), [](std::int16_t sample) { return sample == 0; }));
    CHECK(microphone->level() == 0.0f);

    // One second is the shortest a recording may be told to last.
    microphone->start(AddVoiceDialog::kSampleRate, 1.0);
    REQUIRE(wait_until([&] { return microphone->full(); }, 15000));
    heard = microphone->stop();
    CHECK(heard.size() == static_cast<size_t>(AddVoiceDialog::kSampleRate));
    CHECK(microphone->stop().empty());
}

TEST_CASE("recorded voices: recording one asks for a voice, a name and the word that it may be copied") {
    AddVoiceDialog dialog(AddVoiceDialog::Source::Microphone, {QStringLiteral("es-ES"), QStringLiteral("xx-unknown")});
    dialog.setAttribute(Qt::WA_DontShowOnScreen);
    dialog.setTaken([](const QString & id) { return id == QLatin1String("mine"); });
    dialog.setReserved([](const QString & id) { return id == QLatin1String("kokoro-alex"); });
    auto * const name = dialog.findChild<QLineEdit *>(QStringLiteral("voice_name"));
    auto * const note = dialog.findChild<QLabel *>(QStringLiteral("voice_name_note"));
    auto * const language = dialog.findChild<QComboBox *>(QStringLiteral("voice_language"));
    auto * const gender = dialog.findChild<QComboBox *>(QStringLiteral("voice_gender"));
    auto * const text = dialog.findChild<QPlainTextEdit *>(QStringLiteral("voice_text"));
    auto * const record = dialog.findChild<QPushButton *>(QStringLiteral("voice_record"));
    auto * const browse = dialog.findChild<QPushButton *>(QStringLiteral("voice_browse"));
    auto * const listen = dialog.findChild<QPushButton *>(QStringLiteral("voice_listen"));
    auto * const state = dialog.findChild<QLabel *>(QStringLiteral("voice_state"));
    auto * const consent = dialog.findChild<QCheckBox *>(QStringLiteral("voice_consent"));
    auto * const save = dialog.findChild<QPushButton *>(QStringLiteral("voice_save"));
    auto * const wave = dialog.findChild<WaveformView *>(QStringLiteral("voice_wave"));
    auto * const kept = dialog.findChild<QLabel *>(QStringLiteral("voice_kept"));
    auto * const trim = dialog.findChild<QPushButton *>(QStringLiteral("voice_trim"));
    for (QObject * const widget :
         std::initializer_list<QObject *>{name, note, language, gender, text, record, browse, listen, state, consent, save, wave, kept, trim}) {
        REQUIRE(widget != nullptr);
    }
    CHECK(wave->clip().empty());
    CHECK(kept->text().isEmpty());
    CHECK_FALSE(trim->isEnabled());
    CHECK(browse->isHidden());
    CHECK_FALSE(record->isHidden());
    CHECK_FALSE(consent->isChecked());  // never ticked for the person
    CHECK_FALSE(save->isEnabled());
    CHECK_FALSE(listen->isEnabled());
    CHECK(save->toolTip() == QLatin1String("Record the voice first."));

    // The script to read follows the language, until the person writes words of their own.
    REQUIRE(language->findData(QStringLiteral("es-ES")) >= 0);
    REQUIRE(language->findData(QStringLiteral("en-US")) >= 0);
    language->setCurrentIndex(language->findData(QStringLiteral("es-ES")));
    CHECK(text->toPlainText() == recordingScript(QStringLiteral("es-ES")));
    language->setCurrentIndex(language->findData(QStringLiteral("en-US")));
    CHECK(text->toPlainText() == recordingScript(QStringLiteral("en-US")));

    // No microphone: said in words, and nothing is being recorded.
    dialog.setMicrophone(std::make_unique<FakeMicrophone>(Clip(), false));
    record->click();
    CHECK_FALSE(dialog.recording());
    CHECK(state->text().contains(QLatin1String("No microphone could be opened")));

    // A microphone that hears nothing.
    dialog.setMicrophone(std::make_unique<FakeMicrophone>(spoken(6.0, 24000, 0.001)));
    record->click();
    CHECK(dialog.recording());
    CHECK(record->text() == QLatin1String("&Stop"));
    CHECK_FALSE(save->isEnabled());
    // What the microphone hears is drawn as it comes.
    CHECK(wave->live());
    REQUIRE(wait_until([&] { return wave->levelCount() >= 2; }, 5000));
    record->click();
    CHECK_FALSE(dialog.recording());
    CHECK(state->text().contains(QLatin1String("Nothing was heard")));
    CHECK_FALSE(listen->isEnabled());
    CHECK_FALSE(wave->live());
    CHECK(wave->clip().empty());

    // Too short.
    dialog.setMicrophone(std::make_unique<FakeMicrophone>(spoken(1.0)));
    record->click();
    record->click();
    CHECK(state->text().contains(QLatin1String("too short")));

    // A voice. It is recorded at the rate of the recordings the program ships, for half a minute at most.
    auto microphone = std::make_unique<FakeMicrophone>(spoken(8.0));
    FakeMicrophone * const heard = microphone.get();
    dialog.setMicrophone(std::move(microphone));
    record->click();
    CHECK(heard->rate == AddVoiceDialog::kSampleRate);
    CHECK(heard->longest == utts::kLongestVoiceSeconds);
    record->click();
    CHECK(state->text().startsWith(QLatin1String("Recorded. The box over the sound is around your voice")));
    CHECK(record->text() == QLatin1String("&Record again"));
    CHECK(listen->isEnabled());
    CHECK_FALSE(save->isEnabled());
    CHECK(save->toolTip() == QLatin1String("Give the voice a name."));
    // The whole recording is drawn, half a second of silence at each end and all: the box is
    // around the voice, and the person moves it.
    CHECK(wave->clip().seconds() == doctest::Approx(9.0));
    const ClipRange found = wave->selection();
    CHECK(found.begin == doctest::Approx(0.35 * 24000).epsilon(0.02));
    CHECK(found.end == doctest::Approx(8.75 * 24000).epsilon(0.02));
    CHECK(kept->text().startsWith(QLatin1String("Kept: 8.4 seconds, from 0:00.4 to 0:08.7.")));
    CHECK(wave->accessibleDescription() == kept->text());
    CHECK_FALSE(trim->isEnabled());
    wave->setSelection(ClipRange{2 * 24000, 6 * 24000});
    CHECK(kept->text() == QLatin1String("Kept: 4.0 seconds, from 0:02.0 to 0:06.0. That is little: with ten seconds the copy is more like the voice."));
    CHECK(dialog.recording_result().clip.samples.size() == static_cast<size_t>(4 * 24000));
    CHECK(dialog.recording_result().clip.samples.front() == 0);
    CHECK(trim->isEnabled());
    // Listening plays that part, and shows where the sound is; moving the box ends it.
    listen->click();
    CHECK(listen->text() == QLatin1String("Stop &listening"));
    REQUIRE(wait_until([&] { return wave->playhead() > 2.1; }, 10000));
    CHECK(wave->playhead() < 6.2);
    press_key(*wave, Qt::Key_Right);
    CHECK(wave->selection() == ClipRange{2 * 24000 + 2400, 6 * 24000});
    CHECK(listen->text() == QLatin1String("&Listen"));
    CHECK(wave->playhead() < 0.0);
    // And the box goes back to where the voice was found.
    trim->click();
    CHECK(wave->selection() == found);
    CHECK_FALSE(trim->isEnabled());

    name->setText(QStringLiteral("Kokoro Alex"));
    CHECK(note->text().contains(QLatin1String("came with the program")));
    CHECK_FALSE(note->isHidden());
    consent->setChecked(true);
    CHECK_FALSE(save->isEnabled());  // that name is not the person's to take
    name->setText(QStringLiteral("Mine"));
    CHECK(note->text().contains(QLatin1String("saving replaces it")));
    CHECK(save->isEnabled());
    CHECK(save->text() == QLatin1String("&Replace"));
    name->setText(QString::fromUtf8("Abuela Ana"));
    CHECK(note->isHidden());
    CHECK(save->text() == QLatin1String("&Save"));
    CHECK(save->isEnabled());
    // Without the word that the voice may be copied, nothing is saved.
    consent->setChecked(false);
    CHECK_FALSE(save->isEnabled());
    CHECK(save->toolTip() == QLatin1String("Confirm that the voice is yours to copy."));
    consent->setChecked(true);
    gender->setCurrentIndex(gender->findData(QStringLiteral("female")));
    text->setPlainText(QStringLiteral("  Hello there,\n this is me.  "));

    const NewRecording made = dialog.recording_result();
    CHECK(made.name == QLatin1String("Abuela Ana"));
    CHECK(made.language == QLatin1String("en-US"));
    CHECK(made.gender == QLatin1String("female"));
    CHECK(made.text == QLatin1String("Hello there, this is me."));
    CHECK(made.clip.sample_rate == AddVoiceDialog::kSampleRate);
    CHECK(made.clip.seconds() > 8.0);
    CHECK(made.clip.seconds() < 8.6);

    // Recording again throws the first one away, and closing the window stops the microphone.
    auto second = std::make_unique<FakeMicrophone>(spoken(5.0));
    FakeMicrophone * const again = second.get();
    dialog.setMicrophone(std::move(second));
    record->click();
    CHECK(again->running);
    CHECK_FALSE(save->isEnabled());
    CHECK(wave->live());
    CHECK(kept->text().isEmpty());
    dialog.reject();
    CHECK_FALSE(again->running);
    CHECK_FALSE(dialog.recording());
}

TEST_CASE("recorded voices: a recording somebody has is taken from a WAV file") {
    const QString folder = desktoptest::temp_dir();
    AddVoiceDialog dialog(AddVoiceDialog::Source::File, {});
    dialog.setAttribute(Qt::WA_DontShowOnScreen);
    auto * const name = dialog.findChild<QLineEdit *>(QStringLiteral("voice_name"));
    auto * const record = dialog.findChild<QPushButton *>(QStringLiteral("voice_record"));
    auto * const browse = dialog.findChild<QPushButton *>(QStringLiteral("voice_browse"));
    auto * const state = dialog.findChild<QLabel *>(QStringLiteral("voice_state"));
    auto * const consent = dialog.findChild<QCheckBox *>(QStringLiteral("voice_consent"));
    auto * const save = dialog.findChild<QPushButton *>(QStringLiteral("voice_save"));
    auto * const text = dialog.findChild<QPlainTextEdit *>(QStringLiteral("voice_text"));
    auto * const wave = dialog.findChild<WaveformView *>(QStringLiteral("voice_wave"));
    auto * const kept = dialog.findChild<QLabel *>(QStringLiteral("voice_kept"));
    for (QObject * const widget : std::initializer_list<QObject *>{name, record, browse, state, consent, save, text, wave, kept}) REQUIRE(widget != nullptr);
    CHECK(record->isHidden());
    CHECK_FALSE(browse->isHidden());
    CHECK(text->toPlainText().isEmpty());  // nobody knows yet what is said in it
    CHECK(save->toolTip() == QLatin1String("Choose a recording first."));

    // Not a recording at all.
    const QString text_file = QDir(folder).filePath(QStringLiteral("notes.wav"));
    {
        QFile file(text_file);
        REQUIRE(file.open(QIODevice::WriteOnly));
        file.write("these are not samples");
    }
    QString chosen = text_file;
    dialog.setChooseFile([&] { return chosen; });
    browse->click();
    CHECK(state->text().contains(QLatin1String("not a recording the program can read")));
    CHECK_FALSE(save->isEnabled());
    dialog.useFile(QDir(folder).filePath(QStringLiteral("nowhere.wav")));
    CHECK(state->text() == QLatin1String("The file could not be opened."));

    // Forty seconds in stereo at the rate of a music file: one channel, and thirty seconds of it,
    // the first ones unless the person moves the box.
    const Clip mono = spoken(40.0, 44100, 0.3, 0.2);
    std::vector<std::int16_t> stereo;
    for (const std::int16_t sample : mono.samples) {
        stereo.push_back(sample);
        stereo.push_back(sample);
    }
    chosen = QDir(folder).filePath(QString::fromUtf8("T\u00eda Carmen.wav"));
    write_wav(chosen, 44100, 2, stereo);
    browse->click();
    CHECK(state->text().contains(QString::fromUtf8("T\u00eda Carmen.wav: 40.4 seconds.")));
    CHECK(state->text().contains(QLatin1String("A voice is copied from 30 seconds at most: move the box over the sound to choose which.")));
    CHECK(wave->clip().sample_rate == 44100);
    CHECK(wave->clip().seconds() == doctest::Approx(40.4));
    CHECK(wave->selection().begin == doctest::Approx(0.05 * 44100).epsilon(0.05));
    CHECK(wave->selection().size() == static_cast<size_t>(44100 * 30));
    CHECK(kept->text().startsWith(QLatin1String("Kept: 30.0 seconds, from 0:00.1 to 0:30.1.")));
    // The file was named after the person: so is the voice, until somebody says otherwise.
    CHECK(name->text() == QString::fromUtf8("T\u00eda Carmen"));
    CHECK_FALSE(save->isEnabled());
    consent->setChecked(true);
    CHECK(save->isEnabled());
    const NewRecording made = dialog.recording_result();
    CHECK(made.name == QString::fromUtf8("T\u00eda Carmen"));
    CHECK(made.text.isEmpty());
    CHECK(made.clip.sample_rate == 44100);
    CHECK(made.clip.samples.size() == static_cast<size_t>(44100 * 30));
    CHECK(recordingId(made.name) == QLatin1String("tia-carmen"));
    // The last thirty seconds instead; and never more than thirty.
    const size_t all = wave->clip().samples.size();
    wave->setSelection(ClipRange{all - static_cast<size_t>(44100 * 30), all});
    CHECK(kept->text().startsWith(QLatin1String("Kept: 30.0 seconds, from 0:10.4 to 0:40.4.")));
    CHECK(dialog.recording_result().clip.samples.size() == static_cast<size_t>(44100 * 30));
    wave->setSelection(ClipRange{0, all});
    CHECK(wave->selection() == ClipRange{0, static_cast<size_t>(44100 * 30)});
    CHECK(save->isEnabled());

    // The person choosing nothing changes nothing.
    chosen.clear();
    browse->click();
    CHECK(save->isEnabled());
}

TEST_CASE("recorded voices: one is added through the window, kept in the service's folder with the date of the consent, and deleted") {
    NEEDS_SERVICE();
    TestApp app;
    Recordings & recordings = app->recordings();
    VoicesDialog & dialog = *app->voicesDialog();
    dialog.setAttribute(Qt::WA_DontShowOnScreen);
    auto * const list = dialog.findChild<QListWidget *>(QStringLiteral("voices_list"));
    auto * const details = dialog.findChild<QLabel *>(QStringLiteral("voice_details"));
    auto * const problem = dialog.findChild<QLabel *>(QStringLiteral("voices_problem"));
    auto * const folder = dialog.findChild<QLabel *>(QStringLiteral("voices_folder"));
    auto * const record = dialog.findChild<QPushButton *>(QStringLiteral("voices_record"));
    auto * const import = dialog.findChild<QPushButton *>(QStringLiteral("voices_import"));
    auto * const listen = dialog.findChild<QPushButton *>(QStringLiteral("voices_listen"));
    auto * const remove = dialog.findChild<QPushButton *>(QStringLiteral("voices_remove"));
    auto * const more = dialog.findChild<QPushButton *>(QStringLiteral("voices_more"));
    for (QObject * const widget : std::initializer_list<QObject *>{list, details, problem, folder, record, import, listen, remove, more}) {
        REQUIRE(widget != nullptr);
    }
    // Until the service has answered there is nothing to add to.
    CHECK_FALSE(record->isEnabled());
    app->showVoices();
    REQUIRE(wait_until([&] { return recordings.loaded() && !recordings.busy(); }, kPatience));
    CHECK(record->isEnabled());
    CHECK(import->isEnabled());
    const QString voices_dir = desktoptest::service_voices_dir();
    CHECK(QDir(recordings.folder()) == QDir(voices_dir));
    CHECK(folder->text().contains(QDir::toNativeSeparators(voices_dir)));
    const int before = static_cast<int>(recordings.recordings().size());
    CHECK(list->count() == before);
    CHECK(recordings.find(QStringLiteral("abuela-ana")) == nullptr);

    // The window that adds is the tests' own here; cancelling it adds nothing.
    int asked = 0;
    bool agree = false;
    dialog.setAsk([&](AddVoiceDialog::Source source, NewRecording & recording) {
        ++asked;
        CHECK(source == AddVoiceDialog::Source::Microphone);
        recording.name = QStringLiteral("Abuela Ana");
        recording.language = QStringLiteral("es-ES");
        recording.gender = QStringLiteral("female");
        recording.text = QStringLiteral("Hola, esta es mi voz.");
        recording.clip = spoken(6.0);
        return agree;
    });
    record->click();
    CHECK(asked == 1);
    desktoptest::wait(200);
    CHECK_FALSE(recordings.busy());
    CHECK_FALSE(QFile::exists(QDir(voices_dir).filePath(QStringLiteral("abuela-ana.wav"))));

    agree = true;
    desktoptest::Spy<QString> added(&recordings, &Recordings::added);
    record->click();
    REQUIRE(wait_until([&] { return added.count() == 1; }, kPatience));
    CHECK(std::get<0>(added.calls[0]) == QLatin1String("abuela-ana"));
    // The service lists it, with what the person said of it; the window shows it selected.
    const RecordingInfo * const found = recordings.find(QStringLiteral("abuela-ana"));
    REQUIRE(found != nullptr);
    CHECK(found->name == QLatin1String("Abuela Ana"));
    CHECK(found->language == QLatin1String("es-ES"));
    CHECK(found->gender == QLatin1String("female"));
    CHECK(found->has_text);
    CHECK_FALSE(found->shipped);
    CHECK(recordings.recordings().first().id == QLatin1String("abuela-ana"));  // the person's own come first
    CHECK(list->count() == before + 1);
    CHECK(dialog.selectedId() == QLatin1String("abuela-ana"));
    CHECK(list->currentItem()->text() == QLatin1String("Abuela Ana - Spanish (Spain)"));
    CHECK(details->text().contains(QLatin1String("You added it.")));
    CHECK(details->text().contains(QLatin1String("Gender: Female")));
    CHECK(list->currentItem()->data(Qt::AccessibleDescriptionRole).toString() == details->text());
    CHECK(problem->text().contains(QLatin1String("Abuela Ana was added.")));
    CHECK(remove->isEnabled());
    CHECK(listen->isEnabled());

    // In the folder: the sound, what is said in it, and when the person said it was theirs to copy.
    const QDir store(voices_dir);
    REQUIRE(QFile::exists(store.filePath(QStringLiteral("abuela-ana.wav"))));
    CHECK(recordings.soundFile(QStringLiteral("abuela-ana")) == store.filePath(QStringLiteral("abuela-ana.wav")));
    const Clip kept = loadClip(store.filePath(QStringLiteral("abuela-ana.wav")));
    CHECK(kept.sample_rate == 24000);
    CHECK(kept.seconds() == doctest::Approx(7.0).epsilon(0.01));  // as it was given: the window that records tidies it
    // Read and closed: a file that a program holds open cannot be deleted on Windows.
    const auto contents = [&](const QString & name) {
        QFile file(store.filePath(name));
        REQUIRE(file.open(QIODevice::ReadOnly));
        return file.readAll();
    };
    const QJsonObject described = QJsonDocument::fromJson(contents(QStringLiteral("abuela-ana.json"))).object();
    CHECK(described.value(QLatin1String("name")).toString() == QLatin1String("Abuela Ana"));
    const QDateTime consent = QDateTime::fromString(described.value(QLatin1String("consent")).toString(), Qt::ISODate);
    CHECK(consent.isValid());
    CHECK(qAbs(consent.secsTo(QDateTime::currentDateTimeUtc())) < 600);
    CHECK(contents(QStringLiteral("prompt_text")).contains("abuela-ana|Hola, esta es mi voz.\n"));

    // Listening plays the recording itself, and can be stopped.
    listen->click();
    CHECK(listen->text() == QLatin1String("Stop &listening"));
    listen->click();
    CHECK(listen->text() == QLatin1String("&Listen"));

    // "More about this..." asks for what the program says about artificial speech. The program
    // answers with a window that waits for its Close button: not here, where nobody presses it.
    REQUIRE(QObject::disconnect(&dialog, &VoicesDialog::noticeRequested, app.app.get(), nullptr));
    desktoptest::Spy<> notice(&dialog, &VoicesDialog::noticeRequested);
    more->click();
    CHECK(notice.count() == 1);

    // Deleting asks first, by name; "no" deletes nothing.
    QStringList questions;
    bool yes = false;
    dialog.setConfirm([&](const QString & title, const QString & text, const QString & action) {
        questions << title + QLatin1Char('|') + text + QLatin1Char('|') + action;
        return yes;
    });
    remove->click();
    REQUIRE(questions.size() == 1);
    CHECK(questions[0].startsWith(QLatin1String("Delete a voice|Delete the voice Abuela Ana?")));
    CHECK(questions[0].endsWith(QLatin1String("|Delete")));
    desktoptest::wait(200);
    CHECK(QFile::exists(store.filePath(QStringLiteral("abuela-ana.wav"))));
    yes = true;
    remove->click();
    REQUIRE(wait_until([&] { return !recordings.busy() && recordings.find(QStringLiteral("abuela-ana")) == nullptr; }, kPatience));
    CHECK_FALSE(QFile::exists(store.filePath(QStringLiteral("abuela-ana.wav"))));
    CHECK_FALSE(QFile::exists(store.filePath(QStringLiteral("abuela-ana.json"))));
    CHECK(list->count() == before);

    // The voices that came with the program are not the person's to delete.
    for (const RecordingInfo & recording : recordings.recordings()) {
        if (!recording.shipped) continue;
        dialog.select(recording.id);
        CHECK_FALSE(remove->isEnabled());
        CHECK(details->text().contains(QLatin1String("It came with the program")));
        break;
    }
}

TEST_CASE("recorded voices: the window of the models finds the ones that speak with a recording") {
    ModelEntry plain;
    plain.clones = false;
    CHECK_FALSE(ModelsDialog::speaksWithRecordings(plain));
    ModelEntry listed;
    listed.clones = true;  // the word of the catalog, until the model is tried
    CHECK(ModelsDialog::speaksWithRecordings(listed));
    ModelEntry tried = listed;
    tried.installed = true;
    tried.prepared = QStringLiteral("ready");
    tried.recorded_voices = false;  // tried, and it does not
    CHECK_FALSE(ModelsDialog::speaksWithRecordings(tried));
    tried.recorded_voices = true;
    CHECK(ModelsDialog::speaksWithRecordings(tried));
    ModelEntry broken = listed;
    broken.installed = true;
    broken.prepared = QStringLiteral("failed");
    CHECK_FALSE(ModelsDialog::speaksWithRecordings(broken));
}
