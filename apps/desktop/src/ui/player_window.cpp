#include "player_window.h"

#include <QEvent>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QProgressBar>
#include <QScreen>
#include <QToolButton>
#include <QVBoxLayout>

#include "icons.h"

#ifdef Q_OS_WIN
#include <windows.h>
#endif
#ifdef Q_OS_MACOS
#include "platform/system.h"
#endif

namespace utts::reader {

PlayerWindow::PlayerWindow(QWidget * parent)
    : QWidget(parent, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus) {
    setAttribute(Qt::WA_ShowWithoutActivating);
    // On a Mac the windows of this kind go away when their application is not the one in front,
    // which is exactly when this one is needed.
    setAttribute(Qt::WA_MacAlwaysShowToolWindow);
    setAttribute(Qt::WA_TranslucentBackground);
    setFocusPolicy(Qt::NoFocus);
    setWindowTitle(tr("Universal TTS Reader - player"));
    setAccessibleName(tr("Reading player"));
    setFixedWidth(380);

    status_ = new QLabel(this);
    status_->setAccessibleName(tr("Reading status"));
    QFont small = status_->font();
    small.setPointSizeF(small.pointSizeF() * 0.9);
    status_->setFont(small);

    sentence_ = new QLabel(this);
    sentence_->setAccessibleName(tr("Sentence being read"));
    sentence_->setWordWrap(true);
    sentence_->setTextFormat(Qt::PlainText);
    sentence_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    sentence_->setFixedHeight(sentence_->fontMetrics().lineSpacing() * 3);

    progress_ = new QProgressBar(this);
    progress_->setAccessibleName(tr("Reading progress"));
    progress_->setRange(0, 1000);
    progress_->setTextVisible(false);
    progress_->setFixedHeight(4);

    previous_ = button(tr("Previous sentence"), tr("Go back one sentence"));
    pause_ = button(tr("Pause"), tr("Pause or resume the reading"));
    next_ = button(tr("Next sentence"), tr("Skip to the next sentence"));
    stop_ = button(tr("Stop"), tr("Stop reading"));
    slower_ = button(tr("Slower"), tr("Read more slowly"));
    slower_->setText(QStringLiteral("\u2212"));
    faster_ = button(tr("Faster"), tr("Read faster"));
    faster_->setText(QStringLiteral("+"));
    voice_ = button(tr("Change voice"), tr("Choose another voice"));
    voice_->setText(tr("Voice..."));
    speed_ = new QLabel(this);
    speed_->setAccessibleName(tr("Reading speed"));
    speed_->setAlignment(Qt::AlignCenter);
    speed_->setMinimumWidth(speed_->fontMetrics().horizontalAdvance(QStringLiteral("0.00x")) + 6);

    connect(previous_, &QToolButton::clicked, this, &PlayerWindow::previousRequested);
    connect(pause_, &QToolButton::clicked, this, &PlayerWindow::pauseToggled);
    connect(next_, &QToolButton::clicked, this, &PlayerWindow::nextRequested);
    connect(stop_, &QToolButton::clicked, this, &PlayerWindow::stopRequested);
    connect(slower_, &QToolButton::clicked, this, [this] { emit speedStepRequested(-1); });
    connect(faster_, &QToolButton::clicked, this, [this] { emit speedStepRequested(1); });
    connect(voice_, &QToolButton::clicked, this, &PlayerWindow::voiceRequested);

    auto * const controls = new QHBoxLayout;
    controls->setSpacing(4);
    controls->addWidget(previous_);
    controls->addWidget(pause_);
    controls->addWidget(next_);
    controls->addWidget(stop_);
    controls->addStretch(1);
    controls->addWidget(slower_);
    controls->addWidget(speed_);
    controls->addWidget(faster_);
    controls->addSpacing(8);
    controls->addWidget(voice_);

    auto * const layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 10, 14, 10);
    layout->setSpacing(6);
    layout->addWidget(status_);
    layout->addWidget(sentence_);
    layout->addWidget(progress_);
    layout->addLayout(controls);

    hide_.setSingleShot(true);
    connect(&hide_, &QTimer::timeout, this, &QWidget::hide);
    setSpeed(1.0);
    setState(Reader::State::Idle);
}

QToolButton * PlayerWindow::button(const QString & name, const QString & tip) {
    auto * const created = new QToolButton(this);
    created->setAccessibleName(name);
    created->setToolTip(tip);
    created->setFocusPolicy(Qt::NoFocus);
    created->setAutoRaise(true);
    created->setCursor(Qt::ArrowCursor);
    return created;
}

