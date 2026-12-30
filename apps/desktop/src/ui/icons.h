// The application's icons. The mascot and the pictures of the menus, the toolbar and the buttons
// are PNG files inside the program, a format Qt reads without a plugin; the symbols of the
// floating player are drawn in code.
#pragma once

#include <QIcon>
#include <QPalette>

namespace utts::reader {

QIcon appIcon();
// The same drawing at one size, in pixels.
QPixmap appIconPixmap(int size);
// The mascot, the bubble with a face and headphones, in a square of that many pixels.
QPixmap mascotPixmap(int size);

// The mascot speaking into a microphone: the picture of the window of the recorded voices.
QPixmap mascotAtMicrophonePixmap(int size);

// The pictures of what the program does, drawn in the manner of the mascot: the same blue, cream
// and orange. They carry their own colours and read on a light window as on a dark one.
enum class Picture {
    Open,       // a text file
    Clipboard,
    Selection,  // the text selected in another program
    SaveAudio,
    History,
    Models,
    Voices,     // a microphone: the recorded voices
    Settings,
    Play,
    Pause,
    Stop,
    Record,
    Import,     // a recording somebody has already
    Folder,
    Speaker,    // listening to something
    Trash,
    Artificial, // speech made by a machine
    Consent,    // the permission of who speaks
    Download,
    Done,
};
QIcon pictureIcon(Picture which);
// One of them in a square of that many pixels.
QPixmap picturePixmap(Picture which, int size);

// The symbols on the reading controls, in the text color of a palette so that they are as
// readable on a dark window as on a light one.
enum class ControlIcon { Previous, Play, Pause, Next, Stop };
QIcon controlIcon(ControlIcon which, const QPalette & palette);

}  // namespace utts::reader
