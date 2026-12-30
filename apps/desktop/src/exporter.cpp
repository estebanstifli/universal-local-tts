#include "exporter.h"

#include <QFile>
#include <QMetaObject>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>

#include "utts.hpp"
#include "utts/core/audio/mp3.h"
#include "utts/core/audio/pcm.h"
#include "utts/core/audio/provenance.h"

namespace utts::reader {

Exporter::Exporter(QObject * parent) : QObject(parent) {}

Exporter::~Exporter() {
    cancelled_ = true;
    if (worker_.joinable()) worker_.join();
}

void Exporter::cancel() { cancelled_ = true; }

bool Exporter::isMp3(const QString & path) { return path.endsWith(QLatin1String(".mp3"), Qt::CaseInsensitive); }

QString Exporter::pathFor(const QString & chosen, bool mp3_chosen) {
    if (chosen.isEmpty() || isMp3(chosen) || chosen.endsWith(QLatin1String(".wav"), Qt::CaseInsensitive)) return chosen;
    return chosen + (mp3_chosen ? QStringLiteral(".mp3") : QStringLiteral(".wav"));
}

void Exporter::start(const ReadRequest & request, const QString & path) {
    if (running_) return;
    if (worker_.joinable()) worker_.join();
    running_ = true;
    cancelled_ = false;
    worker_ = std::thread([this, request, path] {
        QString error;
        bool ok = false;
        QFile file(path);
        try {
            const QByteArray text = request.text.toUtf8();
            if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                throw std::runtime_error(file.errorString().toStdString());
            }
            sdk::ConnectOptions connect;
            connect.client_name = "reader-export";
            sdk::Client client(connect);

            sdk::SpeakOptions options;
            options.voice = request.voice.toStdString();
            options.speed = static_cast<float>(request.speed);
            options.priority = UTTS_PRIORITY_BATCH;

            const bool mp3 = isMp3(path);
            std::unique_ptr<audio::Mp3Encoder> encoder;
            std::vector<uint8_t> encoded;
            const auto write = [&](const void * data, std::size_t size) {
                const qint64 bytes = static_cast<qint64>(size);
                if (file.write(static_cast<const char *>(data), bytes) != bytes) {
                    throw std::runtime_error(file.errorString().toStdString());
                }
            };

            // Every file says, in a mark that programs read, that a machine made the speech in
            // it (see provenance.h). The model that spoke is known when the speech is over: a
            // WAV file takes the mark at its end, and an MP3 file leaves room for it at its start.
            audio::SyntheticMark mark;
            mark.software = "Universal Local TTS " UTTS_VERSION_STRING;
            constexpr std::size_t kLongestModelName = 96;
            const std::size_t tag_size = audio::mp3_synthetic_tag(mark).size() + 2 * kLongestModelName + 64;

            AudioFormat format;
            std::uint64_t data_bytes = 0;  // of sound, before any encoding
            sdk::Callbacks callbacks;
            callbacks.on_start = [&](int sample_rate, int channels) {
                format.sample_rate = sample_rate;
                format.channels = channels;
                if (mp3) {
                    encoder = std::make_unique<audio::Mp3Encoder>(sample_rate, channels);
                    const std::vector<uint8_t> tag = audio::mp3_synthetic_tag(mark, tag_size);
                    write(tag.data(), tag.size());
                    return;
                }
                // The sizes are not known yet; the header is written again at the end.
                const std::vector<uint8_t> header = audio::make_wav_header(format, 0);
                write(header.data(), header.size());
            };
            callbacks.on_segment = [&](const sdk::Segment & segment) {
                const double fraction = text.isEmpty() ? 0.0 : static_cast<double>(segment.text_offset) / static_cast<double>(text.size());
                QMetaObject::invokeMethod(this, [this, fraction] { emit progress(fraction); }, Qt::QueuedConnection);
            };
            callbacks.on_audio = [&](const std::int16_t * samples, std::size_t count) {
                if (cancelled_) return false;
                if (encoder) {
                    encoded.clear();
                    encoder->encode(samples, count / static_cast<std::size_t>(std::max(format.channels, 1)), encoded);
                    write(encoded.data(), encoded.size());
                } else {
                    write(samples, count * sizeof(std::int16_t));
                }
                data_bytes += count * sizeof(std::int16_t);
                return true;
            };
            const sdk::Stats stats = client.speak(text.toStdString(), options, callbacks);
            if (stats.cancelled || cancelled_) {
                error = tr("The export was cancelled.");
            } else if (data_bytes == 0) {
                error = tr("The text produced no audio.");
            } else if (encoder) {
                // The frames the encoder was still holding; an MP3 has nothing to rewrite.
                encoded.clear();
                encoder->finish(encoded);
                write(encoded.data(), encoded.size());
                // The tag again, in the room it left, with the model that spoke.
                mark.model = stats.model.substr(0, kLongestModelName);
                const std::vector<uint8_t> tag = audio::mp3_synthetic_tag(mark, tag_size);
                if (!tag.empty() && (!file.seek(0) || file.write(reinterpret_cast<const char *>(tag.data()), static_cast<qint64>(tag.size())) !=
                                                          static_cast<qint64>(tag.size()))) {
                    throw std::runtime_error(file.errorString().toStdString());
                }
                if (!file.flush()) throw std::runtime_error(file.errorString().toStdString());
                ok = true;
            } else if (data_bytes > std::numeric_limits<std::uint32_t>::max() - 65536) {
                error = tr("The audio is too long for a WAV file; save it as MP3.");
            } else {
                mark.model = stats.model;
                const std::vector<uint8_t> chunks = audio::wav_synthetic_chunks(mark);
                write(chunks.data(), chunks.size());
                const std::vector<uint8_t> header =
                    audio::make_wav_header(format, static_cast<std::uint32_t>(data_bytes), static_cast<std::uint32_t>(chunks.size()));
                if (!file.seek(0) ||
                    file.write(reinterpret_cast<const char *>(header.data()), static_cast<qint64>(header.size())) !=
                        static_cast<qint64>(header.size()) ||
                    !file.flush()) {
                    throw std::runtime_error(file.errorString().toStdString());
                }
                ok = true;
            }
        } catch (const std::exception & e) {
            error = QString::fromUtf8(e.what());
        }
        file.close();
        if (!ok) QFile::remove(path);
        QMetaObject::invokeMethod(
            this,
            [this, ok, error] {
                running_ = false;
                emit finished(ok, error);
            },
            Qt::QueuedConnection);
    });
}

}  // namespace utts::reader
