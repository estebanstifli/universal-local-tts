#include "main_window.h"

#include <QAction>
#include <QCloseEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QKeySequence>
#include <QLocale>
#include <QMenuBar>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSlider>
#include <QScrollBar>
#include <QStatusBar>
#include <QSystemTrayIcon>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextEdit>
#include <QTextLayout>
#include <QToolBar>
#include <QVBoxLayout>

#include <cmath>

#include "../settings.h"
#include "../voices.h"
#include "icons.h"
#include "voice_picker.h"

namespace utts::reader {

namespace {

int slider_from_speed(double speed) { return static_cast<int>(std::lround(speed * 100)); }

}  // namespace

// What the empty text box shows: the mascot, and how to hear a text of any other program. It is
// painted over the box and takes neither the mouse nor the keyboard from it.
class Welcome : public QWidget {
public:
    explicit Welcome(QWidget * parent) : QWidget(parent) {
        setObjectName(QStringLiteral("welcome"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setFocusPolicy(Qt::NoFocus);
    }
    void setText(const QString & text) {
        text_ = text;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override {
        constexpr int kPicture = 144;
        constexpr int kGap = 12;
        constexpr int kMargin = 24;
        QFont font = this->font();
        font.setPointSizeF(font.pointSizeF() * 1.25);
        const int flags = Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap;
        const QRect room = rect().adjusted(kMargin, 0, -kMargin, 0);
        const int text_height = QFontMetrics(font).boundingRect(room, flags, text_).height();
        const int top = (height() - kPicture - kGap - text_height) / 2;
        // The first line belongs to the placeholder of the box. Without room there is no welcome.
        if (top < fontMetrics().height() * 2) return;

        QPainter painter(this);
        const qreal ratio = devicePixelRatioF();
        const int pixels = qRound(kPicture * ratio);
        if (picture_.width() != pixels) picture_ = mascotPixmap(pixels);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawPixmap(QRect((width() - kPicture) / 2, top, kPicture, kPicture), picture_);
        painter.setFont(font);
        painter.setPen(palette().color(QPalette::Text));
        painter.drawText(QRect(room.left(), top + kPicture + kGap, room.width(), text_height), flags, text_);
    }

private:
    QString text_;
    QPixmap picture_;
};

MainWindow::MainWindow(const Actions & actions, Settings & settings, VoiceCatalog & voices, QWidget * parent)
    : QMainWindow(parent), actions_(actions), settings_(settings), voices_(voices) {
    setWindowTitle(tr("Universal TTS Reader"));
    setWindowIcon(appIcon());
    resize(720, 520);

    auto * const central = new QWidget(this);
    auto * const layout = new QVBoxLayout(central);

    // Only shown while the service has no model to read with; see syncModelNote().
    model_note_ = new QFrame(central);
    model_note_->setObjectName(QStringLiteral("model_note"));
    model_note_->setFrameShape(QFrame::StyledPanel);
    model_note_text_ = new QLabel(model_note_);
    model_note_text_->setObjectName(QStringLiteral("model_note_text"));
    model_note_text_->setTextFormat(Qt::PlainText);
    model_note_text_->setWordWrap(true);
    // The folder in the note can be selected and copied.
    model_note_text_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    model_download_ = new QPushButton(tr("&Download..."), model_note_);
    model_download_->setObjectName(QStringLiteral("model_download"));
    model_download_->setToolTip(tr("Download a voice model; its size and license are shown first"));
    model_download_->setIcon(pictureIcon(Picture::Download));
    model_download_->setIconSize(QSize(20, 20));
    model_check_ = new QPushButton(tr("Check &again"), model_note_);
    model_check_->setObjectName(QStringLiteral("model_check"));
    model_check_->setToolTip(tr("Look for an installed model again"));
    auto * const note_buttons = new QVBoxLayout;
    note_buttons->addWidget(model_download_);
    note_buttons->addWidget(model_check_);
    note_buttons->addStretch(1);
    auto * const note_layout = new QHBoxLayout(model_note_);
    note_layout->addWidget(model_note_text_, 1);
    note_layout->addLayout(note_buttons);
    model_note_->hide();
    connect(model_download_, &QPushButton::clicked, this, &MainWindow::modelDownloadRequested);
    connect(model_check_, &QPushButton::clicked, this, &MainWindow::modelCheckRequested);

    editor_ = new QPlainTextEdit(central);
    editor_->setAccessibleName(tr("Text to read"));
    editor_->setPlaceholderText(tr("Type or paste the text to read here, or open a text file."));
    editor_->setTabChangesFocus(true);
    welcome_ = new Welcome(editor_->viewport());
    editor_->viewport()->installEventFilter(this);
    connect(editor_, &QPlainTextEdit::textChanged, this, &MainWindow::syncWelcome);
    setReadShortcut({});

    auto * const voice_label = new QLabel(tr("&Voice:"), central);
    voice_ = new VoiceButton(voices_, central);
    voice_label->setBuddy(voice_);

    auto * const speed_label = new QLabel(tr("&Speed:"), central);
    speed_ = new QSlider(Qt::Horizontal, central);
    speed_->setAccessibleName(tr("Reading speed"));
    speed_->setRange(slider_from_speed(Settings::kMinSpeed), slider_from_speed(Settings::kMaxSpeed));
    speed_->setSingleStep(10);
    speed_->setPageStep(25);
    speed_->setFixedWidth(160);
    speed_label->setBuddy(speed_);
    speed_label_ = new QLabel(central);
    speed_label_->setMinimumWidth(speed_label_->fontMetrics().horizontalAdvance(QStringLiteral("0.00x")) + 4);

    read_ = new QPushButton(tr("&Read"), central);
    read_->setToolTip(tr("Read the selected part of the text, or all of it"));
    read_->setDefault(true);
    pause_ = new QPushButton(tr("&Pause"), central);
    stop_ = new QPushButton(tr("S&top"), central);
    read_->setIcon(pictureIcon(Picture::Play));
    pause_->setIcon(pictureIcon(Picture::Pause));
    stop_->setIcon(pictureIcon(Picture::Stop));
    for (QPushButton * const button : {read_, pause_, stop_}) button->setIconSize(QSize(22, 22));

    auto * const controls = new QHBoxLayout;
    controls->addWidget(voice_label);
    controls->addWidget(voice_, 1);
    controls->addSpacing(12);
    controls->addWidget(speed_label);
    controls->addWidget(speed_);
    controls->addWidget(speed_label_);
    controls->addStretch(1);
    controls->addWidget(read_);
    controls->addWidget(pause_);
    controls->addWidget(stop_);

    layout->addWidget(model_note_);
    layout->addWidget(editor_, 1);
    layout->addLayout(controls);
    setCentralWidget(central);

    state_ = new QLabel(this);
    statusBar()->addPermanentWidget(state_);

    QMenu * const file = menuBar()->addMenu(tr("&File"));
    file->addAction(actions.open_file);
    file->addAction(actions.export_audio);
    file->addSeparator();
    file->addAction(actions.quit);
    QMenu * const reading = menuBar()->addMenu(tr("&Reading"));
    reading->addAction(actions.read_text);
    reading->addAction(actions.read_clipboard);
    reading->addAction(actions.read_selection);
    reading->addSeparator();
    reading->addAction(actions.pause);
    reading->addAction(actions.stop);
    reading->addAction(actions.previous);
    reading->addAction(actions.next);
    QMenu * const tools = menuBar()->addMenu(tr("&Tools"));
    tools->addAction(actions.history);
    tools->addAction(actions.models);
    tools->addAction(actions.voices);
    tools->addAction(actions.settings);
    QMenu * const help = menuBar()->addMenu(tr("&Help"));
    help->addAction(actions.notice);
    help->addSeparator();
    help->addAction(actions.about);
    help->addAction(actions.about_qt);

    // What is done most, one click away, with the pictures of the menus at a size that shows them.
    auto * const bar = new QToolBar(tr("Toolbar"), this);
    bar->setObjectName(QStringLiteral("toolbar"));
    bar->setMovable(false);
    bar->setFloatable(false);
    bar->setContextMenuPolicy(Qt::PreventContextMenu);  // it cannot be hidden: nothing would bring it back
    bar->setIconSize(QSize(32, 32));
    bar->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    bar->addAction(actions.open_file);
    bar->addAction(actions.read_clipboard);
    bar->addAction(actions.read_selection);
    bar->addAction(actions.export_audio);
    bar->addSeparator();
    bar->addAction(actions.voices);
    bar->addAction(actions.models);
    bar->addAction(actions.history);
    bar->addAction(actions.settings);
    addToolBar(Qt::TopToolBarArea, bar);
    // Qt leaves the buttons of a toolbar out of the Tab key's round: here they are in it, after
    // the controls under the text, like every other control of the window.
    for (QAction * const action : bar->actions()) {
        if (QWidget * const button = bar->widgetForAction(action)) button->setFocusPolicy(Qt::TabFocus);
    }

    connect(read_, &QPushButton::clicked, actions.read_text, &QAction::trigger);
    connect(pause_, &QPushButton::clicked, actions.pause, &QAction::trigger);
    connect(stop_, &QPushButton::clicked, actions.stop, &QAction::trigger);
    connect(voice_, &VoiceButton::voiceChosen, this, &MainWindow::voiceChosen);
    connect(voice_, &VoiceButton::listenRequested, this, &MainWindow::voiceListenRequested);
    connect(speed_, &QSlider::valueChanged, this, [this](int value) {
        speed_label_->setText(QStringLiteral("%1x").arg(value / 100.0, 0, 'f', 2));
    });
    // The speed is applied when the slider is let go, not for every step on the way.
    connect(speed_, &QSlider::sliderReleased, this, [this] { emit speedChosen(speed_->value() / 100.0); });
    connect(speed_, &QSlider::actionTriggered, this, [this](int action) {
        if (action == QAbstractSlider::SliderMove) return;  // dragging: wait for the release
        emit speedChosen(speed_->sliderPosition() / 100.0);
    });
    connect(&voices_, &VoiceCatalog::changed, this, &MainWindow::syncControls);

    syncControls();
    setState(Reader::State::Idle);
    editor_->setFocus();
}

QString MainWindow::text() const { return editor_->toPlainText(); }

QString MainWindow::textToRead(qsizetype * start) const {
    const QTextCursor cursor = editor_->textCursor();
    if (start) *start = cursor.hasSelection() ? cursor.selectionStart() : 0;
    if (!cursor.hasSelection()) return editor_->toPlainText();
    QString selected = cursor.selectedText();
    selected.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
    return selected;
}

void MainWindow::setText(const QString & text) {
    clearHighlight();
    editor_->setPlainText(text);
}

void MainWindow::setState(Reader::State state) {
    const bool active = state != Reader::State::Idle;
    const bool paused = state == Reader::State::Paused;
    pause_->setEnabled(active);
    pause_->setText(paused ? tr("&Resume") : tr("&Pause"));
    stop_->setEnabled(active);
    switch (state) {
    case Reader::State::Idle: state_->setText(tr("Ready")); break;
    case Reader::State::Starting: state_->setText(tr("Preparing...")); break;
    case Reader::State::Speaking: state_->setText(tr("Reading")); break;
    case Reader::State::Paused: state_->setText(tr("Paused")); break;
    }
    if (!active) clearHighlight();
}

void MainWindow::highlight(qsizetype offset, qsizetype length) {
    QTextCursor cursor(editor_->document());
    cursor.setPosition(static_cast<int>(qMin<qsizetype>(offset, editor_->document()->characterCount() - 1)));
    cursor.setPosition(static_cast<int>(qMin<qsizetype>(offset + length, editor_->document()->characterCount() - 1)),
                       QTextCursor::KeepAnchor);
    QTextEdit::ExtraSelection selection;
    selection.cursor = cursor;
    selection.format.setBackground(palette().color(QPalette::Highlight));
    selection.format.setForeground(palette().color(QPalette::HighlightedText));
    editor_->setExtraSelections({selection});
    // Keeps the sentence in view without moving the user's own cursor: the view is scrolled by
    // hand. The scroll bar of this widget counts lines of text.
    if (!editor_->viewport()->rect().contains(editor_->cursorRect(cursor))) {
        QTextCursor first(editor_->document());
        first.setPosition(cursor.selectionStart());
        const QTextBlock block = first.block();
        int line = block.firstLineNumber();
        if (block.layout()) line += block.layout()->lineForTextPosition(first.positionInBlock()).lineNumber();
        editor_->verticalScrollBar()->setValue(qMax(0, line - 1));
    }
}

void MainWindow::clearHighlight() { editor_->setExtraSelections({}); }

void MainWindow::showStatus(const QString & message, int milliseconds) { statusBar()->showMessage(message, milliseconds); }

void MainWindow::setReadShortcut(const QKeySequence & shortcut) {
    const QString text = shortcut.isEmpty() ? tr("Paste a text here and press Read to hear it.")
                                            : tr("Select text in any program, press %1 and listen.")
                                                  .arg(shortcut.toString(QKeySequence::NativeText));
    welcome_->setText(text);
    // Painted text says nothing to a screen reader: the box says it.
    editor_->setAccessibleDescription(text);
}

void MainWindow::syncWelcome() {
    welcome_->setGeometry(editor_->viewport()->rect());
    welcome_->setVisible(editor_->document()->isEmpty());
}

bool MainWindow::eventFilter(QObject * watched, QEvent * event) {
    if (event->type() == QEvent::Resize && watched == editor_->viewport()) syncWelcome();
    return QMainWindow::eventFilter(watched, event);
}

// Without a model the reader can do nothing, and nothing else in the window would say why.
void MainWindow::syncModelNote() {
    const bool missing = voices_.modelMissing();
    if (missing) {
        const MissingModel & model = voices_.missingModel();
        const QString which = model.name.isEmpty()
                                  ? tr("the default model")
                                  : tr("%1 (%2, %3)")
                                        .arg(model.name,
                                             QLocale().formattedDataSize(static_cast<qint64>(model.bytes), 0, QLocale::DataSizeSIFormat),
                                             model.license);
        QString text = tr("No voice model is installed, so nothing can be read yet.\n\n"
                          "Choose Download to get %1 from the Internet. Models are kept in %2")
                           .arg(which, model.folder);
        if (!model_download_progress_.isEmpty()) text += QStringLiteral("\n\n") + model_download_progress_;
        if (model_note_text_->text() != text) model_note_text_->setText(text);
        // A screen reader that lands on a button hears what it is about.
        model_download_->setAccessibleDescription(text);
        model_check_->setAccessibleDescription(text);
        model_download_->setEnabled(model_download_progress_.isEmpty());
    }
    model_note_->setVisible(missing);
}

void MainWindow::setModelDownload(const QString & progress) {
    if (progress == model_download_progress_) return;
    model_download_progress_ = progress;
    syncModelNote();
}

void MainWindow::syncControls() {
    syncModelNote();
    voice_->setVoice(settings_.voice());
    const QSignalBlocker blocker(speed_);
    speed_->setValue(slider_from_speed(settings_.speed()));
    speed_label_->setText(QStringLiteral("%1x").arg(settings_.speed(), 0, 'f', 2));
}

// Closing the window does not end the application: it stays in the notification area, where
// "Quit" does.
// Closing the window does not end the program, which goes on waiting for its shortcuts. It
// waits in the notification area; on a desktop that has none (GNOME without an extension for
// it), a hidden window could not be reached again, so there the window is minimized instead.
//
// That is for the person who closes the window. When the program itself is ending, or the
// session is, Qt asks every window to close, and a window that refuses stops the program from
// quitting or the user from signing out: those requests are let through.
void MainWindow::closeEvent(QCloseEvent * event) {
    if (!event->spontaneous()) {
        event->accept();
        return;
    }
    const bool has_area = notification_area_ ? notification_area_() : QSystemTrayIcon::isSystemTrayAvailable();
    if (has_area) hide();
    else showMinimized();
    event->ignore();
}

}  // namespace utts::reader
