#include "settings_dialog.h"

#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QTabWidget>
#include <QVBoxLayout>

#include <cmath>
#include <initializer_list>
#include <utility>

#include "../platform/system.h"
#include "../voices.h"
#include "voice_picker.h"

namespace utts::reader {

namespace {

QString shortcut_label(Shortcut shortcut) {
    switch (shortcut) {
    case Shortcut::ReadSelection: return SettingsDialog::tr("Read the &selected text:");
    case Shortcut::PauseResume: return SettingsDialog::tr("&Pause or resume:");
    case Shortcut::Stop: return SettingsDialog::tr("S&top reading:");
    }
    return {};
}

QString shortcut_name(Shortcut shortcut) {
    switch (shortcut) {
    case Shortcut::ReadSelection: return SettingsDialog::tr("Shortcut to read the selected text");
    case Shortcut::PauseResume: return SettingsDialog::tr("Shortcut to pause or resume");
    case Shortcut::Stop: return SettingsDialog::tr("Shortcut to stop reading");
    }
    return {};
}

// What a backend of the engine is called here; its own name for one this program does not know.
QString backend_name(const QString & id) {
    if (id == QLatin1String("cpu")) return SettingsDialog::tr("The processor (CPU)");
    if (id == QLatin1String("cuda")) return SettingsDialog::tr("NVIDIA graphics card (CUDA)");
    if (id == QLatin1String("vulkan")) return SettingsDialog::tr("Graphics card (Vulkan)");
    if (id == QLatin1String("metal")) return SettingsDialog::tr("Apple graphics (Metal)");
    if (id == QLatin1String("hip")) return SettingsDialog::tr("AMD graphics card (HIP)");
    if (id == QLatin1String("best")) return SettingsDialog::tr("The best the engine finds");
    return id;
}

// The same in the middle of a sentence: "... on the processor".
QString backend_in_a_sentence(const QString & id) {
    if (id == QLatin1String("cpu")) return SettingsDialog::tr("the processor");
    if (id == QLatin1String("cuda")) return SettingsDialog::tr("the NVIDIA graphics card");
    if (id == QLatin1String("vulkan")) return SettingsDialog::tr("the graphics card (Vulkan)");
    if (id == QLatin1String("metal")) return SettingsDialog::tr("Apple graphics");
    if (id == QLatin1String("hip")) return SettingsDialog::tr("the AMD graphics card");
    return id;
}

// Puts these items (text, data) into a combo box and selects one of them. A box that holds them
// already is left as it is: news from the service does not close a list somebody has open.
void set_items(QComboBox * combo, const QList<std::pair<QString, QString>> & items, const QString & current) {
    bool same = combo->count() == items.size();
    for (int i = 0; same && i < items.size(); ++i) {
        same = combo->itemText(i) == items.at(i).first && combo->itemData(i).toString() == items.at(i).second;
    }
    const QSignalBlocker blocker(combo);
    if (!same) {
        combo->clear();
        for (const auto & [text, data] : items) combo->addItem(text, data);
    }
    const int index = qMax(0, combo->findData(current));
    if (combo->currentIndex() != index) combo->setCurrentIndex(index);
}

// A page of the window. Each one says how tall it is at a given width, so the window is as tall
// as its tallest page needs at the width it really has, whichever page is showing. Left to
// itself Qt asks that of the page that shows only, a page without a text that wraps does not
// answer, and the window would change its height from one page to the next.
class Page : public QWidget {
public:
    using QWidget::QWidget;
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override {
        const QLayout * const own = layout();
        if (!own) return -1;
        return own->hasHeightForWidth() ? own->totalHeightForWidth(width) : own->totalSizeHint().height();
    }
};

// Lays a page out again, from the inside out, whether it is showing or not. Qt leaves the pages
// that are not showing for when they are shown, and until then the window would go by what such
// a page needed before its texts changed.
void lay_out(QWidget * widget) {
    for (QWidget * const child : widget->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly)) lay_out(child);
    if (QLayout * const layout = widget->layout()) layout->activate();
}

// A list that is as wide as what it holds now. Left to itself a list keeps the width it first
// reported, which is the one of an empty list when it is filled later, and only looks again the
// first time it is shown: the window would grow the first time its page was opened.
QComboBox * list_box(QWidget * parent) {
    auto * const box = new QComboBox(parent);
    box->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    return box;
}

// A line or more of explanation. It takes the width its page has and never asks for more, so a
// long text makes the window taller and not wider.
QLabel * note_label(QWidget * parent) {
    auto * const label = new QLabel(parent);
    label->setWordWrap(true);
    label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    return label;
}

}  // namespace

