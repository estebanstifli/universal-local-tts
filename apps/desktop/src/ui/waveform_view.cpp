#include "waveform_view.h"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace utts::reader {

namespace {

// How near an edge of the box the pointer takes that edge, and how far it must go with the
// button down before a new box is begun: a click by itself changes nothing.
constexpr int kEdgeReach = 7;
constexpr int kDragStart = 3;
// A step of the arrow keys, and of the arrow keys with Ctrl, in seconds.
constexpr double kStep = 0.1;
constexpr double kLongStep = 1.0;

const QColor kPlayhead(0xF2, 0x6B, 0x3A);  // the orange of the mascot's headphones

QColor faded(QColor color, int alpha) {
    color.setAlpha(alpha);
    return color;
}

}  // namespace

WaveformView::WaveformView(QWidget * parent) : QWidget(parent) {
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setMouseTracking(true);
    setAccessibleName(tr("The part of the recording that is kept"));
    setToolTip(tr("Drag the edges of the box to choose the part of the recording that is kept, or drag outside it to draw "
                  "another. With the keyboard: Left and Right move where it begins; with Shift, where it ends."));
}

QSize WaveformView::sizeHint() const { return {480, 104}; }

QSize WaveformView::minimumSizeHint() const { return {200, 72}; }

void WaveformView::setPlaceholder(const QString & text) {
    placeholder_ = text;
    update();
}

void WaveformView::setLimits(double shortest, double longest) {
    shortest_seconds_ = shortest;
    longest_seconds_ = longest;
    if (!clip_.empty()) setSelection(selection_);
}

void WaveformView::setClip(Clip clip, ClipRange selection) {
    clip_ = std::move(clip);
    live_ = false;
    levels_.clear();
    playhead_ = -1.0;
    drag_ = Drag::None;
    selection_ = ClipRange();
    measure();
    choose(selection);
    update();
}

void WaveformView::clear() {
    const bool had = selection_.size() > 0;
    clip_ = Clip();
    selection_ = ClipRange();
    columns_.clear();
    live_ = false;
    levels_.clear();
    playhead_ = -1.0;
    drag_ = Drag::None;
    unsetCursor();
    update();
    if (had) emit selectionChanged();
}

void WaveformView::setSelection(ClipRange selection) { choose(selection); }

void WaveformView::startLive(double seconds) {
    clear();
    live_ = true;
    live_seconds_ = seconds > 0.0 ? seconds : 1.0;
    update();
}

void WaveformView::addLevel(double at_seconds, float level) {
    if (!live_) return;
    levels_.emplace_back(at_seconds, std::clamp(level, 0.0f, 1.0f));
    update();
}

void WaveformView::setPlayhead(double seconds) {
    if (seconds == playhead_) return;
    playhead_ = seconds;
    update();
}

// ---- Places -----------------------------------------------------------------------------------

QRect WaveformView::plot() const { return rect().adjusted(2, 2, -2, -2); }

int WaveformView::xOf(size_t sample) const {
    const QRect area = plot();
    if (clip_.empty()) return area.left();
    return area.left() + static_cast<int>(std::llround(static_cast<double>(sample) * area.width() / static_cast<double>(clip_.samples.size())));
}

size_t WaveformView::sampleAt(int x) const {
    const QRect area = plot();
    if (clip_.empty() || area.width() <= 0) return 0;
    const double part = std::clamp(static_cast<double>(x - area.left()) / area.width(), 0.0, 1.0);
    return static_cast<size_t>(std::llround(part * static_cast<double>(clip_.samples.size())));
}

size_t WaveformView::shortest() const {
    const auto wanted = static_cast<size_t>(std::max(0.0, shortest_seconds_) * clip_.sample_rate);
    return std::clamp<size_t>(wanted, 1, std::max<size_t>(1, clip_.samples.size()));
}

