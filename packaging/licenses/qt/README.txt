Qt
==

The reader, utts-reader.exe, uses the Qt libraries (https://www.qt.io): Qt6Core.dll,
Qt6Gui.dll, Qt6Widgets.dll and Qt6Sql.dll, and the plugins platforms\qwindows.dll and
sqldrivers\qsqlite.dll. No other program of this package uses Qt.

They are the libraries of Qt 6.8.3 as published by the Qt Project, unmodified, and they are
used under the GNU Lesser General Public License, version 3 (LGPL-3.0.txt, next to this file;
the GNU General Public License, version 3, which it refers to, is in licenses\espeak-ng\COPYING).

The libraries are separate files that the reader loads when it starts. You may replace them
with your own build of a compatible Qt 6.8 by putting its files in their place in the folder
the program is installed in.

The source code of Qt 6.8.3 is at
  https://download.qt.io/official_releases/qt/6.8/6.8.3/
and the source code of the reader is at
  https://github.com/estebanstifli/universal-local-tts

The qsqlite plugin contains SQLite, which is in the public domain (https://www.sqlite.org).
