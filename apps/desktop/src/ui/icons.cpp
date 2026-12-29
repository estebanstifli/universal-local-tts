#include "icons.h"

#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>

namespace utts::reader {

namespace {

// From this size up, in pixels, the application's icon is the mascot; below it the face would
// be a blur, and the icon is the plain bubble.
constexpr int kSmallestMascot = 32;

// A speech bubble holding three sound bars.
QPixmap draw_bubble(int size) {
    QPixmap pixmap(size, size);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    const qreal unit = size / 16.0;

    QPainterPath bubble;
    bubble.addRoundedRect(QRectF(1 * unit, 1.5 * unit, 14 * unit, 10.5 * unit), 3 * unit, 3 * unit);
    QPainterPath tail;
    tail.moveTo(4 * unit, 11.5 * unit);
    tail.lineTo(3.5 * unit, 15 * unit);
    tail.lineTo(8 * unit, 11.5 * unit);
    tail.closeSubpath();
    painter.fillPath(bubble.united(tail), QColor(0x1F, 0x6F, 0xEB));

    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::white);
    const qreal bar = 1.7 * unit;
    const qreal heights[] = {3.5, 6.5, 4.5};
    for (int i = 0; i < 3; ++i) {
        const qreal height = heights[i] * unit;
        const qreal x = (4.4 + i * 2.8) * unit;
        painter.drawRoundedRect(QRectF(x, 6.75 * unit - height / 2, bar, height), bar / 2, bar / 2);
    }
    return pixmap;
}

QPixmap draw(int size) {
    if (size >= kSmallestMascot) {
        const QPixmap picture = mascotPixmap(size);
        if (!picture.isNull()) return picture;
    }
    return draw_bubble(size);
}

QPixmap draw_control(ControlIcon which, const QColor & color, int size) {
    QPixmap pixmap(size, size);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    const qreal unit = size / 16.0;
    const auto triangle = [&](qreal left, qreal right) {  // pointing from `left` to `right`
        QPainterPath path;
        path.moveTo(left * unit, 3.5 * unit);
        path.lineTo(right * unit, 8 * unit);
        path.lineTo(left * unit, 12.5 * unit);
        path.closeSubpath();
        painter.drawPath(path);
    };
    const auto bar = [&](qreal x, qreal width) { painter.drawRect(QRectF(x * unit, 3.5 * unit, width * unit, 9 * unit)); };
    switch (which) {
    case ControlIcon::Play: triangle(4.5, 12.5); break;
    case ControlIcon::Pause:
        bar(4, 3);
        bar(9, 3);
        break;
    case ControlIcon::Stop: painter.drawRect(QRectF(4 * unit, 4 * unit, 8 * unit, 8 * unit)); break;
    case ControlIcon::Next:
        triangle(3.5, 10.5);
        bar(10.5, 2);
        break;
    case ControlIcon::Previous:
        triangle(12.5, 5.5);
        bar(3.5, 2);
        break;
    }
    return pixmap;
}

}  // namespace

QIcon controlIcon(ControlIcon which, const QPalette & palette) {
    QIcon icon;
    for (const int size : {16, 20, 24, 32, 48}) {
        icon.addPixmap(draw_control(which, palette.color(QPalette::Active, QPalette::ButtonText), size), QIcon::Normal);
        icon.addPixmap(draw_control(which, palette.color(QPalette::Disabled, QPalette::ButtonText), size), QIcon::Disabled);
    }
    return icon;
}

QPixmap mascotPixmap(int size) {
    static const QImage mascot(QStringLiteral(":/mascot.png"));
    if (mascot.isNull()) return {};
    return QPixmap::fromImage(mascot.scaled(size, size, Qt::KeepAspectRatio, Qt::SmoothTransformation));
}

QPixmap appIconPixmap(int size) { return draw(size); }

QIcon appIcon() {
    static const QIcon icon = [] {
        QIcon built;
        for (const int size : {16, 20, 24, 32, 40, 48, 64, 128, 256}) built.addPixmap(draw(size));
        return built;
    }();
    return icon;
}

}  // namespace utts::reader
