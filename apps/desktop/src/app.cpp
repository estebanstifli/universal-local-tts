#include "app.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPalette>
#include <QProcess>
#include <QStandardPaths>
#include <QStyle>
#include <QStyleHints>
#include <QTimer>

#include <cmath>
#include <thread>

#include "platform/system.h"
#include "text_file.h"
#include "ui/history_dialog.h"
#include "ui/icons.h"
#include "ui/models_dialog.h"
#include "ui/settings_dialog.h"
#include "ui/voice_picker.h"
#include "ui/voices_dialog.h"

namespace utts::reader {

namespace {

// One sentence per language to try a voice with. These are spoken, not shown.
QString sample_sentence(const QString & language) {
    static const struct {
        const char * prefix;
        const char * text;
    } kSamples[] = {
        {"es", "Hola, esta es la voz que has elegido para leer tus textos."},
        {"fr", "Bonjour, voici la voix que vous avez choisie pour lire vos textes."},
        {"it", "Ciao, questa \u00e8 la voce che hai scelto per leggere i tuoi testi."},
        {"pt", "Ol\u00e1, esta \u00e9 a voz que voc\u00ea escolheu para ler os seus textos."},
        {"de", "Hallo, das ist die Stimme, die du zum Vorlesen deiner Texte gew\u00e4hlt hast."},
        {"hi", "\u0928\u092e\u0938\u094d\u0924\u0947, \u092f\u0939 \u0935\u0939 \u0906\u0935\u093e\u091c\u093c \u0939\u0948 \u091c\u093f\u0938\u0947 \u0906\u092a\u0928\u0947 \u091a\u0941\u0928\u093e \u0939\u0948\u0964"},
        {"ja", "\u3053\u3093\u306b\u3061\u306f\u3001\u3053\u308c\u304c\u3042\u306a\u305f\u306e\u9078\u3093\u3060\u58f0\u3067\u3059\u3002"},
        {"zh", "\u4f60\u597d\uff0c\u8fd9\u662f\u4f60\u9009\u62e9\u7528\u6765\u6717\u8bfb\u6587\u672c\u7684\u58f0\u97f3\u3002"},
    };
    for (const auto & sample : kSamples) {
        if (language.startsWith(QLatin1String(sample.prefix), Qt::CaseInsensitive)) return QString::fromUtf8(sample.text);
    }
    return QStringLiteral("Hello, this is the voice you have chosen to read your texts.");
}

}  // namespace

App::App(const QString & data_dir, const QString & instance, QObject * parent)
    : QObject(parent),
      data_dir_(data_dir),
      settings_(QDir(data_dir).filePath(QStringLiteral("settings.ini"))),
      events_(instance) {
    qRegisterMetaType<utts::reader::Selection>();
    try {
        history_ = std::make_unique<History>(QDir(data_dir).filePath(QStringLiteral("history.sqlite")));
    } catch (const std::exception & e) {
        // The reader works without a history; the settings window says that nothing is stored.
        qWarning("history unavailable: %s", e.what());
    }

    createActions();
    window_ = std::make_unique<MainWindow>(actions_, settings_, voices_);
    player_ = std::make_unique<PlayerWindow>();
    createTray();

    connect(&events_, &NativeEvents::hotkey, this, [this](int id) {
        switch (static_cast<Shortcut>(id)) {
        case Shortcut::ReadSelection: readSelection(); break;
        case Shortcut::PauseResume: reader_.togglePause(); break;
        case Shortcut::Stop: reader_.stop(); break;
        }
    });
    // Queued: the copy that sent the command is waiting for its message to return.
    connect(&events_, &NativeEvents::received, this, &App::handleArguments, Qt::QueuedConnection);

    connect(&reader_, &Reader::stateChanged, this, &App::onStateChanged);
    connect(&reader_, &Reader::sentenceChanged, this, [this](qsizetype offset, qsizetype length) {
        player_->setSentence(reader_.currentSentence());
        player_->setProgress(reader_.progress());
        if (highlight_in_window_) window_->highlight(highlight_base_ + offset, length);
    });
    connect(&reader_, &Reader::finished, this, [this](bool completed) {
        if (completed) player_->setProgress(1.0);
        player_->dismissSoon();
    });
    connect(&reader_, &Reader::failed, this, [this](const QString & message, bool no_model) {
        QString text = tr("Reading failed: %1").arg(message);
        if (no_model) {
            // The service's words ("model 'x' is not installed") do not say what to do about it;
            // the window does, in the note that the answer to this question brings up.
            text = window_->isVisible() ? tr("No voice model is installed: see the note above the text.")
                                        : tr("No voice model is installed. Open Universal TTS Reader to download one.");
            voices_.refresh();
        }
        window_->showStatus(text, 15000);
        if (window_->isVisible()) {
            player_->dismissSoon(0);
        } else {
            notice(text);
        }
        tray_.showMessage(tr("Universal TTS Reader"), text, QSystemTrayIcon::Warning);
    });

    connect(player_.get(), &PlayerWindow::pauseToggled, &reader_, &Reader::togglePause);
    connect(player_.get(), &PlayerWindow::stopRequested, &reader_, &Reader::stop);
    connect(player_.get(), &PlayerWindow::previousRequested, &reader_, &Reader::previousSentence);
    connect(player_.get(), &PlayerWindow::nextRequested, &reader_, &Reader::nextSentence);
    connect(player_.get(), &PlayerWindow::speedStepRequested, this, [this](int direction) {
        setSpeed(std::round((settings_.speed() + direction * Settings::kSpeedStep) * 10) / 10);
    });
    connect(player_.get(), &PlayerWindow::voiceRequested, this, &App::chooseVoice);
    connect(player_.get(), &PlayerWindow::moved, &settings_, &Settings::setPlayerPosition);

    connect(window_.get(), &MainWindow::voiceChosen, this, &App::setVoice);
    connect(window_.get(), &MainWindow::voiceListenRequested, this, [this](const QString & voice) { testVoice(voice, settings_.speed()); });
    connect(window_.get(), &MainWindow::speedChosen, this, &App::setSpeed);
    connect(window_.get(), &MainWindow::modelDownloadRequested, this, [this] { showModels(true); });
    connect(window_.get(), &MainWindow::modelCheckRequested, this, [this] {
        model_check_asked_ = true;
        window_->showStatus(tr("Looking for an installed model..."));
        voices_.refresh();
    });

    connect(&voices_, &VoiceCatalog::changed, this, [this] {
        player_->setVoiceName(voices_.displayName(reader_.request().voice));
        onVoicesChanged();
    });
    connect(&voices_, &VoiceCatalog::failed, this, [this](const QString & message) {
        model_check_asked_ = false;
        window_->showStatus(tr("The speech service could not be reached: %1").arg(message), 15000);
    });

    connect(&models_, &ModelStore::changed, this, &App::onModelsChanged);
    // What was installed or deleted changes the voices there are to choose from.
    connect(&models_, &ModelStore::installedChanged, &voices_, &VoiceCatalog::refresh);
    // So does another default model: the default voice is the one of that model.
    connect(&models_, &ModelStore::defaultModelChanged, &voices_, &VoiceCatalog::refresh);
    connect(&models_, &ModelStore::settingsRefused, this, [this](const QString & message) {
        window_->showStatus(tr("The speech service did not change its settings: %1").arg(message), 15000);
    });
    connect(&models_, &ModelStore::downloadEnded, this,
            [this](const QString &, const QString & name, bool installed, const QString & error) {
                const QString text = installed ? tr("%1 is installed.").arg(name)
                                               : tr("The download of %1 failed: %2").arg(name, error);
                window_->showStatus(text, 15000);
                // Someone who went on working elsewhere hears about it too.
                if (!window_->isVisible() && !(models_dialog_ && models_dialog_->isVisible())) {
                    tray_.showMessage(tr("Universal TTS Reader"), text, installed ? QSystemTrayIcon::Information : QSystemTrayIcon::Warning);
                }
            });

    // A recording that was added or deleted is a voice more or less in every model that clones.
    connect(&recordings_, &Recordings::changed, &voices_, &VoiceCatalog::refresh);
    // And a model that was installed or deleted may be one that speaks with recordings.
    connect(&models_, &ModelStore::installedChanged, this, [this] {
        if (voices_dialog_) recordings_.refresh();
    });

    connect(&exporter_, &Exporter::progress, this, [this](double fraction) {
        if (export_progress_) export_progress_->setValue(static_cast<int>(fraction * 1000));
    });
    connect(&exporter_, &Exporter::finished, this, [this](bool ok, const QString & message) {
        if (export_progress_) {
            export_progress_->reset();
            export_progress_->deleteLater();
        }
        if (ok) {
            window_->showStatus(tr("The audio file was saved."));
            tray_.showMessage(tr("Universal TTS Reader"), tr("The audio file was saved."));
        } else {
            QMessageBox::warning(window_->isVisible() ? window_.get() : nullptr, tr("Save as audio"), message);
        }
    });

    qApp->installEventFilter(this);
    applySettings();
    onStateChanged(reader_.state());
}

App::~App() {
    // The windows that are still open look at what this object owns.
    delete settings_dialog_.data();
    delete history_dialog_.data();
    delete models_dialog_.data();
    delete voices_dialog_.data();
}

void App::createActions() {
    const auto make = [this](const QString & text, auto && slot) {
        auto * const action = new QAction(text, this);
        connect(action, &QAction::triggered, this, slot);
        return action;
    };
    // From a menu the user's application is no longer in front, so the selection is looked for
    // a moment later, when the menu has closed and that application is active again.
    actions_.read_selection = make(tr("Read &selected text"), [this] { QTimer::singleShot(400, this, &App::readSelection); });
    actions_.read_clipboard = make(tr("Read the &clipboard"), [this] { readClipboard(); });
    actions_.open_file = make(tr("&Open a text file..."), [this] { openFile(); });
    actions_.open_file->setShortcut(QKeySequence::Open);
    actions_.read_text = make(tr("&Read this text"), [this] { readWindowText(); });
    actions_.read_text->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return));
    actions_.pause = make(tr("&Pause"), [this] { reader_.togglePause(); });
    actions_.stop = make(tr("S&top"), [this] { reader_.stop(); });
    actions_.previous = make(tr("Pre&vious sentence"), [this] { reader_.previousSentence(); });
    actions_.next = make(tr("&Next sentence"), [this] { reader_.nextSentence(); });
    actions_.export_audio = make(tr("Save as &audio..."), [this] { exportAudio(window_->textToRead()); });
    actions_.export_audio->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_E));
    actions_.show_window = make(tr("&Open Universal TTS Reader"), [this] { showWindow(); });
    actions_.history = make(tr("&History..."), [this] { showHistory(); });
    actions_.models = make(tr("&Models..."), [this] { showModels(); });
