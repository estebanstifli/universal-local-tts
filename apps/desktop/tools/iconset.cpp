// Writes the application's icon, the one the program draws for its windows, as the set of
// pictures that macOS makes an application icon from (iconutil -c icns <folder>.iconset).
//
//   utts-reader-iconset <folder>.iconset
#include <QDir>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>

#include <cstdio>

#include "ui/icons.h"

int main(int argc, char ** argv) {
    QGuiApplication application(argc, argv);
    if (argc != 2) {
        std::fprintf(stderr, "usage: utts-reader-iconset <folder>.iconset\n");
        return 2;
    }
    const QDir folder(QString::fromLocal8Bit(argv[1]));
    if (!QDir().mkpath(folder.path())) return 1;
    struct Entry {
        const char * name;
        int pixels;
    };
    const Entry entries[] = {{"icon_16x16.png", 16},      {"icon_16x16@2x.png", 32},    {"icon_32x32.png", 32},   {"icon_32x32@2x.png", 64},
                             {"icon_128x128.png", 128},   {"icon_128x128@2x.png", 256}, {"icon_256x256.png", 256}, {"icon_256x256@2x.png", 512},
                             {"icon_512x512.png", 512},   {"icon_512x512@2x.png", 1024}};
    for (const Entry & entry : entries) {
        // The icons of a Mac leave a margin around the drawing: about a tenth of the picture
        // on every side.
        QImage picture(entry.pixels, entry.pixels, QImage::Format_ARGB32_Premultiplied);
        picture.fill(Qt::transparent);
        const int inner = qMax(1, entry.pixels * 8 / 10);
        QPainter painter(&picture);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawPixmap((entry.pixels - inner) / 2, (entry.pixels - inner) / 2, utts::reader::appIconPixmap(inner));
        painter.end();
        if (!picture.save(folder.filePath(QString::fromLatin1(entry.name)), "PNG")) {
            std::fprintf(stderr, "cannot write %s\n", entry.name);
            return 1;
        }
    }
    return 0;
}
