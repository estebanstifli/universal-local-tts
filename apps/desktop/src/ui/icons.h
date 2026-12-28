// The application's icons, drawn in code so that they need no image files or plugins.
#pragma once

#include <QIcon>
#include <QPalette>

namespace utts::reader {

QIcon appIcon();
// The same drawing at one size, in pixels.
QPixmap appIconPixmap(int size);

// The symbols on the reading controls, in the text color of a palette so that they are as
// readable on a dark window as on a light one.
enum class ControlIcon { Previous, Play, Pause, Next, Stop };
QIcon controlIcon(ControlIcon which, const QPalette & palette);

}  // namespace utts::reader