#ifdef Q_OS_MACOS
    // On a Mac, Command+H hides the application and Command+M minimizes the window.
    actions_.history->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Y));
    actions_.models->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_M));
#else
    actions_.history->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_H));
    actions_.models->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_M));
#endif
    actions_.voices = make(tr("Recorded &voices..."), [this] { showVoices(); });
    actions_.settings = make(tr("&Settings..."), [this] { showSettings(); });
    actions_.notice = make(tr("Artificial &voices and the law..."), [this] { showNotice(); });
    actions_.about = make(tr("&About Universal TTS Reader"), [this] { showAbout(); });
    actions_.about_qt = make(tr("About &Qt"), [] { QApplication::aboutQt(); });
    actions_.quit = make(tr("&Quit"), [] { QApplication::quit(); });
    actions_.quit->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Q));

    // The pictures of the menus and of the toolbar, and under each picture of the toolbar a word
    // or two: the texts of the menus are too long there.
    const auto dress = [](QAction * action, Picture picture, const QString & word, const QString & tip) {
        action->setIcon(pictureIcon(picture));
        action->setIconText(word);
        action->setToolTip(tip);
    };
    dress(actions_.open_file, Picture::Open, tr("Open"), tr("Open a text file and read it"));
    dress(actions_.read_clipboard, Picture::Clipboard, tr("Clipboard"), tr("Read the text that was copied last"));
    dress(actions_.read_selection, Picture::Selection, tr("Selection"), tr("Read the text selected in another program"));
    dress(actions_.export_audio, Picture::SaveAudio, tr("Save audio"), tr("Save this text as an MP3 or WAV file"));
    dress(actions_.voices, Picture::Voices, tr("Voices"), tr("Record your voice, or add a recording, for the models that copy a voice"));
    dress(actions_.models, Picture::Models, tr("Models"), tr("Download and delete the models that make the speech"));
    dress(actions_.history, Picture::History, tr("History"), tr("The texts that were read"));
    dress(actions_.settings, Picture::Settings, tr("Settings"), tr("Shortcuts, appearance, voice and the speech service"));
    actions_.read_text->setIcon(pictureIcon(Picture::Play));
    actions_.pause->setIcon(pictureIcon(Picture::Pause));
    actions_.stop->setIcon(pictureIcon(Picture::Stop));
    actions_.notice->setIcon(pictureIcon(Picture::Artificial));
    actions_.show_window->setIcon(appIcon());
}