size_t WaveformView::longest() const {
    const size_t all = clip_.samples.size();
    if (longest_seconds_ <= 0.0) return all;
    return std::clamp(static_cast<size_t>(longest_seconds_ * clip_.sample_rate), shortest(), std::max(shortest(), all));
}

ClipRange WaveformView::between(size_t fixed, size_t moving, bool after) const {
    const size_t all = clip_.samples.size();
    fixed = std::min(fixed, all);
    moving = std::min(moving, all);
    const size_t least = shortest();
    const size_t most = longest();
    ClipRange range;
    if (after) {
        moving = std::max(moving, fixed);
        range.begin = fixed;
        range.end = std::clamp(moving, std::min(all, fixed + least), std::min(all, fixed + most));
        // No room after the fixed place for the shortest part: it reaches back instead.
        if (range.size() < least) range.begin = range.end - std::min(range.end, least);
    } else {
        moving = std::min(moving, fixed);
        range.end = fixed;
        range.begin = std::clamp(moving, fixed - std::min(fixed, most), fixed - std::min(fixed, least));
        if (range.size() < least) range.end = std::min(all, range.begin + least);
    }
    return range;
}

void WaveformView::choose(ClipRange selection) {
    if (clip_.empty()) return;
    const size_t all = clip_.samples.size();
    selection.end = std::min(selection.end, all);
    selection.begin = std::min(selection.begin, selection.end);
    // Brought within the limits from where it begins, which is the place a person set first.
    const ClipRange fitted = between(selection.begin, selection.end, true);
    if (fitted == selection_) return;
    selection_ = fitted;
    update();
    emit selectionChanged();
}

void WaveformView::measure() {
    columns_.clear();
    peak_ = 0;
    const int width = plot().width();
    if (clip_.empty() || width <= 0) return;
    columns_.assign(static_cast<size_t>(width), {0, 0});
    const size_t all = clip_.samples.size();
    for (size_t column = 0; column < columns_.size(); ++column) {
        const size_t from = column * all / columns_.size();
        const size_t to = std::max(from + 1, (column + 1) * all / columns_.size());
        std::int16_t low = clip_.samples[from];
        std::int16_t high = low;
        for (size_t i = from; i < to && i < all; ++i) {
            low = std::min(low, clip_.samples[i]);
            high = std::max(high, clip_.samples[i]);
        }
        columns_[column] = {low, high};
        peak_ = std::max({peak_, std::abs(static_cast<int>(low)), std::abs(static_cast<int>(high))});
    }
}

void WaveformView::resizeEvent(QResizeEvent * event) {
    QWidget::resizeEvent(event);
    measure();
}

// ---- Drawing ----------------------------------------------------------------------------------

