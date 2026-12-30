// Saving a text as an audio file, WAV or MP3, with the real service.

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
    REQUIRE(data <= static_cast<quint32>(bytes.size() - 44));
    const double seconds = static_cast<double>(data) / 2.0 / rate;
    CHECK(seconds > 3.0);
    CHECK(seconds < 30.0);

    // After the samples, the file says in its own tags and in an XMP packet that a machine made
    // the speech, and which model spoke: two chunks that fill the rest of the file exactly.
    QList<QByteArray> chunks;
    QByteArray info, xmp;
    qsizetype next = 44 + data;
    while (next + 8 <= bytes.size()) {
        const QByteArray name = bytes.mid(next, 4);
        const quint32 size = u32(bytes, next + 4);
        REQUIRE(next + 8 + size <= bytes.size());
        if (name == "LIST") info = bytes.mid(next + 8, size);
        if (name == "_PMX") xmp = bytes.mid(next + 8, size);
        chunks.append(name);
        next += 8 + size + (size & 1);
    }
    CHECK(next == bytes.size());
    CHECK(chunks == QList<QByteArray>{"LIST", "_PMX"});
    CHECK(info.startsWith("INFOICMT"));
    CHECK(info.contains("AI-generated: synthetic speech made by a text-to-speech model ("));
    CHECK(info.contains("Universal Local TTS "));
    CHECK(xmp.contains("Iptc4xmpExt:DigitalSourceType=\"http://cv.iptc.org/newscodes/digitalsourcetype/trainedAlgorithmicMedia\""));

    int peak = 0;
    for (qsizetype at = 44; at + 1 < 44 + static_cast<qsizetype>(data); at += 2) {
        peak = std::max(peak, std::abs(static_cast<int>(qFromLittleEndian<qint16>(bytes.constData() + at))));
    }
    CHECK(peak > 1000);  // speech, not silence
    for (const double fraction : outcome.progress) {
        CHECK(fraction >= 0.0);
        CHECK(fraction <= 1.0);
    }
    MESSAGE("exported " << seconds << " s at " << rate << " Hz, peak " << peak);
}

TEST_CASE("export: a text becomes an MP3 file, an eighth of the size, that says the same") {
    NEEDS_SERVICE();
    const QString folder = desktoptest::temp_dir();
    ReadRequest request;
    request.text = QStringLiteral("This text is saved as audio. It has a second sentence. And a third one, to be sure.");
    QByteArray files[2];
    for (const char * name : {"reading.MP3", "reading.wav"}) {
        const QString path = QDir(folder).filePath(QLatin1String(name));
        Exporter exporter;
        Outcome outcome(exporter);
        exporter.start(request, path);
        REQUIRE(wait_until([&] { return outcome.done; }, kPatience));
        CHECK_MESSAGE(outcome.ok, outcome.message.toStdString());
        QFile file(path);
        REQUIRE(file.open(QIODevice::ReadOnly));
        files[Exporter::isMp3(path) ? 0 : 1] = file.readAll();
    }
    const QByteArray & mp3 = files[0];
    const QByteArray & wav = files[1];
    REQUIRE(wav.size() > 44);
    const quint32 rate = u32(wav, 24);
    const double seconds = static_cast<double>(u32(wav, 40)) / 2.0 / rate;

    // The file opens with an ID3 tag that says a machine made the speech, and which model spoke.
    REQUIRE(mp3.size() > 10);
    CHECK(mp3.left(3) == "ID3");
    const auto tag_byte = [&](qsizetype i) { return static_cast<quint32>(static_cast<quint8>(mp3[i])); };
    const qsizetype tag_size = 10 + ((tag_byte(6) << 21) | (tag_byte(7) << 14) | (tag_byte(8) << 7) | tag_byte(9));
    REQUIRE(tag_size < mp3.size());
    const QByteArray tag = mp3.left(tag_size);
    CHECK(tag.contains("COMM"));
    CHECK(tag.contains("AI-generated: synthetic speech made by a text-to-speech model ("));
    CHECK(tag.contains("http://cv.iptc.org/newscodes/digitalsourcetype/trainedAlgorithmicMedia"));
    CHECK(tag.contains("Universal Local TTS "));

    // After it, MPEG audio frames to the last byte: nothing else to patch.
    qsizetype offset = tag_size;
    int frames = 0;
    int samples_per_frame = 0;
    while (offset + 4 <= mp3.size()) {
        const auto byte = [&](qsizetype i) { return static_cast<quint8>(mp3[offset + i]); };
        REQUIRE_MESSAGE((byte(0) == 0xFF && (byte(1) & 0xE0) == 0xE0), "no MP3 frame at byte " << offset << " of " << mp3.size());
        const int version = (byte(1) >> 3) & 3;  // 3: MPEG-1, 2: MPEG-2, 0: MPEG-2.5
        REQUIRE(((byte(1) >> 1) & 3) == 1);       // Layer III
        static const int kRates[3] = {44100, 48000, 32000};
        static const int kV1[16] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0};
        static const int kV2[16] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0};
        const int kbps = version == 3 ? kV1[byte(2) >> 4] : kV2[byte(2) >> 4];
        const int frame_rate = kRates[(byte(2) >> 2) & 3] / (version == 3 ? 1 : version == 2 ? 2 : 4);
        REQUIRE(kbps > 0);
        CHECK(frame_rate == static_cast<int>(rate));
        CHECK((byte(3) >> 6) == 3);  // mono
        samples_per_frame = version == 3 ? 1152 : 576;
        offset += (version == 3 ? 144 : 72) * kbps * 1000 / frame_rate + ((byte(2) >> 1) & 1);
        ++frames;
    }
    CHECK(offset == mp3.size());
    // The same length of speech as the WAV of the same text, give or take the encoder's padding.
    const double mp3_seconds = static_cast<double>(frames) * samples_per_frame / rate;
    CHECK(mp3_seconds == doctest::Approx(seconds).epsilon(0.05));
    CHECK((mp3.size() - tag_size) * 4 < wav.size());
    MESSAGE("exported " << mp3_seconds << " s as " << mp3.size() << " bytes of MP3; the WAV is " << wav.size() << " bytes");
}

TEST_CASE("export: the file gets the extension of the format that was chosen, unless one was typed") {
    CHECK(Exporter::pathFor(QStringLiteral("C:/music/a"), true) == QLatin1String("C:/music/a.mp3"));
    CHECK(Exporter::pathFor(QStringLiteral("C:/music/a"), false) == QLatin1String("C:/music/a.wav"));
    CHECK(Exporter::pathFor(QStringLiteral("C:/music/a.wav"), true) == QLatin1String("C:/music/a.wav"));
    CHECK(Exporter::pathFor(QStringLiteral("C:/music/a.MP3"), false) == QLatin1String("C:/music/a.MP3"));
    CHECK(Exporter::pathFor(QStringLiteral("C:/music/notes.txt"), true) == QLatin1String("C:/music/notes.txt.mp3"));
    CHECK(Exporter::pathFor(QString(), true).isEmpty());
    CHECK(Exporter::isMp3(QStringLiteral("a.Mp3")));
    CHECK_FALSE(Exporter::isMp3(QStringLiteral("a.mp3.wav")));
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