void App::createTray() {
    tray_menu_.addAction(actions_.show_window);
    tray_menu_.addSeparator();
    tray_menu_.addAction(actions_.read_selection);
    tray_menu_.addAction(actions_.read_clipboard);
    tray_menu_.addAction(actions_.open_file);
    tray_menu_.addSeparator();
    tray_menu_.addAction(actions_.pause);
    tray_menu_.addAction(actions_.stop);
    tray_menu_.addAction(actions_.previous);
    tray_menu_.addAction(actions_.next);
    tray_menu_.addSeparator();
    tray_menu_.addAction(actions_.history);
    tray_menu_.addAction(actions_.models);
    tray_menu_.addAction(actions_.voices);
    tray_menu_.addAction(actions_.settings);
    tray_menu_.addAction(actions_.about);
    tray_menu_.addSeparator();
    tray_menu_.addAction(actions_.quit);
    tray_.setIcon(appIcon());
    tray_.setContextMenu(&tray_menu_);
    connect(&tray_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) showWindow();
    });
}

void App::start(const QStringList & arguments) {
    tray_.show();
#ifdef Q_OS_MACOS
    // A click on the icon in the Dock brings the window back, as it does in every Mac program
    // whose window was closed.
    whenReopened([this] { showWindow(); });
    // The voices in the system's own lists: the agent that connects them to the service is
    // there unless the user turned them off, and follows the application when it is moved.
    if (systemVoicesAvailable()) {
        if (settings_.systemVoices() && !systemVoicesEnabled()) {
            QString problem;
            if (!setSystemVoices(true, &problem)) qWarning("%s", qUtf8Printable(problem));
        }
        // macOS learns of the extension of an application when the application is opened,
        // which on its first start is a moment after this: it is told of the voices then.
        if (systemVoicesEnabled()) QTimer::singleShot(5000, this, [] { systemVoicesChanged(); });
        connect(&models_, &ModelStore::installedChanged, this, [] {
            if (systemVoicesEnabled()) systemVoicesChanged();
        });
    }
#endif
    voices_.refresh();
    const bool minimized = arguments.contains(QStringLiteral("--minimized"));
    if (!minimized || !QSystemTrayIcon::isSystemTrayAvailable()) showWindow();
    if (settings_.firstRun()) {
        settings_.setFirstRunDone();
        const QKeySequence shortcut = events_.assigned(static_cast<int>(Shortcut::ReadSelection));
        tray_.showMessage(tr("Universal TTS Reader is running"),
                          shortcut.isEmpty()
                              ? tr("Open it from this icon to read a text aloud.")
                              : tr("Select text in any application and press %1 to hear it.")
                                    .arg(shortcut.toString(QKeySequence::NativeText)));
    }
    handleArguments(arguments);
}

