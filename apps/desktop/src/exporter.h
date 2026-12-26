// Saves a text as a WAV file, synthesized in the background at the service's lowest priority.
#pragma once

#include <QObject>
#include <QString>

#include <atomic>
#include <thread>

#include "reader.h"

namespace utts::reader {

class Exporter : public QObject {
    Q_OBJECT

public:
    explicit Exporter(QObject * parent = nullptr);
    ~Exporter() override;

    bool running() const { return running_; }
    // Starts writing `path`. finished() follows; a file that was not completed is removed.
    void start(const ReadRequest & request, const QString & path);
    void cancel();

signals:
    void progress(double fraction);
    void finished(bool ok, const QString & message);

private:
    bool running_ = false;
    std::atomic<bool> cancelled_{false};
    std::thread worker_;
};

}  // namespace utts::reader