SettingsDialog::SettingsDialog(Settings & settings, VoiceCatalog & voices, ModelStore & models, QWidget * parent)
    : QDialog(parent), settings_(settings), voices_(voices), models_(models) {
    setWindowTitle(tr("Settings"));

    // ---- Voice
    auto * const voice_box = new QGroupBox(tr("Voice"), this);
    auto * const voice_form = new QFormLayout(voice_box);
    voice_ = new VoiceButton(voices_, voice_box);
    auto * const test = new QPushButton(tr("&Listen"), voice_box);
    test->setToolTip(tr("Read a short sentence with this voice and speed"));
    auto * const voice_row = new QHBoxLayout;
    voice_row->addWidget(voice_, 1);
    voice_row->addWidget(test);
    voice_form->addRow(tr("&Voice:"), voice_row);
    speed_ = new QSlider(Qt::Horizontal, voice_box);
    speed_->setAccessibleName(tr("Reading speed"));
    speed_->setRange(static_cast<int>(Settings::kMinSpeed * 100), static_cast<int>(Settings::kMaxSpeed * 100));
    speed_->setSingleStep(10);
    speed_->setPageStep(25);
    speed_label_ = new QLabel(voice_box);
    speed_label_->setMinimumWidth(speed_label_->fontMetrics().horizontalAdvance(QStringLiteral("0.00x")) + 4);
    auto * const speed_row = new QHBoxLayout;
    speed_row->addWidget(speed_, 1);
    speed_row->addWidget(speed_label_);
    voice_form->addRow(tr("S&peed:"), speed_row);
    qobject_cast<QLabel *>(voice_form->labelForField(voice_row))->setBuddy(voice_);
    qobject_cast<QLabel *>(voice_form->labelForField(speed_row))->setBuddy(speed_);

    // ---- Shortcuts
    auto * const shortcut_box = new QGroupBox(tr("Keyboard shortcuts that work in every application"), this);
    auto * const shortcut_form = new QFormLayout(shortcut_box);
    for (const Shortcut shortcut : kShortcuts) {
        auto * const edit = new QKeySequenceEdit(shortcut_box);
        edit->setAccessibleName(shortcut_name(shortcut));
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        edit->setMaximumSequenceLength(1);
#endif
        edit->setClearButtonEnabled(true);
        auto * const problem = new QLabel(shortcut_box);
        problem->setWordWrap(true);
        problem->setVisible(false);
        QPalette warning = problem->palette();
        warning.setColor(QPalette::WindowText, QColor(0xC4, 0x2B, 0x1C));
        problem->setPalette(warning);
        auto * const column = new QVBoxLayout;
        column->addWidget(edit);
        column->addWidget(problem);
        shortcut_form->addRow(shortcut_label(shortcut), column);
        qobject_cast<QLabel *>(shortcut_form->labelForField(column))->setBuddy(edit);
        shortcuts_.insert(static_cast<int>(shortcut), edit);
        problems_.insert(static_cast<int>(shortcut), problem);
    }
    auto * const shortcut_note = new QLabel(
        tr("The shortcuts to pause and to stop are only taken from other applications while a text is being read."), shortcut_box);
    shortcut_note->setWordWrap(true);
    shortcut_form->addRow(shortcut_note);

    // ---- Reading
    auto * const reading_box = new QGroupBox(tr("Reading"), this);
    auto * const reading_layout = new QVBoxLayout(reading_box);
    copy_fallback_ = new QCheckBox(tr("&Copy the selection when an application does not let it be read directly"), reading_box);
#ifdef Q_OS_MACOS
    copy_fallback_->setToolTip(tr("Sends Command+C to the application and puts the clipboard back afterwards."));
#else
    copy_fallback_->setToolTip(tr("Sends Ctrl+Insert to the application and puts the clipboard back afterwards.\n"
                                  "Never used in terminal windows."));
#endif
    show_player_ = new QCheckBox(tr("Show the &floating player while reading"), reading_box);
    reading_layout->addWidget(copy_fallback_);
#ifdef Q_OS_LINUX
    // Where the system hands over the selected text by itself there is nothing to copy.
    copy_fallback_->hide();
#endif
    reading_layout->addWidget(show_player_);

    // ---- History
    auto * const history_box = new QGroupBox(tr("History"), this);
    auto * const history_layout = new QVBoxLayout(history_box);
    history_ = new QCheckBox(tr("&Keep the texts that were read"), history_box);
    history_->setToolTip(tr("The texts are stored on this computer only."));
    history_days_ = new QSpinBox(history_box);
    history_days_->setAccessibleName(tr("Days to keep the history"));
    history_days_->setRange(0, 3650);
    history_days_->setSpecialValueText(tr("for ever"));
    history_days_->setSuffix(tr(" days"));
    auto * const days_label = new QLabel(tr("&Delete entries older than:"), history_box);
    days_label->setBuddy(history_days_);
    auto * const clear = new QPushButton(tr("Clear &history..."), history_box);
    history_count_ = new QLabel(history_box);
    auto * const days_row = new QHBoxLayout;
    days_row->addWidget(days_label);
    days_row->addWidget(history_days_);
    days_row->addStretch(1);
    auto * const clear_row = new QHBoxLayout;
    clear_row->addWidget(clear);
    clear_row->addWidget(history_count_);
    clear_row->addStretch(1);
    history_layout->addWidget(history_);
    history_layout->addLayout(days_row);
    history_layout->addLayout(clear_row);

    // ---- Application
    auto * const app_box = new QGroupBox(tr("Application"), this);
    auto * const app_form = new QFormLayout(app_box);
    app_form_ = app_form;
#ifdef Q_OS_WIN
    autostart_ = new QCheckBox(tr("Start when I sign in to &Windows"), app_box);
#else
    autostart_ = new QCheckBox(tr("Start &when I sign in"), app_box);
#endif
    app_form->addRow(autostart_);
#ifdef Q_OS_MACOS
    if (systemVoicesAvailable()) {
        system_voices_ = new QCheckBox(tr("Offer the &voices to macOS and its applications"), app_box);
        system_voices_->setToolTip(tr("The voices of the installed models appear among the voices of the system:\n"
                                      "in VoiceOver, in Spoken Content and in the applications that speak with them.\n"
                                      "macOS starts a small program of this application when one of them is used."));
        app_form->addRow(system_voices_);
    }
#endif
    theme_ = list_box(app_box);
    theme_->setAccessibleName(tr("Appearance"));
    theme_->addItem(tr("Same as the system"), QStringLiteral("system"));
    theme_->addItem(tr("Light"), QStringLiteral("light"));
    theme_->addItem(tr("Dark"), QStringLiteral("dark"));
    app_form->addRow(tr("&Appearance:"), theme_);

    auto * const buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply, this);

    // Several short pages and not one long one: a window is given at most two thirds of the
    // height of the screen, and a small screen would squeeze everything into that.
    const auto page_of = [this](std::initializer_list<QWidget *> boxes) {
        auto * const page = new Page(this);
        auto * const page_layout = new QVBoxLayout(page);
        for (QWidget * const box : boxes) page_layout->addWidget(box);
        page_layout->addStretch(1);
        return page;
    };
    pages_ = new QTabWidget(this);
    pages_->setObjectName(QStringLiteral("settings_pages"));
    pages_->addTab(page_of({voice_box, reading_box, app_box}), tr("Reader"));
    shortcut_page_ = page_of({shortcut_box});
    pages_->addTab(shortcut_page_, tr("Shortcuts"));
    pages_->addTab(page_of({history_box}), tr("History"));
    engine_page_ = enginePage();
    pages_->addTab(engine_page_, tr("Speech engine"));
    auto * const layout = new QVBoxLayout(this);
    layout->addWidget(pages_);
    layout->addWidget(buttons);
    // The window is as large as its pages ask for, and follows them: the notes that come and go,
    // and what the service tells about itself, change how much room a page needs. A window that
    // only kept its size would squeeze the rows instead.
    layout->setSizeConstraint(QLayout::SetFixedSize);

    connect(speed_, &QSlider::valueChanged, this, [this](int value) {
        speed_label_->setText(QStringLiteral("%1x").arg(value / 100.0, 0, 'f', 2));
    });
    connect(test, &QPushButton::clicked, this, [this] {
        emit testVoiceRequested(voice_->voice(), speed_->value() / 100.0);
    });
    connect(voice_, &VoiceButton::listenRequested, this, [this](const QString & voice) {
        emit testVoiceRequested(voice, speed_->value() / 100.0);
    });
    connect(history_, &QCheckBox::toggled, history_days_, &QWidget::setEnabled);
    connect(clear, &QPushButton::clicked, this, [this] {
        if (QMessageBox::question(this, tr("Clear history"), tr("Delete every text in the history? This cannot be undone.")) ==
            QMessageBox::Yes) {
            emit clearHistoryRequested();
        }
    });
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        apply();
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, &SettingsDialog::apply);
    connect(&voices_, &VoiceCatalog::changed, this, [this] {
        pagesChanged();
    });
    connect(&models_, &ModelStore::changed, this, &SettingsDialog::engineChanged);
    connect(&models_, &ModelStore::failed, this, [this](const QString & message) {
        if (!models_.hasSettings()) engine_state_->setText(tr("The speech service could not be reached: %1").arg(message));
    });
    connect(&models_, &ModelStore::settingsRefused, this, [this](const QString & message) {
        setEngineProblem(tr("The speech service did not change its settings: %1").arg(message));
    });
    connect(engine_backend_, &QComboBox::currentIndexChanged, this, [this] {
        // Another backend counts its cards its own way: the number chosen for the one before
        // means nothing here.
        fillDevices(models_.settings().lists_cards ? -1 : 0);
        updateBackendNote();
    });
    connect(engine_device_, &QComboBox::currentIndexChanged, this, &SettingsDialog::updateBackendNote);
    connect(&models_, &ModelStore::checkRefused, this, [this](const QString & message) {
        setEngineProblem(tr("This computer was not checked: %1").arg(message));
    });
    connect(check_run_, &QPushButton::clicked, this, [this] {
        setEngineProblem(QString());
        if (models_.check().running()) {
            models_.cancelCheck();
        } else {
            // With the voice the reader speaks with, as it is chosen in this window: that is
            // the model whose speed matters to whoever asks.
            models_.checkComputer(voice_->voice());
        }
    });
    connect(check_use_, &QPushButton::clicked, this, [this] {
        const QJsonObject fastest = models_.check().recommended;
        if (fastest.isEmpty()) return;
        setEngineProblem(QString());
        models_.changeSettings(fastest);
    });
    connect(check_copy_, &QPushButton::clicked, this, [this] { QGuiApplication::clipboard()->setText(models_.check().report); });

    load();
    engineChanged();
    pagesChanged();
}