void App::handleArguments(const QStringList & arguments) {
    for (qsizetype i = 0; i < arguments.size(); ++i) {
        const QString & argument = arguments.at(i);
        if (argument == QLatin1String("--show")) {
            showWindow();
        } else if (argument == QLatin1String("--read-selection")) {
            readSelection();
        } else if (argument == QLatin1String("--read-clipboard")) {
            readClipboard();
        } else if (argument == QLatin1String("--read-file") && i + 1 < arguments.size()) {
            readFile(arguments.at(++i));
        } else if (argument == QLatin1String("--pause")) {
            reader_.togglePause();
        } else if (argument == QLatin1String("--stop")) {
            reader_.stop();
        } else if (argument == QLatin1String("--quit")) {
            QApplication::quit();
        } else if (argument == QLatin1String("--quit-from") && i + 1 < arguments.size()) {
            // An installer that replaces or removes one copy of the program does not end another.
            if (isThisCopy(arguments.at(++i))) QApplication::quit();
#ifdef Q_OS_MACOS
        } else if (argument == QLatin1String("--system-voices") && i + 1 < arguments.size()) {
            // The check box of the settings, for a command line: what to run before the
            // application is thrown away, so that nothing of it stays in the session.
            const bool on = arguments.at(++i) == QLatin1String("on");
            QString problem;
            if (!systemVoicesAvailable()) {
                qWarning("This copy of the application has no voices for the system.");
            } else if (setSystemVoices(on, &problem)) {
                settings_.setSystemVoices(on);
            } else {
                qWarning("%s", qUtf8Printable(problem));
            }
#endif
        }
    }
}

bool App::isThisCopy(const QString & folder) {
    const auto real = [](const QString & path) {
        const QString canonical = QFileInfo(path).canonicalFilePath();
        return QDir::cleanPath(canonical.isEmpty() ? path : canonical);
    };
#ifdef Q_OS_WIN
    const Qt::CaseSensitivity sensitivity = Qt::CaseInsensitive;
#else
    const Qt::CaseSensitivity sensitivity = Qt::CaseSensitive;
#endif
    return !folder.isEmpty() && real(folder).compare(real(QCoreApplication::applicationDirPath()), sensitivity) == 0;
}

// ---- Reading ----------------------------------------------------------------------------------

void App::read(const QString & text, const QString & source) {
    if (text.trimmed().isEmpty()) {
        notice(tr("There is no text to read."));
        return;
    }
    highlight_in_window_ = source == QLatin1String("window") || source == QLatin1String("file");
    if (!highlight_in_window_) {
        highlight_base_ = 0;
        window_->clearHighlight();
    }
    const bool trial = source == QLatin1String("test");
    if (history_ && settings_.historyEnabled() && !trial && source != QLatin1String("history")) {
        try {
            history_->add(text, settings_.voice(), source);
            history_->prune(settings_.historyDays());
            if (history_dialog_) history_dialog_->reload();
        } catch (const std::exception & e) {
            qWarning("history: %s", e.what());
        }
    }
    ReadRequest request;
    request.text = text;
    request.voice = settings_.voice();
    request.speed = settings_.speed();
    request.source = source;
    player_->setSentence(QString());
    player_->setProgress(0);
    player_->setSpeed(request.speed);
    player_->setVoiceName(voices_.displayName(request.voice));
    reader_.read(request);
    // Text typed in our own window is followed there; anywhere else the floating player shows it.
    if (settings_.showPlayer() && !(highlight_in_window_ && window_->isActiveWindow())) {
        player_->present(settings_.playerPosition());
    }
}

