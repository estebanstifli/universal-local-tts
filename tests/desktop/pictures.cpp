// Not a test: pictures of the application's windows, drawn into files without ever showing a
// window, to look at what a change did to them.
//
//   utts_desktop_tests --pictures <folder>
//
// The windows are those of a real application object, on a data directory of its own and with
// shortcuts no keyboard has. It talks to the service that UTTS_ENDPOINT names, so the lists
// show what that service has; without one they show what the windows look like while they wait.

#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QKeySequence>
#include <QLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QStyleHints>

#include <cmath>
#include <cstdio>
#include <memory>

#include "app.h"
#include "support.h"
#include "ui/history_dialog.h"
#include "ui/icons.h"
#include "ui/models_dialog.h"
#include "ui/settings_dialog.h"
#include "ui/voice_picker.h"
#include "ui/voices_dialog.h"
#include "ui/waveform_view.h"

namespace desktoptest {

namespace {

using namespace utts::reader;

// A microphone that hears something like a person talking: silence, a voice that rises and
// falls with its syllables, silence. Enough for the window to have something to draw.
class ToneMicrophone : public Microphone {
public:
    void start(int sample_rate, double) override {
        rate_ = sample_rate;
        heard_ = 0.0;
    }
    std::vector<std::int16_t> stop() override {
        std::vector<std::int16_t> samples(static_cast<size_t>(rate_) * 11);
        for (size_t i = 0; i < samples.size(); ++i) {
            const double t = static_cast<double>(i) / rate_;
            samples[i] = static_cast<std::int16_t>(loudness(t) * 32767.0 * std::sin(2.0 * 3.14159265358979 * 170.0 * t));
        }
        return samples;
    }
    double seconds() const override { return heard_; }
    bool full() const override { return false; }
    // Each time the window asks, a quarter of a second more has been heard.
    float level() const override {
        heard_ += 0.25;
        return static_cast<float>(loudness(heard_));
    }

private:
    static double loudness(double t) {
        if (t < 1.2 || t > 9.6) return 0.002;
        const double syllables = 0.25 + 0.75 * std::abs(std::sin(2.0 * 3.14159265358979 * 1.3 * t));
        const double phrases = 0.55 + 0.45 * std::sin(2.0 * 3.14159265358979 * 0.23 * t + 1.0);
        return 0.42 * syllables * phrases;
    }

    int rate_ = 24000;
    mutable double heard_ = 0.0;
};

bool save(QWidget & widget, const QDir & folder, const QString & name) {
    // The size a window would open with, laid out as if it were on the screen.
    widget.ensurePolished();
    if (widget.layout()) widget.layout()->activate();
    const QString file = folder.filePath(name + QStringLiteral(".png"));
    const bool saved = widget.grab().save(file);
    std::printf("%s %s\n", saved ? "wrote" : "could not write", qUtf8Printable(QDir::toNativeSeparators(file)));
    return saved;
}

}  // namespace

int run_pictures(const QStringList & arguments) {
    const qsizetype at = arguments.indexOf(QStringLiteral("--pictures"));
    if (at < 0 || at + 1 >= arguments.size()) {
        std::printf("usage: utts_desktop_tests --pictures <folder>\n");
        return 2;
    }
    const QDir folder(arguments.at(at + 1));
    if (!folder.mkpath(QStringLiteral("."))) {
        std::printf("cannot make %s\n", qUtf8Printable(folder.path()));
        return 1;
    }
    const QString directory = temp_dir();
    {
        Settings settings(QDir(directory).filePath(QStringLiteral("settings.ini")));
#ifdef Q_OS_WIN
        settings.setShortcut(Shortcut::ReadSelection, QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_F20));
        settings.setShortcut(Shortcut::PauseResume, QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_F19));
        settings.setShortcut(Shortcut::Stop, QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_F18));
#else
        settings.setShortcut(Shortcut::ReadSelection, QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_F9));
        settings.setShortcut(Shortcut::PauseResume, QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_F10));
        settings.setShortcut(Shortcut::Stop, QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_F11));
#endif
        settings.setShowPlayer(false);
        settings.setFirstRunDone();
    }
    bool all = true;
    for (const QString & theme : {QStringLiteral("light"), QStringLiteral("dark")}) {
        {
            Settings settings(QDir(directory).filePath(QStringLiteral("settings.ini")));
            settings.setTheme(theme);
        }
        App app(directory, QStringLiteral("pictures-") + theme);
        // What the service has to show, when there is one.
        app.voices().refresh();
        app.models().refresh();
        app.recordings().refresh();
        wait_until([&] { return app.voices().loaded() && app.models().loaded() && app.recordings().loaded(); }, 20000);
        wait(300);
        const QString suffix = QLatin1Char('-') + theme;

        all = save(app.window(), folder, QStringLiteral("main-empty") + suffix) && all;
        app.window().setText(QStringLiteral("The quick brown fox jumps over the lazy dog.\n\n"
                                            "Select text in any program and press the shortcut to hear it read aloud."));
        all = save(app.window(), folder, QStringLiteral("main-text") + suffix) && all;

        VoicesDialog * const voices = app.voicesDialog();
        if (auto * const list = voices->findChild<QListWidget *>(QStringLiteral("voices_list")); list && list->count() > 0) {
            list->setCurrentRow(0);
        }
        all = save(*voices, folder, QStringLiteral("voices") + suffix) && all;

        AddVoiceDialog record(AddVoiceDialog::Source::Microphone, {}, nullptr);
        all = save(record, folder, QStringLiteral("record-before") + suffix) && all;
        record.setMicrophone(std::make_unique<ToneMicrophone>());
        record.toggleRecording();
        // The window draws what the microphone hears, a little at a time.
        if (auto * const wave = record.findChild<WaveformView *>(QStringLiteral("voice_wave"))) {
            wait_until([&] { return wave->levelCount() >= 28; }, 5000);
        }
        all = save(record, folder, QStringLiteral("record-during") + suffix) && all;
        record.toggleRecording();
        if (auto * const name = record.findChild<QLineEdit *>(QStringLiteral("voice_name"))) name->setText(QStringLiteral("Grandma Ana"));
        if (auto * const consent = record.findChild<QCheckBox *>(QStringLiteral("voice_consent"))) consent->setChecked(true);
        all = save(record, folder, QStringLiteral("record-after") + suffix) && all;

        AddVoiceDialog file(AddVoiceDialog::Source::File, {}, nullptr);
        all = save(file, folder, QStringLiteral("add-file") + suffix) && all;

        ModelsDialog * const models = app.modelsDialog();
        all = save(*models, folder, QStringLiteral("models") + suffix) && all;
        models->showRecordedVoiceModels();
        wait(100);
        all = save(*models, folder, QStringLiteral("models-recorded-voice") + suffix) && all;

        QMessageBox notice(QMessageBox::NoIcon, QStringLiteral("Artificial voices and the law"), artificialSpeechNotice(),
                           QMessageBox::Close);
        notice.setTextFormat(Qt::RichText);
        notice.setIconPixmap(picturePixmap(Picture::Artificial, 64));
        all = save(notice, folder, QStringLiteral("notice") + suffix) && all;

        if (app.history()) {
            app.history()->add(QStringLiteral("The quick brown fox jumps over the lazy dog."), QString(), QStringLiteral("window"));
            HistoryDialog history(*app.history(), app.voices());
            history.reload();
            all = save(history, folder, QStringLiteral("history") + suffix) && all;
        }
        delete voices;
        delete models;
    }
    return all ? 0 : 1;
}

}  // namespace desktoptest