void WaveformView::paintEvent(QPaintEvent *) {
    QPainter painter(this);
    const QPalette & colors = palette();
    const QColor accent = colors.color(QPalette::Highlight);
    const QColor ink = colors.color(QPalette::Text);

    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    painter.setBrush(colors.color(QPalette::Base));
    const QRectF frame = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.drawRoundedRect(frame, 5, 5);

    const QRect area = plot();
    const int middle = area.center().y();
    const double half = (area.height() - 8) / 2.0;
    painter.save();
    QPainterPath inside;
    inside.addRoundedRect(QRectF(area), 4, 4);
    painter.setClipPath(inside);

    if (live_) {
        // The line still to fill, and a bar for every moment heard so far.
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.setPen(QPen(faded(ink, 50), 1));
        painter.drawLine(area.left(), middle, area.right(), middle);
        painter.setPen(Qt::NoPen);
        painter.setBrush(accent);
        int last_x = area.left() - 3;
        for (const auto & [at, level] : levels_) {
            const int x = area.left() + static_cast<int>(at / live_seconds_ * area.width());
            if (x < last_x + 3 || x > area.right()) continue;  // a bar and a gap: the next one starts after them
            last_x = x;
            // A voice at an arm's length is a tenth of what the microphone holds: the root of
            // the level makes it a third of the height, which is seen.
            const int reach = std::max(1, static_cast<int>(std::sqrt(level) * half));
            painter.drawRect(QRect(x, middle - reach, 2, reach * 2));
        }
    } else if (clip_.empty()) {
        painter.setPen(faded(ink, 130));
        painter.drawText(area.adjusted(8, 0, -8, 0), Qt::AlignCenter | Qt::TextWordWrap, placeholder_);
    } else {
        const int from = xOf(selection_.begin);
        const int to = xOf(selection_.end);
        // What is left out is in the shade; what is kept has the colour of what is selected.
        painter.setPen(Qt::NoPen);
        painter.setBrush(faded(colors.color(QPalette::Window), 190));
        painter.drawRect(QRect(area.left(), area.top(), from - area.left(), area.height()));
        painter.drawRect(QRect(to, area.top(), area.right() + 1 - to, area.height()));
        painter.setBrush(faded(accent, 34));
        painter.drawRect(QRect(from, area.top(), to - from, area.height()));

        painter.setRenderHint(QPainter::Antialiasing, false);
        // A quiet recording is drawn as tall as a loud one: what matters is where the voice is.
        const double scale = half / std::max(peak_, 1600);
        for (int column = 0; column < static_cast<int>(columns_.size()); ++column) {
            const int x = area.left() + column;
            const bool kept = x >= from && x < to;
            painter.setPen(kept ? accent : faded(ink, 90));
            const int top = middle - static_cast<int>(std::lround(columns_[static_cast<size_t>(column)].second * scale));
            const int bottom = middle - static_cast<int>(std::lround(columns_[static_cast<size_t>(column)].first * scale));
            painter.drawLine(x, std::min(top, middle), x, std::max(bottom, middle));
        }

        // The box, and a grip on each of its edges.
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(accent, 2));
        painter.drawRect(QRectF(from + 1, area.top() + 1, std::max(2, to - from - 2), area.height() - 2));
        painter.setPen(Qt::NoPen);
        for (const int edge : {from, to}) {
            // Drawn inside the widget even when the edge is at its end.
            const int x = std::clamp(edge, area.left() + 4, area.right() - 3);
            painter.setBrush(accent);
            painter.drawRoundedRect(QRectF(x - 4, middle - 15, 8, 30), 3, 3);
            painter.setBrush(colors.color(QPalette::HighlightedText));
            painter.drawRect(QRectF(x - 0.5, middle - 7, 1, 14));
        }

        if (playhead_ >= 0.0) {
            const int x = xOf(static_cast<size_t>(playhead_ * clip_.sample_rate));
            painter.setRenderHint(QPainter::Antialiasing, false);
            painter.setPen(QPen(kPlayhead, 2));
            painter.drawLine(x, area.top(), x, area.bottom());
        }
    }
    painter.restore();

    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(hasFocus() ? QPen(accent, 2) : QPen(colors.color(QPalette::Mid), 1));
    painter.drawRoundedRect(hasFocus() ? QRectF(rect()).adjusted(1, 1, -1, -1) : frame, 5, 5);
}

// ---- The pointer and the keys -----------------------------------------------------------------

WaveformView::Drag WaveformView::partAt(int x) const {
    if (clip_.empty()) return Drag::None;
    const int from = xOf(selection_.begin);
    const int to = xOf(selection_.end);
    const int to_begin = std::abs(x - from);
    const int to_end = std::abs(x - to);
    if (std::min(to_begin, to_end) <= kEdgeReach) return to_begin < to_end ? Drag::Begin : Drag::End;
    return x > from && x < to ? Drag::Move : Drag::New;
}