void App::readSelection() {
    if (capturing_) return;
    capturing_ = true;
    // The service starts and loads the model while the selection is being fetched.
    const VoiceInfo * const voice = voices_.find(settings_.voice());
    reader_.warmUp(voice ? voice->model : QString());
    CaptureOptions options;
    options.copy_fallback = settings_.copyFallback();
    const QPointer<App> self(this);
    std::thread([self, options] {
        const Selection selection = captureSelection(options);
        QMetaObject::invokeMethod(
            qApp,
            [self, selection] {
                if (self) self->onCaptured(selection);
            },
            Qt::QueuedConnection);
    }).detach();
}

void App::onCaptured(const Selection & selection) {
    capturing_ = false;
    emit selectionCaptured(selection);
    if (selection.text.trimmed().isEmpty()) {
        notice(tr("No text is selected."));
        return;
    }
    read(selection.text, QStringLiteral("selection"));
}

void App::readClipboard() {
    const QString text = QGuiApplication::clipboard()->text();
    if (text.trimmed().isEmpty()) {
        notice(tr("The clipboard holds no text."));
        return;
    }
    read(text, QStringLiteral("clipboard"));
}

void App::openFile() {
    const QString path = QFileDialog::getOpenFileName(
        window_->isVisible() ? window_.get() : nullptr, tr("Open a text file"),
        QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation),
        tr("Text files (*.txt *.md *.markdown *.log *.srt);;All files (*)"));
    if (!path.isEmpty()) readFile(path);
}

void App::readFile(const QString & path) {
    QString error;
    const std::optional<QString> text = loadTextFile(path, &error);
    if (!text) {
        notice(error);
        return;
    }
    window_->setText(*text);
    showWindow();
    highlight_base_ = 0;
    read(*text, QStringLiteral("file"));
}

void App::readWindowText() {
    qsizetype start = 0;
    const QString text = window_->textToRead(&start);
    highlight_base_ = start;
    read(text, QStringLiteral("window"));
}

void App::testVoice(const QString & voice, double speed) {
    const VoiceInfo * const info = voices_.find(voice);
    ReadRequest request;
    request.text = sample_sentence(info ? info->language : QString());
    request.voice = voice;
    request.speed = speed;
    request.source = QStringLiteral("test");
    highlight_in_window_ = false;
    window_->clearHighlight();
    reader_.read(request);
}

void App::notice(const QString & text) {
    window_->showStatus(text);
    if (!window_->isActiveWindow()) player_->showNotice(text, settings_.playerPosition());
}

// ---- State ------------------------------------------------------------------------------------

// The service has answered. Without a model the window carries a note that says what to do;
// someone who started the reader in the notification area is told that the note is there.
void App::onModelsChanged() {
    // The note about the missing model says how its download is going.
    QString progress;
    for (const ModelEntry & model : models_.models()) {
        if (!model.downloading()) continue;
        progress = tr("%1: %2").arg(model.name, ModelsDialog::stateText(model));
        if (model.is_default) break;
    }
    window_->setModelDownload(progress);
}

void App::onVoicesChanged() {
    const bool missing = voices_.modelMissing();
    // A download may be running already, started from the command line for example.
    if (missing) models_.refresh();
    if (missing && !model_missing_told_ && !window_->isVisible()) {
        tray_.showMessage(tr("No voice model is installed"),
                          tr("Open Universal TTS Reader from this icon to download one."), QSystemTrayIcon::Warning);
    }
    model_missing_told_ = missing;
    if (model_check_asked_) {
        model_check_asked_ = false;
        window_->showStatus(missing ? tr("No model was found in %1").arg(voices_.missingModel().folder)
                                    : tr("A model is installed: the voices are ready."),
                            10000);
    }
}

void App::onStateChanged(Reader::State state) {
    player_->setState(state);
    window_->setState(state);
    updateActions();
    updateShortcuts();
    QString tip = tr("Universal TTS Reader");
    if (state == Reader::State::Speaking || state == Reader::State::Starting) tip += tr(" - reading");
    if (state == Reader::State::Paused) tip += tr(" - paused");
    tray_.setToolTip(tip);
}

void App::updateActions() {
    const bool active = reader_.active();
    actions_.pause->setEnabled(active);
    actions_.pause->setText(reader_.state() == Reader::State::Paused ? tr("&Resume") : tr("&Pause"));
    actions_.stop->setEnabled(active);
    actions_.previous->setEnabled(active);
    actions_.next->setEnabled(active);
}