// ---- The service's settings -------------------------------------------------------------------

QWidget * SettingsDialog::enginePage() {
    auto * const page = new Page(this);
    engine_state_ = note_label(page);
    engine_state_->setObjectName(QStringLiteral("engine_state"));
    engine_controls_ = new QWidget(page);

    auto * const model_box = new QGroupBox(tr("Models"), engine_controls_);
    auto * const model_form = new QFormLayout(model_box);
    engine_model_ = list_box(model_box);
    engine_model_->setObjectName(QStringLiteral("engine_model"));
    engine_model_->setAccessibleName(tr("Model that speaks when a program names none"));
    engine_model_->setToolTip(tr("The model that speaks when a program asks for speech without naming a model or a voice.\n"
                                 "The reader does that while its voice is \"Default voice\"; any other voice brings its own model."));
    model_form->addRow(tr("&Default model:"), engine_model_);
    engine_backend_ = list_box(model_box);
    engine_backend_->setObjectName(QStringLiteral("engine_backend"));
    engine_backend_->setAccessibleName(tr("What the models run on"));
    model_form->addRow(tr("&Run the models on:"), engine_backend_);
    engine_backend_note_ = note_label(model_box);
    engine_backend_note_->setObjectName(QStringLiteral("engine_backend_note"));
    model_form->addRow(engine_backend_note_);
    engine_device_ = list_box(model_box);
    engine_device_->setObjectName(QStringLiteral("engine_device"));
    engine_device_->setAccessibleName(tr("Graphics card"));
    engine_device_->setToolTip(tr("The graphics card the models are loaded on, of those the speech engine finds.\n"
                                  "Automatic is the one with the most memory of its own."));
    model_form->addRow(tr("&Graphics card:"), engine_device_);
    engine_threads_ = new QSpinBox(model_box);
    engine_threads_->setObjectName(QStringLiteral("engine_threads"));
    engine_threads_->setAccessibleName(tr("Processor threads"));
    engine_threads_->setRange(0, 256);
    engine_threads_->setSpecialValueText(tr("Automatic"));
    engine_threads_->setToolTip(tr("Automatic is one thread for each processor core, and never more than 8."));
    model_form->addRow(tr("Processor &threads:"), engine_threads_);

    auto * const memory_box = new QGroupBox(tr("Memory"), engine_controls_);
    auto * const memory_form = new QFormLayout(memory_box);
    engine_max_models_ = new QSpinBox(memory_box);
    engine_max_models_->setObjectName(QStringLiteral("engine_max_models"));
    engine_max_models_->setAccessibleName(tr("Models kept in memory at the same time"));
    engine_max_models_->setRange(0, 16);
    engine_max_models_->setSpecialValueText(tr("No limit"));
    engine_max_models_->setToolTip(tr("When one more is needed, the model that was used longest ago leaves the memory."));
    memory_form->addRow(tr("&Models kept in memory:"), engine_max_models_);
    engine_idle_ = new QSpinBox(memory_box);
    engine_idle_->setObjectName(QStringLiteral("engine_idle"));
    engine_idle_->setAccessibleName(tr("Seconds without use after which a model leaves the memory"));
    engine_idle_->setRange(0, 7 * 24 * 3600);
    engine_idle_->setSingleStep(30);
    engine_idle_->setSpecialValueText(tr("Never"));
    engine_idle_->setSuffix(tr(" seconds"));
    engine_idle_->setToolTip(tr("A model that is not in memory has to be loaded before it speaks, which takes a moment."));
    memory_form->addRow(tr("&Free a model that is not used for:"), engine_idle_);
    engine_min_free_ = new QSpinBox(memory_box);
    engine_min_free_->setObjectName(QStringLiteral("engine_min_free"));
    engine_min_free_->setAccessibleName(tr("Megabytes of memory to leave free"));
    engine_min_free_->setRange(0, 1024 * 1024);
    engine_min_free_->setSingleStep(64);
    engine_min_free_->setSpecialValueText(tr("Not checked"));
    engine_min_free_->setSuffix(tr(" MB"));
    engine_min_free_->setToolTip(tr("A model is not loaded when, by the catalog's figures, it would leave less memory free than this."));
    memory_form->addRow(tr("&Leave free on the computer:"), engine_min_free_);
    engine_computer_ = note_label(memory_box);
    engine_computer_->setObjectName(QStringLiteral("engine_computer"));
    memory_form->addRow(engine_computer_);

    // What the computer does with a model is measured, not guessed from its parts.
    auto * const check_box = new QGroupBox(tr("Speed"), engine_controls_);
    check_box_ = check_box;
    auto * const check_layout = new QVBoxLayout(check_box);
    check_note_ = note_label(check_box);
    check_note_->setObjectName(QStringLiteral("check_note"));
    check_note_->setTextFormat(Qt::PlainText);
    check_layout->addWidget(check_note_);
    auto * const check_buttons = new QHBoxLayout;
    check_run_ = new QPushButton(check_box);
    check_run_->setObjectName(QStringLiteral("check_run"));
    check_run_->setToolTip(tr("Reads a few sentences, without sound, with the voice of the reader: on the processor and on each "
                              "graphics card.\nNothing can be read aloud while it lasts."));
    check_use_ = new QPushButton(tr("&Use the fastest"), check_box);
    check_use_->setObjectName(QStringLiteral("check_use"));
    check_copy_ = new QPushButton(tr("Copy the &report"), check_box);
    check_copy_->setObjectName(QStringLiteral("check_copy"));
    check_copy_->setToolTip(tr("What was measured and the parts of this computer, as text to paste where help is asked for.\n"
                               "It has no name of a person and no folder."));
    check_buttons->addWidget(check_run_);
    check_buttons->addWidget(check_use_);
    check_buttons->addWidget(check_copy_);
    check_buttons->addStretch(1);
    check_layout->addLayout(check_buttons);

    engine_file_ = note_label(engine_controls_);
    engine_file_->setObjectName(QStringLiteral("engine_file"));
    engine_problem_ = note_label(page);
    engine_problem_->setObjectName(QStringLiteral("engine_problem"));
    engine_problem_->setVisible(false);
    QPalette warning = engine_problem_->palette();
    warning.setColor(QPalette::WindowText, QColor(0xC4, 0x2B, 0x1C));
    engine_problem_->setPalette(warning);

    auto * const controls_layout = new QVBoxLayout(engine_controls_);
    controls_layout->setContentsMargins(0, 0, 0, 0);
    controls_layout->addWidget(model_box);
    controls_layout->addWidget(check_box);
    controls_layout->addWidget(memory_box);
    controls_layout->addWidget(engine_file_);
    auto * const layout = new QVBoxLayout(page);
    layout->addWidget(engine_state_);
    layout->addWidget(engine_controls_);
    layout->addWidget(engine_problem_);
    layout->addStretch(1);
    return page;
}

