// The recorded voices: the recordings that the models which clone a voice speak with. The
// service lists them and says where the user's own are kept; adding one and deleting one is
// writing and removing files in that folder, after which the service is told to look again.
#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace utts::audio_out {
class Player;
}

namespace utts::reader {

// A voice of an installed model that is the voice of a recording.
struct RecordedVoice {
    QString id;        // what to ask the service for: "es-ana"
    QString model;
    QString model_name;  // as the catalog calls the model
    QString language;    // the language it speaks in that voice, BCP 47
};

struct RecordingInfo {
    QString id;        // the name of its files
    QString name;
    QString language;  // BCP 47 of what is said in it; empty when not known
    QString gender;    // "female", "male" or ""
    bool has_text = false;  // what is said in it was written down
    bool shipped = false;   // it came with the program
    QList<RecordedVoice> voices;  // the installed models that speak with it, one voice a language
};

// Sound as the program keeps a recording: 16-bit, one channel.
struct Clip {
    std::vector<std::int16_t> samples;
    int sample_rate = 0;
    double seconds() const { return sample_rate > 0 ? static_cast<double>(samples.size()) / sample_rate : 0.0; }
    bool empty() const { return samples.empty(); }
};

// A recording to add.
struct NewRecording {
    QString name;
    QString language;
    QString gender;
    QString text;  // what is said in it; may be empty
    Clip clip;
};

// A part of a clip, in samples: from `begin` up to `end`, which is not in it.
struct ClipRange {
    size_t begin = 0;
    size_t end = 0;
    size_t size() const { return end > begin ? end - begin : 0; }
    bool operator==(const ClipRange &) const = default;
};

// What a recording that was just made, or read from a file, is like.
struct ClipCheck {
    enum class Problem { None, Silent, TooShort };
    Problem problem = Problem::None;
    bool clipped = false;    // it was too loud for the microphone: parts of it are distorted
    bool shortened = false;  // it was longer than a voice is copied from, and its end was left out
    // Where the voice is, with a breath of room before and after it, and no longer than a voice
    // is copied from: the part to keep, unless the person chooses another.
    ClipRange voice;
};

// Looks at a recording and changes nothing: whether a voice can be heard in it, and where.
ClipCheck examineClip(const Clip & clip);

// The part of a recording that is kept: those samples, the sound brought in and out over a few
// thousandths of a second so that a cut in the middle of a noise does not click, and a quiet
// voice made louder.
Clip cutClip(const Clip & clip, ClipRange range);

// Both: makes a recording fit to copy a voice from, keeping the part examineClip() found. Says
// what is wrong with it when it is no use, and leaves a silent one as it was.
ClipCheck tidyClip(Clip & clip);

// Reads a WAV file as a clip: any number of channels becomes one. Throws std::runtime_error
// with words for the person when the file cannot be used.
Clip loadClip(const QString & path);

// The name of the files of a voice called `name`: its letters and digits in lower case, without
// accents, and "-" for anything else. "voice" when nothing of the name is left.
QString recordingId(const QString & name);

// The script a person reads aloud to record their voice, in a language: some ten seconds of
// ordinary sentences. English for a language that has none here.
QString recordingScript(const QString & language);

class Recordings : public QObject {
    Q_OBJECT

public:
    explicit Recordings(QObject * parent = nullptr);
    ~Recordings() override;

    // Asks the service again. changed() follows, or failed().
    void refresh();
    // Writes the recording into the user's folder and has the service read the folder again.
    // `consent` is the moment the person said the voice was theirs to copy. added() and
    // changed() follow, or failed().
    void add(const NewRecording & recording);
    // Deletes one of the user's recordings. changed() follows, or failed().
    void remove(const QString & id);

    bool loaded() const { return loaded_; }
    bool busy() const { return busy_; }
    const QList<RecordingInfo> & recordings() const { return recordings_; }
    const RecordingInfo * find(const QString & id) const;
    // Where the user's recordings are kept.
    const QString & folder() const { return folder_; }
    // The file of a recording's sound, for listening to it; empty when it is not known.
    QString soundFile(const QString & id) const;
    // The installed models that speak with the voice of a recording.
    const QStringList & cloningModels() const { return cloning_models_; }
    // The voice of `recording` to read with: in the language of the recording when a model
    // offers that, in any language otherwise. Nothing when no installed model speaks with it.
    const RecordedVoice * voiceFor(const QString & recording) const;

signals:
    void changed();
    // A recording was written and the service knows of it.
    void added(const QString & id);
    void failed(const QString & message);

private:
    // What is done to the folder before the service is asked; empty to only ask.
    using Change = std::function<void(const QString & folder)>;
    struct Task {
        Change change;
        QString added;  // the recording the change adds
    };
    void post(Task task);
    void startNext();

    QList<RecordingInfo> recordings_;
    QStringList cloning_models_;
    QString folder_;
    QString shipped_folder_;
    bool loaded_ = false;
    bool busy_ = false;
    std::deque<Task> waiting_;
    std::thread worker_;
};

// Plays a clip on the default output device, so that a recording can be heard before it is kept.
class ClipPlayer : public QObject {
    Q_OBJECT

public:
    explicit ClipPlayer(QObject * parent = nullptr);
    ~ClipPlayer() override;

    void play(const Clip & clip);
    void stop();
    bool playing() const { return playing_; }
    // How far into the clip the sound is, in seconds; 0 when nothing plays.
    double position() const;

signals:
    // Playing began, or ended: by itself, by stop(), or because no device could be opened.
    void playingChanged(bool playing);
    void failed(const QString & message);

private:
    std::unique_ptr<audio_out::Player> player_;
    std::thread worker_;
    bool playing_ = false;
    int rate_ = 0;           // of the clip being played
    std::atomic<bool> opened_{false};  // the device of this play() is open, and counts from nothing
    unsigned run_ = 0;       // which play() the worker belongs to
    std::mutex mutex_;
    bool cancelled_ = false;  // under mutex_: stop() came before the device was opened
};

}  // namespace utts::reader