// The shortcut that starts a reading is always held. The ones that pause and stop are taken
// from other applications only while there is something to pause or stop.
void App::updateShortcuts() {
    for (const Shortcut shortcut : kShortcuts) {
        const int id = static_cast<int>(shortcut);
        const bool wanted = shortcut == Shortcut::ReadSelection || reader_.active();
        const QKeySequence sequence = wanted ? settings_.shortcut(shortcut) : QKeySequence();
        if (events_.assigned(id) == sequence && !(wanted && !sequence.isEmpty() && events_.assigned(id).isEmpty())) continue;
        QString problem;
        if (!events_.assign(id, sequence, &problem)) {
            shortcut_problems_.insert(id, problem);
        } else if (wanted) {
            shortcut_problems_.remove(id);
        }
    }
    const QKeySequence read = events_.assigned(static_cast<int>(Shortcut::ReadSelection));
    actions_.read_selection->setText(read.isEmpty() ? tr("Read &selected text")
                                                    : tr("Read &selected text\t%1").arg(read.toString(QKeySequence::NativeText)));
    window_->setReadShortcut(read);
}

void App::applyTheme() {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    const QString theme = settings_.theme();
    QGuiApplication::styleHints()->setColorScheme(theme == QLatin1String("dark")    ? Qt::ColorScheme::Dark
                                                  : theme == QLatin1String("light") ? Qt::ColorScheme::Light
                                                                                    : Qt::ColorScheme::Unknown);
#else
    // Before Qt 6.8 an application cannot ask for a color scheme (the Qt of Ubuntu 24.04 and of
    // Debian 12 is 6.4): the colors of the dark appearance are set here, on the Fusion style.
    const QString theme = settings_.theme();
    if (theme == QLatin1String("dark")) {
        QPalette dark;
        const QColor window(53, 53, 53), base(35, 35, 35), text(240, 240, 240), dim(127, 127, 127), accent(42, 130, 218);
        dark.setColor(QPalette::Window, window);
        dark.setColor(QPalette::WindowText, text);
        dark.setColor(QPalette::Base, base);
        dark.setColor(QPalette::AlternateBase, window);
        dark.setColor(QPalette::ToolTipBase, window);
        dark.setColor(QPalette::ToolTipText, text);
        dark.setColor(QPalette::Text, text);
        dark.setColor(QPalette::PlaceholderText, dim);
        dark.setColor(QPalette::Button, window);
        dark.setColor(QPalette::ButtonText, text);
        dark.setColor(QPalette::BrightText, Qt::red);
        dark.setColor(QPalette::Link, accent.lighter(130));
        dark.setColor(QPalette::Highlight, accent);
        dark.setColor(QPalette::HighlightedText, Qt::white);
        for (const QPalette::ColorRole role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText}) {
            dark.setColor(QPalette::Disabled, role, dim);
        }
        QApplication::setPalette(dark);
    } else if (theme == QLatin1String("light")) {
        QApplication::setPalette(QApplication::style()->standardPalette());
    } else {
        QApplication::setPalette(QPalette());  // back to what the desktop says
    }
#endif
    fixBoxPalettes();
}

// In its dark palette, Qt's Windows theme gives check boxes and radio buttons a background in
// the accent color, meant for the native style. The Fusion style paints that as a filled box
// whether it is checked or not. They get the colors of every other widget instead.
void App::fixBoxPalettes() {
    const QPalette general = QApplication::palette();
    for (const char * const widget_class : {"QCheckBox", "QRadioButton"}) {
        if (QApplication::palette(widget_class) != general) QApplication::setPalette(general, widget_class);
    }
}

// The theme sets those palettes again whenever the colors of the system change.
bool App::eventFilter(QObject * watched, QEvent * event) {
    if (watched == qApp && (event->type() == QEvent::ApplicationPaletteChange || event->type() == QEvent::ThemeChange)) {
        QTimer::singleShot(0, this, &App::fixBoxPalettes);
    }
    return QObject::eventFilter(watched, event);
}

void App::applySettings() {
    applyTheme();
    // Shortcuts the system refused before are tried again: the user may have changed them.
    for (const Shortcut shortcut : kShortcuts) events_.release(static_cast<int>(shortcut));
    shortcut_problems_.clear();
    updateShortcuts();
    if (settings_dialog_) {
        for (const Shortcut shortcut : kShortcuts) {
            // A shortcut that is only held while reading is checked now, so that a conflict is
            // not first discovered in the middle of a text.
            QString problem = shortcutProblem(shortcut);
            const int id = static_cast<int>(shortcut);
            const QKeySequence sequence = settings_.shortcut(shortcut);
            if (problem.isEmpty() && !sequence.isEmpty() && events_.assigned(id).isEmpty()) {
                if (events_.assign(id, sequence, &problem)) events_.release(id);
            }
            settings_dialog_->setShortcutProblem(shortcut, problem);
        }
    }
    if (history_) {
        try {
            history_->prune(settings_.historyDays());
        } catch (const std::exception & e) {
            qWarning("history: %s", e.what());
        }
    }
    window_->syncControls();
    player_->setSpeed(settings_.speed());
    if (reader_.active()) {
        reader_.setVoice(settings_.voice());
        reader_.setSpeed(settings_.speed());
        player_->setVoiceName(voices_.displayName(settings_.voice()));
    }
    if (!settings_.showPlayer()) player_->hide();
}