// What a page shows needs another amount of room: the window takes the size its pages ask for
// now. A page that is not showing does not tell anybody by itself, and one that has never been
// shown still goes by what its rows needed when they were put together.
void SettingsDialog::pagesChanged() {
    for (int i = 0; i < pages_->count(); ++i) lay_out(pages_->widget(i));
    pages_->updateGeometry();
}

void SettingsDialog::engineChanged() {
    const bool known = models_.hasSettings();
    engine_controls_->setEnabled(known);
    if (!known) {
        engine_state_->setText(models_.settingsUnsupported()
                                   ? tr("The speech service that is running is an older version, which cannot be asked for these "
                                        "settings. Stop it, and the reader starts the current one the next time it speaks.")
                                   : tr("Asking the speech service..."));
        engine_state_->setVisible(true);
        return;
    }
    engine_state_->setText(tr("These settings are the speech service's: every program that speaks through it shares them."));
    const EngineSettings & now = models_.settings();
    // What somebody is in the middle of changing is not taken away by news from the service.
    const EngineSettings values = engineValues();
    if (!engine_was_shown_ || values.sameSettings(engine_shown_) || values.sameSettings(now)) {
        showEngine(now);
    } else {
        fillEngineLists(values.default_model, values.backend);
        fillDevices(values.device);
        updateBackendNote();
    }

    QStringList computer;
    if (now.cores > 0) computer.append(now.cores == 1 ? tr("1 processor core") : tr("%1 processor cores").arg(now.cores));
    if (now.memory_mb > 0) {
        computer.append(tr("%1 of memory, %2 of it free")
                            .arg(dataSize(now.memory_mb * 1024 * 1024), dataSize(now.memory_free_mb * 1024 * 1024)));
    }
    QString text = computer.isEmpty() ? QString() : tr("This computer: %1.").arg(computer.join(QStringLiteral(", ")));
    if (!now.gpus.isEmpty()) text += QLatin1Char(' ') + tr("Graphics: %1.").arg(now.gpus.join(QStringLiteral(", ")));
    text += QLatin1Char(' ') + tr("The speech service holds %1 now.").arg(dataSize(now.service_memory_mb * 1024 * 1024));
    // What a model really runs on is said here: when the backend asked for cannot be used, the
    // service loads the model on the processor and goes on.
    QStringList in_memory;
    for (const auto & [id, backend] : now.in_use) {
        const ModelEntry * const entry = models_.find(id);
        in_memory.append(tr("%1 on %2").arg(entry ? entry->name : id, backend_in_a_sentence(backend)));
    }
    text += QLatin1Char(' ') + (in_memory.isEmpty() ? tr("No model is in memory.")
                                                    : tr("In memory: %1.").arg(in_memory.join(QStringLiteral(", "))));
    engine_computer_->setText(text.trimmed());
    engine_file_->setText(now.file.isEmpty() ? tr("The service was started without a settings file: changes last until it stops.")
                                             : tr("Changes are kept in %1").arg(now.file));
    showCheck();
    pagesChanged();
}