void PlayerWindow::setState(Reader::State state) {
    state_ = state;
    const bool active = state != Reader::State::Idle;
    const bool paused = state == Reader::State::Paused;
    updateIcons();
    pause_->setAccessibleName(paused ? tr("Resume") : tr("Pause"));
    for (QToolButton * const control : {previous_, pause_, next_, stop_}) control->setEnabled(active);
    QString text;
    switch (state) {
    case Reader::State::Idle: text = tr("Finished"); break;
    case Reader::State::Starting: text = tr("Preparing..."); break;
    case Reader::State::Speaking: text = tr("Reading"); break;
    case Reader::State::Paused: text = tr("Paused"); break;
    }
    status_->setText(voice_name_.isEmpty() ? text : tr("%1  |  %2").arg(text, voice_name_));
    if (active) hide_.stop();
}

void PlayerWindow::updateIcons() {
    previous_->setIcon(controlIcon(ControlIcon::Previous, palette()));
    pause_->setIcon(controlIcon(state_ == Reader::State::Paused ? ControlIcon::Play : ControlIcon::Pause, palette()));
    next_->setIcon(controlIcon(ControlIcon::Next, palette()));
    stop_->setIcon(controlIcon(ControlIcon::Stop, palette()));
}

// The symbols are drawn in the palette's colors, so a change between light and dark redraws them.
void PlayerWindow::changeEvent(QEvent * event) {
    QWidget::changeEvent(event);
    if (event->type() == QEvent::PaletteChange && stop_) updateIcons();
}

void PlayerWindow::setSentence(const QString & sentence) { sentence_->setText(sentence); }

void PlayerWindow::setProgress(double fraction) { progress_->setValue(static_cast<int>(fraction * 1000)); }

void PlayerWindow::setSpeed(double speed) { speed_->setText(QStringLiteral("%1x").arg(speed, 0, 'f', 2)); }

void PlayerWindow::setVoiceName(const QString & name) {
    voice_name_ = name;
    setState(state_);
}

void PlayerWindow::place(const QPoint & position) {
    adjustSize();
    QPoint target = position;
    const QScreen * screen = position.isNull() ? nullptr : QGuiApplication::screenAt(position);
    if (!screen) {
        // Next to the notification area of the main screen.
        screen = QGuiApplication::primaryScreen();
        const QRect area = screen->availableGeometry();
        target = QPoint(area.right() - width() - 24, area.bottom() - height() - 24);
    }
    const QRect area = screen->availableGeometry();
    target.setX(qBound(area.left(), target.x(), qMax(area.left(), area.right() - width())));
    target.setY(qBound(area.top(), target.y(), qMax(area.top(), area.bottom() - height())));
    move(target);
}

// Qt keeps the window from being activated when it is shown or clicked. Windows can still pick
// it as the next active window when the one in front closes, unless the window itself says no.
void PlayerWindow::stayInactive() {
#ifdef Q_OS_WIN
    const HWND window = reinterpret_cast<HWND>(winId());
    const LONG_PTR style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if (!(style & WS_EX_NOACTIVATE)) SetWindowLongPtrW(window, GWL_EXSTYLE, style | WS_EX_NOACTIVATE);
#endif
#ifdef Q_OS_MACOS
    // A click on one of its buttons would make this application the active one, and take the
    // keyboard from the one the user is reading in.
    keepFromActivating(static_cast<quintptr>(winId()));
#endif
}

// Shown without being activated (WA_ShowWithoutActivating): the user's application keeps the focus.
void PlayerWindow::appear() {
    stayInactive();
    show();
#ifdef Q_OS_MACOS
    // The system's window only exists for certain once it is shown.
    stayInactive();
#endif
}

void PlayerWindow::present(const QPoint & position) {
    hide_.stop();
    if (isVisible()) return;
    place(position);
    appear();
}

void PlayerWindow::showNotice(const QString & text, const QPoint & position, int milliseconds) {
    setSentence(text);
    setProgress(0);
    status_->setText(tr("Universal TTS Reader"));
    if (!isVisible()) {
        place(position);
        appear();
    }
    hide_.start(milliseconds);
}

void PlayerWindow::dismissSoon(int milliseconds) { hide_.start(milliseconds); }

void PlayerWindow::paintEvent(QPaintEvent *) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(palette().color(QPalette::Mid), 1));
    painter.setBrush(palette().color(QPalette::Window));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
}

// The window has no title bar: it is moved by dragging any part that is not a button.
void PlayerWindow::mousePressEvent(QMouseEvent * event) {
    if (event->button() != Qt::LeftButton) return;
    dragging_ = true;
    drag_offset_ = event->globalPosition().toPoint() - frameGeometry().topLeft();
}

void PlayerWindow::mouseMoveEvent(QMouseEvent * event) {
    if (dragging_) move(event->globalPosition().toPoint() - drag_offset_);
}

void PlayerWindow::mouseReleaseEvent(QMouseEvent * event) {
    if (event->button() != Qt::LeftButton || !dragging_) return;
    dragging_ = false;
    emit moved(pos());
}

}  // namespace utts::reader