void App::setVoice(const QString & voice) {
    settings_.setVoice(voice);
    window_->syncControls();
    player_->setVoiceName(voices_.displayName(voice));
    reader_.setVoice(voice);
}

void App::setSpeed(double speed) {
    settings_.setSpeed(speed);
    const double applied = settings_.speed();
    window_->syncControls();
    player_->setSpeed(applied);
    reader_.setSpeed(applied);
}

// ---- Windows ----------------------------------------------------------------------------------

void App::showWindow() {
    // A model may have been installed since the service was last asked.
    if (voices_.modelMissing()) voices_.refresh();
    window_->show();
    window_->setWindowState(window_->windowState() & ~Qt::WindowMinimized);
    window_->raise();
    window_->activateWindow();
}

void App::chooseVoice() {
    VoicePicker picker(voices_, settings_.voice());
    picker.setWindowFlag(Qt::WindowStaysOnTopHint);
    if (picker.exec() == QDialog::Accepted) setVoice(picker.chosen());
}

void App::showSettings() {
    if (!settings_dialog_) {
        settings_dialog_ = new SettingsDialog(settings_, voices_, models_, window_->isVisible() ? window_.get() : nullptr);
        settings_dialog_->setAttribute(Qt::WA_DeleteOnClose);
        settings_dialog_->setWindowIcon(appIcon());
        connect(settings_dialog_, &SettingsDialog::applied, this, &App::applySettings);
        connect(settings_dialog_, &SettingsDialog::testVoiceRequested, this, &App::testVoice);
        connect(settings_dialog_, &SettingsDialog::clearHistoryRequested, this, [this] {
            if (!history_) return;
            try {
                history_->clear();
            } catch (const std::exception & e) {
                QMessageBox::warning(settings_dialog_, tr("History"), QString::fromUtf8(e.what()));
            }
            if (settings_dialog_) settings_dialog_->setHistoryCount(history_->count());
            if (history_dialog_) history_dialog_->reload();
        });
        // A copy that an installer put here is removed by its uninstaller, which closes the
        // reader itself and asks before it deletes anything.
        if (!uninstallerPath().isEmpty()) {
            settings_dialog_->offerUninstall();
            connect(settings_dialog_, &SettingsDialog::uninstallRequested, this, [this] {
                const QString program = uninstallerPath();
                if (program.isEmpty() || !QProcess::startDetached(program, {})) {
                    QMessageBox::warning(settings_dialog_, tr("Uninstall"),
                                         tr("The uninstaller could not be started. The program can be removed from the "
                                            "list of installed applications of Windows."));
                }
            });
        }
        for (const Shortcut shortcut : kShortcuts) settings_dialog_->setShortcutProblem(shortcut, shortcutProblem(shortcut));
        settings_dialog_->setHistoryCount(history_ ? history_->count() : 0);
    }
    models_.refresh();  // the page with the service's settings shows what they are now
    settings_dialog_->show();
    settings_dialog_->raise();
    settings_dialog_->activateWindow();
}

void App::showHistory() {
    if (!history_) {
        QMessageBox::information(window_->isVisible() ? window_.get() : nullptr, tr("History"),
                                 tr("The history file could not be opened, so nothing is being stored."));
        return;
    }
    if (!history_dialog_) {
        history_dialog_ = new HistoryDialog(*history_, voices_, window_->isVisible() ? window_.get() : nullptr);
        history_dialog_->setAttribute(Qt::WA_DeleteOnClose);
        history_dialog_->setWindowIcon(appIcon());
        connect(history_dialog_, &HistoryDialog::readRequested, this, [this](const QString & text) {
            read(text, QStringLiteral("history"));
        });
        connect(history_dialog_, &HistoryDialog::exportRequested, this, &App::exportAudio);
    }
    history_dialog_->reload();
    history_dialog_->show();
    history_dialog_->raise();
    history_dialog_->activateWindow();
}

ModelsDialog * App::modelsDialog() {
    if (!models_dialog_) {
        models_dialog_ = new ModelsDialog(models_, window_->isVisible() ? window_.get() : nullptr);
        models_dialog_->setAttribute(Qt::WA_DeleteOnClose);
    }
    return models_dialog_;
}

void App::showModels(bool offer_download) {
    ModelsDialog * const dialog = modelsDialog();
    models_.refresh();
    if (offer_download) dialog->offerDownload();
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}

VoicesDialog * App::voicesDialog() {
    if (!voices_dialog_) {
        voices_dialog_ = new VoicesDialog(recordings_, voices_, window_->isVisible() ? window_.get() : nullptr);
        voices_dialog_->setAttribute(Qt::WA_DeleteOnClose);
        connect(voices_dialog_, &VoicesDialog::useRequested, this, &App::useRecordedVoice);
        connect(voices_dialog_, &VoicesDialog::noticeRequested, this, &App::showNotice);
        connect(voices_dialog_, &VoicesDialog::modelsRequested, this, [this] {
            showModels();
            modelsDialog()->showRecordedVoiceModels();
        });
    }
    return voices_dialog_;
}

