#include "settings_dialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QVBoxLayout>

#include <cmath>

#include "../platform/system.h"
#include "../voices.h"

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

}  // namespace

SettingsDialog::SettingsDialog(Settings & settings, VoiceCatalog & voices, QWidget * parent)
    : QDialog(parent), settings_(settings), voices_(voices) {
    setWindowTitle(tr("Settings"));

    // ---- Voice
    auto * const voice_box = new QGroupBox(tr("Voice"), this);
    auto * const voice_form = new QFormLayout(voice_box);
    voice_ = new QComboBox(voice_box);
    voice_->setAccessibleName(tr("Voice"));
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
        edit->setMaximumSequenceLength(1);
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
    copy_fallback_->setToolTip(tr("Sends Ctrl+Insert to the application and puts the clipboard back afterwards.\n"
                                  "Never used in terminal windows."));
    show_player_ = new QCheckBox(tr("Show the &floating player while reading"), reading_box);
    reading_layout->addWidget(copy_fallback_);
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
    autostart_ = new QCheckBox(tr("Start when I sign in to &Windows"), app_box);
    app_form->addRow(autostart_);
    theme_ = new QComboBox(app_box);
    theme_->setAccessibleName(tr("Appearance"));
    theme_->addItem(tr("Same as the system"), QStringLiteral("system"));
    theme_->addItem(tr("Light"), QStringLiteral("light"));
    theme_->addItem(tr("Dark"), QStringLiteral("dark"));
    app_form->addRow(tr("&Appearance:"), theme_);

    auto * const buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply, this);

    auto * const layout = new QVBoxLayout(this);
    layout->addWidget(voice_box);
    layout->addWidget(shortcut_box);
    layout->addWidget(reading_box);
    layout->addWidget(history_box);
    layout->addWidget(app_box);
    layout->addWidget(buttons);

    connect(speed_, &QSlider::valueChanged, this, [this](int value) {
        speed_label_->setText(QStringLiteral("%1x").arg(value / 100.0, 0, 'f', 2));
    });
    connect(test, &QPushButton::clicked, this, [this] {
        emit testVoiceRequested(voice_->currentData().toString(), speed_->value() / 100.0);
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
    connect(&voices_, &VoiceCatalog::changed, this, [this] { voices_.fill(voice_, voice_->currentData().toString()); });

    load();
}

void SettingsDialog::load() {
    voices_.fill(voice_, settings_.voice());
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
    theme_->setCurrentIndex(qMax(0, theme_->findData(settings_.theme())));
}

void SettingsDialog::apply() {
    settings_.setVoice(voice_->currentData().toString());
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
    emit applied();
}

void SettingsDialog::setShortcutProblem(Shortcut shortcut, const QString & problem) {
    QLabel * const label = problems_.value(static_cast<int>(shortcut));
    if (!label) return;
    label->setText(problem);
    label->setVisible(!problem.isEmpty());
}

void SettingsDialog::setHistoryCount(int entries) {
    history_count_->setText(entries == 1 ? tr("1 text stored") : tr("%1 texts stored").arg(entries));
}

}  // namespace utts::reader