void SettingsDialog::showCheck() {
    const ComputerCheck & check = models_.check();
    // A service from before there was a check has nothing to say of it.
    check_box_->setVisible(!check.state.isEmpty());
    const bool running = check.running();
    const bool done = check.state == QLatin1String("done");
    check_run_->setText(running ? tr("&Stop the check") : done ? tr("&Check again") : tr("&Check this computer"));
    check_use_->setVisible(done && !check.recommended.isEmpty() && !check.in_use);
    check_copy_->setVisible(!running && !check.report.isEmpty());

    const ModelEntry * const entry = models_.find(check.model);
    const QString model = entry ? entry->name : check.model;
    QStringList lines;
    if (running) {
        lines.append(check.trying.isEmpty()
                         ? tr("Checking this computer with %1...").arg(model)
                         : tr("Checking this computer with %1, part %2 of %3: %4...")
                               .arg(model)
                               .arg(check.step)
                               .arg(check.steps)
                               .arg(check.trying));
    } else if (!done) {
        if (check.state == QLatin1String("cancelled")) lines.append(tr("The check was stopped."));
        if (check.state == QLatin1String("failed")) lines.append(tr("The check did not end: %1").arg(check.error));
        lines.append(tr("How fast this computer makes speech depends on the model and on what it runs on. A check reads a few "
                        "sentences on the processor and on each graphics card, and tells which is the fastest. It takes from "
                        "some seconds to a few minutes."));
    } else {
        lines.append(tr("%1 on this computer:").arg(model));
    }
    QString fastest;
    for (const ComputerCheck::Row & row : check.rows) {
        QString line;
        if (!row.ok) {
            line = tr("%1: it did not speak (%2)").arg(row.label, row.error);
        } else if (row.rtf > 0 && row.rtf <= 1) {
            line = tr("%1: speech %2 times as fast as it is heard").arg(row.label, QString::number(1.0 / row.rtf, 'f', 1));
        } else {
            line = tr("%1: slower than the speech is heard, %2 seconds for each second of it")
                       .arg(row.label, QString::number(row.rtf, 'f', 1));
        }
        if (row.fastest) {
            fastest = row.label;
            line += row.current ? tr(" - the fastest, and what the service is set to") : tr(" - the fastest");
        } else if (row.current) {
            line += tr(" - what the service is set to");
        }
        lines.append(QStringLiteral("\u2022 ") + line);
    }
    if (done && fastest.isEmpty()) {
        lines.append(tr("The model spoke on none of them."));
    } else if (done) {
        if (check.verdict == QLatin1String("slow")) {
            lines.append(tr("Even the fastest does not keep up with the playback of this model: it is read a whole sentence at a "
                            "time, with a wait between sentences. A lighter model reads without waits."));
        } else if (check.verdict == QLatin1String("keeps_up")) {
            lines.append(tr("The fastest keeps up with the playback, with little to spare: a long sentence may be followed by a "
                            "short wait."));
        }
        if (!check.in_use) lines.append(tr("The service is not set to the fastest, which is %1.").arg(fastest));
    }
    check_note_->setText(lines.join(QLatin1Char('\n')));
}

