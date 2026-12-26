#include "exporter.h"

#include <QFile>
#include <QMetaObject>

#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

#include "utts.hpp"
#include "utts/core/audio/pcm.h"

namespace utts::reader {

Exporter::Exporter(QObject * parent) : QObject(parent) {}

Exporter::~Exporter() {
    cancelled_ = true;
    if (worker_.joinable()) worker_.join();
}

void Exporter::cancel() { cancelled_ = true; }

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

            AudioFormat format;
            std::uint64_t data_bytes = 0;
            sdk::Callbacks callbacks;
            callbacks.on_start = [&](int sample_rate, int channels) {
                format.sample_rate = sample_rate;
                format.channels = channels;
                // The sizes are not known yet; the header is written again at the end.
                const std::vector<uint8_t> header = audio::make_wav_header(format, 0);
                file.write(reinterpret_cast<const char *>(header.data()), static_cast<qint64>(header.size()));
            };
            callbacks.on_segment = [&](const sdk::Segment & segment) {
                const double fraction = text.isEmpty() ? 0.0 : static_cast<double>(segment.text_offset) / static_cast<double>(text.size());
                QMetaObject::invokeMethod(this, [this, fraction] { emit progress(fraction); }, Qt::QueuedConnection);
            };
            callbacks.on_audio = [&](const std::int16_t * samples, std::size_t count) {
                if (cancelled_) return false;
                const qint64 bytes = static_cast<qint64>(count * sizeof(std::int16_t));
                if (file.write(reinterpret_cast<const char *>(samples), bytes) != bytes) {
                    throw std::runtime_error(file.errorString().toStdString());
                }
                data_bytes += static_cast<std::uint64_t>(bytes);
                return true;
            };
            const sdk::Stats stats = client.speak(text.toStdString(), options, callbacks);
            if (stats.cancelled || cancelled_) {
                error = tr("The export was cancelled.");
            } else if (data_bytes == 0) {
                error = tr("The text produced no audio.");
            } else if (data_bytes > std::numeric_limits<std::uint32_t>::max() - 64) {
                error = tr("The audio is too long for a WAV file.");
            } else {
                const std::vector<uint8_t> header = audio::make_wav_header(format, static_cast<std::uint32_t>(data_bytes));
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
