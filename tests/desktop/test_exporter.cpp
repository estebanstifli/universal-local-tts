// Saving a text as a WAV file, with the real service.

#include <doctest/doctest.h>

#include <QDir>
#include <QFile>
#include <QtEndian>

#include <cstdlib>

#include "exporter.h"
#include "support.h"

using namespace utts::reader;
using desktoptest::wait_until;

namespace {

constexpr int kPatience = 180000;

struct Outcome {
    explicit Outcome(Exporter & exporter) {
        QObject::connect(&exporter, &Exporter::finished, &exporter, [this](bool was_ok, const QString & text) {
            done = true;
            ok = was_ok;
            message = text;
        });
        QObject::connect(&exporter, &Exporter::progress, &exporter, [this](double fraction) { progress.append(fraction); });
    }
    bool done = false;
    bool ok = false;
    QString message;
    QList<double> progress;
};

quint32 u32(const QByteArray & bytes, qsizetype at) { return qFromLittleEndian<quint32>(bytes.constData() + at); }
quint16 u16(const QByteArray & bytes, qsizetype at) { return qFromLittleEndian<quint16>(bytes.constData() + at); }

}  // namespace

TEST_CASE("export: a text becomes a WAV file that any player can open") {
    NEEDS_SERVICE();
    const QString path = QDir(desktoptest::temp_dir()).filePath(QStringLiteral("reading.wav"));
    Exporter exporter;
    Outcome outcome(exporter);
    ReadRequest request;
    request.text = QStringLiteral("This text is saved as audio. It has a second sentence. And a third one, to be sure.");
    exporter.start(request, path);
    CHECK(exporter.running());
    REQUIRE(wait_until([&] { return outcome.done; }, kPatience));
    CHECK_MESSAGE(outcome.ok, outcome.message.toStdString());
    CHECK_FALSE(exporter.running());

    QFile file(path);
    REQUIRE(file.open(QIODevice::ReadOnly));
    const QByteArray bytes = file.readAll();
    REQUIRE(bytes.size() > 44);
    CHECK(bytes.left(4) == "RIFF");
    CHECK(bytes.mid(8, 8) == "WAVEfmt ");
    CHECK(u32(bytes, 4) == static_cast<quint32>(bytes.size() - 8));
    CHECK(u16(bytes, 20) == 1);   // PCM
    CHECK(u16(bytes, 22) == 1);   // mono
    CHECK(u16(bytes, 34) == 16);  // bits
    const quint32 rate = u32(bytes, 24);
    CHECK(rate >= 16000);
    CHECK(bytes.mid(36, 4) == "data");
    const quint32 data = u32(bytes, 40);
    CHECK(data == static_cast<quint32>(bytes.size() - 44));
    const double seconds = static_cast<double>(data) / 2.0 / rate;
    CHECK(seconds > 3.0);
    CHECK(seconds < 30.0);
    int peak = 0;
    for (qsizetype at = 44; at + 1 < bytes.size(); at += 2) {
        peak = std::max(peak, std::abs(static_cast<int>(qFromLittleEndian<qint16>(bytes.constData() + at))));
    }
    CHECK(peak > 1000);  // speech, not silence
    for (const double fraction : outcome.progress) {
        CHECK(fraction >= 0.0);
        CHECK(fraction <= 1.0);
    }
    MESSAGE("exported " << seconds << " s at " << rate << " Hz, peak " << peak);
}

TEST_CASE("export: cancelling leaves no half-written file") {
    NEEDS_SERVICE();
    const QString path = QDir(desktoptest::temp_dir()).filePath(QStringLiteral("cancelled.wav"));
    Exporter exporter;
    Outcome outcome(exporter);
    ReadRequest request;
    for (int i = 0; i < 40; ++i) request.text += QStringLiteral("This sentence is one of many that will not all be saved. ");
    exporter.start(request, path);
    REQUIRE(wait_until([&] { return QFile(path).size() > 44 || outcome.done; }, kPatience));
    REQUIRE_FALSE(outcome.done);
    exporter.cancel();
    REQUIRE(wait_until([&] { return outcome.done; }, kPatience));
    CHECK_FALSE(outcome.ok);
    CHECK_FALSE(outcome.message.isEmpty());
    CHECK_FALSE(QFile::exists(path));
}

TEST_CASE("export: a place that cannot be written to is reported") {
    // The file is opened before the service is asked for anything, so this needs no service.
    const QString path = QDir(desktoptest::temp_dir()).filePath(QStringLiteral("no-such-folder/reading.wav"));
    Exporter exporter;
    Outcome outcome(exporter);
    ReadRequest request;
    request.text = QStringLiteral("Nowhere to put this.");
    exporter.start(request, path);
    REQUIRE(wait_until([&] { return outcome.done; }, kPatience));
    CHECK_FALSE(outcome.ok);
    CHECK_FALSE(outcome.message.isEmpty());
    CHECK_FALSE(QFile::exists(path));
}
