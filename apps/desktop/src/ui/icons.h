// The application's icons. The mascot is a PNG inside the program, a format Qt reads without a
// plugin; the rest is drawn in code.
#pragma once

#include <QIcon>
#include <QPalette>

namespace utts::reader {

QIcon appIcon();
// The same drawing at one size, in pixels.
QPixmap appIconPixmap(int size);
// The mascot, the bubble with a face and headphones, in a square of that many pixels.
QPixmap mascotPixmap(int size);

// The symbols on the reading controls, in the text color of a palette so that they are as
// readable on a dark window as on a light one.
enum class ControlIcon { Previous, Play, Pause, Next, Stop };
QIcon controlIcon(ControlIcon which, const QPalette & palette);

}  // namespace utts::reader