void App::showVoices() {
    VoicesDialog * const dialog = voicesDialog();
    recordings_.refresh();
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}

// The reader takes the voice a model made of a recording, and says a sentence in it: what the
// person who just recorded their voice wants to hear.
void App::useRecordedVoice(const QString & model, const QString & voice, const QString & language) {
    const QString id = voices_.idOf(model, voice);
    setVoice(id);
    ReadRequest request;
    request.text = sample_sentence(language);
    request.voice = id;
    request.speed = settings_.speed();
    request.source = QStringLiteral("test");
    highlight_in_window_ = false;
    window_->clearHighlight();
    reader_.read(request);
    window_->showStatus(tr("The reader reads with %1 now. A model that copies a voice takes a moment before its first sentence.")
                            .arg(voices_.displayName(id)),
                        15000);
}

void App::showNotice() {
    QWidget * parent = voices_dialog_ && voices_dialog_->isVisible() ? static_cast<QWidget *>(voices_dialog_.data())
                       : window_->isVisible()                         ? window_.get()
                                                                      : nullptr;
    QMessageBox box(QMessageBox::NoIcon, tr("Artificial voices and the law"), artificialSpeechNotice(), QMessageBox::Close, parent);
    box.setTextFormat(Qt::RichText);
    box.setIconPixmap(picturePixmap(Picture::Artificial, 64));
    box.exec();
}

void App::showAbout() {
    QMessageBox::about(
        window_->isVisible() ? window_.get() : nullptr, tr("About Universal TTS Reader"),
        tr("<h3>Universal TTS Reader %1</h3>"
           "<p>Reads selected text, the clipboard and text files aloud.</p>"
           "<p>The speech is made on this computer by the Universal Local TTS service, which is built on "
           "audio.cpp. Nothing you read leaves the computer.</p>"
           "<p>It is artificial speech, generated by text-to-speech models that others made. The audio files saved here "
           "say so in a mark that programs can read; see <i>Artificial voices and the law</i> in the Help menu.</p>"
           "<p>This application uses Qt under the GNU LGPL version 3, and writes MP3 files with the LAME encoder "
           "under the GNU Library General Public License. The licenses of everything it ships with are in the "
           "<i>licenses</i> folder %2.</p>")
            .arg(QStringLiteral(UTTS_VERSION_STRING),
                 // In a macOS application the folder is out of sight: say where.
                 QCoreApplication::applicationDirPath().endsWith(QLatin1String(".app/Contents/MacOS"))
                     ? tr("inside the application (Contents/Resources/licenses)")
                     : tr("next to the program")));
}

void App::exportAudio(const QString & text) {
    QWidget * const parent = window_->isVisible() ? window_.get() : nullptr;
    if (text.trimmed().isEmpty()) {
        notice(tr("There is no text to save as audio."));
        return;
    }
    if (exporter_.running()) {
        QMessageBox::information(parent, tr("Save as audio"), tr("Another text is still being saved."));
        return;
    }
    QString folder = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
    if (folder.isEmpty()) folder = QDir::homePath();
    // MP3 or WAV; the one used last comes first.
    const QString mp3_filter = tr("MP3 audio (*.mp3)");
    const QString wav_filter = tr("WAV audio, uncompressed (*.wav)");
    const bool mp3_first = settings_.exportFormat() == QLatin1String("mp3");
    const QString suggested = QDir(folder).filePath(
        QStringLiteral("reading-%1.%2").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")),
                                            settings_.exportFormat()));
    QString filter = mp3_first ? mp3_filter : wav_filter;
    const QString chosen = QFileDialog::getSaveFileName(
        parent, tr("Save as audio"), suggested, mp3_first ? mp3_filter + QStringLiteral(";;") + wav_filter : wav_filter + QStringLiteral(";;") + mp3_filter,
        &filter);
    if (chosen.isEmpty()) return;
    const QString path = Exporter::pathFor(chosen, filter == mp3_filter);
    settings_.setExportFormat(Exporter::isMp3(path) ? QStringLiteral("mp3") : QStringLiteral("wav"));

    export_progress_ = new QProgressDialog(tr("Saving the audio..."), tr("Cancel"), 0, 1000, parent);
    export_progress_->setWindowTitle(tr("Save as audio"));
    export_progress_->setMinimumDuration(400);
    export_progress_->setAutoClose(false);
    export_progress_->setAutoReset(false);
    connect(export_progress_, &QProgressDialog::canceled, &exporter_, &Exporter::cancel);

    ReadRequest request;
    request.text = text;
    request.voice = settings_.voice();
    request.speed = settings_.speed();
    exporter_.start(request, path);
}

}  // namespace utts::reader