void WaveformView::mousePressEvent(QMouseEvent * event) {
    if (event->button() != Qt::LeftButton || clip_.empty()) {
        QWidget::mousePressEvent(event);
        return;
    }
    const int x = static_cast<int>(event->position().x());
    drag_ = partAt(x);
    pressed_x_ = x;
    anchor_ = sampleAt(x);
    grip_ = static_cast<std::ptrdiff_t>(anchor_) - static_cast<std::ptrdiff_t>(selection_.begin);
    if (drag_ == Drag::Move) setCursor(Qt::ClosedHandCursor);
    event->accept();
}

void WaveformView::mouseMoveEvent(QMouseEvent * event) {
    const int x = static_cast<int>(event->position().x());
    if (clip_.empty()) return;
    if (drag_ == Drag::None || !(event->buttons() & Qt::LeftButton)) {
        // Nothing is held: the pointer says what pressing here would take.
        switch (partAt(x)) {
            case Drag::Begin:
            case Drag::End: setCursor(Qt::SizeHorCursor); break;
            case Drag::Move: setCursor(Qt::OpenHandCursor); break;
            default: setCursor(Qt::CrossCursor); break;
        }
        return;
    }
    const size_t here = sampleAt(x);
    switch (drag_) {
        case Drag::Begin: choose(between(selection_.end, here, false)); break;
        case Drag::End: choose(between(selection_.begin, here, true)); break;
        case Drag::Move: {
            const size_t length = selection_.size();
            const std::ptrdiff_t wanted = static_cast<std::ptrdiff_t>(here) - grip_;
            const auto most = static_cast<std::ptrdiff_t>(clip_.samples.size() - length);
            const auto begin = static_cast<size_t>(std::clamp<std::ptrdiff_t>(wanted, 0, most));
            ClipRange moved{begin, begin + length};
            if (!(moved == selection_)) {
                selection_ = moved;
                update();
                emit selectionChanged();
            }
            break;
        }
        case Drag::New:
            if (std::abs(x - pressed_x_) >= kDragStart) choose(between(anchor_, here, here >= anchor_));
            break;
        default: break;
    }
    event->accept();
}

void WaveformView::mouseReleaseEvent(QMouseEvent * event) {
    if (event->button() == Qt::LeftButton && drag_ != Drag::None) {
        drag_ = Drag::None;
        const int x = static_cast<int>(event->position().x());
        const Drag under = partAt(x);
        setCursor(under == Drag::Move ? Qt::OpenHandCursor : under == Drag::New ? Qt::CrossCursor : Qt::SizeHorCursor);
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void WaveformView::keyPressEvent(QKeyEvent * event) {
    const bool left = event->key() == Qt::Key_Left;
    const bool right = event->key() == Qt::Key_Right;
    if (clip_.empty() || (!left && !right)) {
        QWidget::keyPressEvent(event);
        return;
    }
    const double seconds = (event->modifiers() & Qt::ControlModifier) ? kLongStep : kStep;
    const auto step = static_cast<std::ptrdiff_t>(seconds * clip_.sample_rate) * (left ? -1 : 1);
    const auto all = static_cast<std::ptrdiff_t>(clip_.samples.size());
    if (event->modifiers() & Qt::ShiftModifier) {
        const std::ptrdiff_t end = std::clamp<std::ptrdiff_t>(static_cast<std::ptrdiff_t>(selection_.end) + step, 0, all);
        // One edge moves, and gives way to the limits; the other stays where it is.
        choose(between(selection_.begin, static_cast<size_t>(end), true));
    } else {
        const std::ptrdiff_t begin = std::clamp<std::ptrdiff_t>(static_cast<std::ptrdiff_t>(selection_.begin) + step, 0, all);
        choose(between(selection_.end, static_cast<size_t>(begin), false));
    }
    event->accept();
}

void WaveformView::focusInEvent(QFocusEvent * event) {
    QWidget::focusInEvent(event);
    update();
}

void WaveformView::focusOutEvent(QFocusEvent * event) {
    QWidget::focusOutEvent(event);
    update();
}

}  // namespace utts::reader