void SettingsDialog::showEngine(const EngineSettings & values) {
    fillEngineLists(values.default_model, values.backend);
    fillDevices(values.device);
    updateBackendNote();
    engine_threads_->setValue(values.threads);
    engine_max_models_->setValue(values.max_loaded_models);
    engine_idle_->setValue(values.idle_unload_seconds);
    engine_min_free_->setValue(values.min_free_memory_mb);
    engine_shown_ = engineValues();
    engine_was_shown_ = true;
}

void SettingsDialog::fillEngineLists(const QString & model, const QString & backend) {
    const EngineSettings & now = models_.settings();
    QList<std::pair<QString, QString>> items;
    bool listed = false;
    for (const ModelEntry & entry : models_.models()) {
        if (!entry.installed) continue;
        items.append({entry.name, entry.id});
        listed = listed || entry.id == model;
    }
    if (!model.isEmpty() && !listed) {
        // The default model is one that is not installed: shown as what it is.
        const ModelEntry * const entry = models_.find(model);
        items.append({tr("%1 (not installed)").arg(entry ? entry->name : model), model});
    }
    set_items(engine_model_, items, model);

    // Only what this build of the engine can do is offered.
    items.clear();
    for (const QString & id : now.engine_backends) items.append({backend_name(id), id});
    if (now.engine_backends.size() > 1 && now.backends.contains(QLatin1String("best"))) {
        items.append({backend_name(QStringLiteral("best")), QStringLiteral("best")});
    }
    if (!backend.isEmpty() && !now.engine_backends.contains(backend) &&
        !(backend == QLatin1String("best") && now.engine_backends.size() > 1)) {
        items.append({tr("%1 - not in this build of the engine").arg(backend_name(backend)), backend});
    }
    set_items(engine_backend_, items, backend);
}

