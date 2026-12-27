// Saves a text as an audio file, MP3 or WAV by the name of the file, synthesized in the
// background at the service's lowest priority.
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
    // Starts writing `path`: MP3 when it ends in ".mp3", WAV otherwise. finished() follows; a
    // file that was not completed is removed.
    void start(const ReadRequest & request, const QString & path);
    static bool isMp3(const QString & path);
    // The file to write for what a save dialog returned: the name as typed when it ends in
    // ".mp3" or ".wav", and otherwise with the extension of the format chosen in the dialog.
    static QString pathFor(const QString & chosen, bool mp3_chosen);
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