// The cards of the backend that is chosen, by their names: a number alone tells nobody which
// card it is, and the engine does not count them the way the system does.
void SettingsDialog::fillDevices(int device) {
    const EngineSettings & now = models_.settings();
    const QString backend = engine_backend_->currentData().toString();
    const bool has_cards = backend != QLatin1String("cpu") && backend != QLatin1String("best");
    QList<std::pair<QString, QString>> items;
    if (now.lists_cards) {
        const EngineCard * const largest = has_cards ? now.largestCard(backend) : nullptr;
        items.append({largest ? tr("Automatic: %1").arg(largest->name) : tr("Automatic"), QStringLiteral("-1")});
    }
    bool listed = device < 0 && now.lists_cards;
    bool any = false;
    for (const EngineCard & card : now.cards) {
        if (!has_cards || card.backend != backend) continue;
        const QString text = card.shares_memory  ? tr("%1 - shares the memory of the computer").arg(card.name)
                             : card.memory_mb > 0 ? tr("%1 (%2)").arg(card.name, dataSize(card.memory_mb * 1024 * 1024))
                                                  : card.name;
        items.append({text, QString::number(card.index)});
        listed = listed || card.index == device;
        any = true;
    }
    if (has_cards && !any) {
        // The engine does not say which cards it has: they go by their number.
        for (int number = 0; number < 4; ++number) {
            items.append({tr("Card %1").arg(number), QString::number(number)});
            listed = listed || number == device;
        }
    }
    if (!listed && device >= 0) items.append({tr("Card %1").arg(device), QString::number(device)});
    if (!listed && device < 0) device = 0;
    set_items(engine_device_, items, QString::number(device));
}

void SettingsDialog::updateBackendNote() {
    const EngineSettings & now = models_.settings();
    const QString backend = engine_backend_->currentData().toString();
    const bool on_processor = backend == QLatin1String("cpu");
    const bool best = backend == QLatin1String("best");
    QString note;
    if (!best && !now.engine_backends.contains(backend)) {
        note = tr("This build of the speech engine cannot do that: the models are loaded on the processor.");
    } else if (now.engine_backends.size() <= 1) {
        note = tr("This build of the speech engine runs on the processor only.");
    } else if (best && now.lists_cards) {
        const EngineCard * const card = now.largestCard(QString());
        note = card ? tr("On this computer that is %1.").arg(card->name)
                    : tr("On this computer that is the processor: it has no graphics card with memory of its own.");
    } else if (!on_processor && now.lists_cards) {
        // The card the choice comes to, and what is known of it before anything is measured.
        const int device = engine_device_->currentData().toString().toInt();
        const EngineCard * const largest = now.largestCard(backend);
        const EngineCard * chosen = device < 0 ? largest : nullptr;
        for (const EngineCard & card : now.cards) {
            if (!chosen && card.backend == backend && (device < 0 || card.index == device)) chosen = &card;
        }
        if (chosen && chosen->shares_memory && largest) {
            note = tr("%1 is the graphics of the processor: it shares the memory of the computer and is often slower than the "
                      "processor itself. %2 has memory of its own.")
                       .arg(chosen->name, largest->name);
        } else if (chosen && chosen->shares_memory) {
            note = tr("%1 is the graphics of the processor: it shares the memory of the computer and is often slower than the "
                      "processor itself.")
                       .arg(chosen->name);
        }
    }
    engine_backend_note_->setText(note);
    engine_backend_note_->setVisible(!note.isEmpty());
    engine_device_->setEnabled(!on_processor && !best);
    if (engine_page_) pagesChanged();
}

EngineSettings SettingsDialog::engineValues() const {
    EngineSettings values;
    values.default_model = engine_model_->currentData().toString();
    values.backend = engine_backend_->currentData().toString();
    values.device = engine_device_->count() > 0 ? engine_device_->currentData().toString().toInt() : models_.settings().device;
    values.threads = engine_threads_->value();
    values.max_loaded_models = engine_max_models_->value();
    values.idle_unload_seconds = engine_idle_->value();
    values.min_free_memory_mb = engine_min_free_->value();
    return values;
}

QJsonObject SettingsDialog::engineChanges() const {
    QJsonObject changes;
    if (!models_.hasSettings() || !engine_was_shown_) return changes;
    const EngineSettings & now = models_.settings();
    const EngineSettings values = engineValues();
    if (!values.default_model.isEmpty() && values.default_model != now.default_model) {
        changes.insert(QStringLiteral("default_model"), values.default_model);
    }
    if (!values.backend.isEmpty() && values.backend != now.backend) changes.insert(QStringLiteral("backend"), values.backend);
    if (values.device != now.device) changes.insert(QStringLiteral("device"), values.device);
    if (values.threads != now.threads) changes.insert(QStringLiteral("threads"), values.threads);
    if (values.max_loaded_models != now.max_loaded_models) changes.insert(QStringLiteral("max_loaded_models"), values.max_loaded_models);
    if (values.idle_unload_seconds != now.idle_unload_seconds) {
        changes.insert(QStringLiteral("idle_unload_seconds"), values.idle_unload_seconds);
    }
    if (values.min_free_memory_mb != now.min_free_memory_mb) {
        changes.insert(QStringLiteral("min_free_memory_mb"), values.min_free_memory_mb);
    }
    return changes;
}

void SettingsDialog::setEngineProblem(const QString & problem) {
    engine_problem_->setText(problem);
    engine_problem_->setVisible(!problem.isEmpty());
    // Said where it can be read, whichever page was open when the answer came.
    if (!problem.isEmpty()) pages_->setCurrentWidget(engine_page_);
    pagesChanged();
}

// ---- The reader's settings --------------------------------------------------------------------

void SettingsDialog::load() {
    voice_->setVoice(settings_.voice());
    speed_->setValue(static_cast<int>(std::lround(settings_.speed() * 100)));
    speed_label_->setText(QStringLiteral("%1x").arg(settings_.speed(), 0, 'f', 2));
    for (const Shortcut shortcut : kShortcuts) {
        shortcuts_.value(static_cast<int>(shortcut))->setKeySequence(settings_.shortcut(shortcut));
    }
    copy_fallback_->setChecked(settings_.copyFallback());
    show_player_->setChecked(settings_.showPlayer());
    history_->setChecked(settings_.historyEnabled());
    history_days_->setValue(settings_.historyDays());
    history_days_->setEnabled(settings_.historyEnabled());
    autostart_->setChecked(autostartEnabled());
#ifdef Q_OS_MACOS
    if (system_voices_) system_voices_->setChecked(systemVoicesEnabled());
#endif
    theme_->setCurrentIndex(qMax(0, theme_->findData(settings_.theme())));
}

void SettingsDialog::apply() {
    settings_.setVoice(voice_->voice());
    settings_.setSpeed(speed_->value() / 100.0);
    for (const Shortcut shortcut : kShortcuts) {
        settings_.setShortcut(shortcut, shortcuts_.value(static_cast<int>(shortcut))->keySequence());
    }
    settings_.setCopyFallback(copy_fallback_->isChecked());
    settings_.setShowPlayer(show_player_->isChecked());
    settings_.setHistoryEnabled(history_->isChecked());
    settings_.setHistoryDays(history_days_->value());
    settings_.setTheme(theme_->currentData().toString());
    if (autostart_->isChecked() != autostartEnabled()) {
        QString error;
        if (!setAutostart(autostart_->isChecked(), &error)) {
            QMessageBox::warning(this, tr("Settings"), error);
            autostart_->setChecked(autostartEnabled());
        }
    }
#ifdef Q_OS_MACOS
    if (system_voices_ && system_voices_->isChecked() != systemVoicesEnabled()) {
        QString error;
        if (setSystemVoices(system_voices_->isChecked(), &error)) {
            // Kept, so that the next start does not put back what was turned off here.
            settings_.setSystemVoices(system_voices_->isChecked());
        } else {
            QMessageBox::warning(this, tr("Settings"), error);
            system_voices_->setChecked(systemVoicesEnabled());
        }
    }
#endif
    // The service's own settings go to the service; what it answers arrives later.
    if (const QJsonObject changes = engineChanges(); !changes.isEmpty()) {
        setEngineProblem(QString());
        models_.changeSettings(changes);
    }
    emit applied();
}

void SettingsDialog::setShortcutProblem(Shortcut shortcut, const QString & problem) {
    QLabel * const label = problems_.value(static_cast<int>(shortcut));
    if (!label) return;
    // A refusal that is news is shown: the page with the shortcuts comes to the front.
    if (!problem.isEmpty() && problem != label->text()) pages_->setCurrentWidget(shortcut_page_);
    label->setText(problem);
    label->setVisible(!problem.isEmpty());
    pagesChanged();
}

void SettingsDialog::offerUninstall() {
    if (uninstall_) return;
    uninstall_ = new QPushButton(tr("U&ninstall..."), app_form_->parentWidget());
    uninstall_->setObjectName(QStringLiteral("uninstall"));
    uninstall_->setAutoDefault(false);
    uninstall_->setToolTip(tr("Removes the program from this computer. It asks first, and it asks whether to\n"
                              "delete the voice models you downloaded and your settings as well."));
    auto * const row = new QHBoxLayout;
    row->addWidget(uninstall_);
    row->addStretch(1);
    app_form_->addRow(row);
    connect(uninstall_, &QPushButton::clicked, this, &SettingsDialog::uninstallRequested);
}

void SettingsDialog::setHistoryCount(int entries) {
    history_count_->setText(entries == 1 ? tr("1 text stored") : tr("%1 texts stored").arg(entries));
    pagesChanged();
}

}  // namespace utts::reader
