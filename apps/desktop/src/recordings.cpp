#include "recordings.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <span>
#include <stdexcept>

#include "utts.hpp"
#include "utts/audio_out/player.h"
#include "utts/core/audio/pcm.h"
#include "utts/core/error.h"
#include "utts/core/models/voice_store.h"
#include "utts/core/platform/platform.h"

namespace utts::reader {

namespace {

// Under this, at its loudest, a recording holds no voice: a microphone that is off or muted.
constexpr float kSilentPeak = 0.02f;
// A quiet recording is made as loud as this, and by no more than this many times.
constexpr float kWantedPeak = 0.89f;
constexpr float kMostGain = 8.0f;
// The room left before the voice and after it, and how long the sound takes to come in and to
// go out at a cut.
constexpr double kLeadSeconds = 0.15;
constexpr double kTailSeconds = 0.25;
constexpr double kFadeSeconds = 0.005;

int magnitude(std::int16_t sample) { return std::abs(static_cast<int>(sample)); }

QJsonObject object_of(const std::string & text) { return QJsonDocument::fromJson(QByteArray::fromStdString(text)).object(); }

std::filesystem::path path_of(const QString & path) { return platform::path_from_utf8(path.toStdString()); }

}  // namespace

// ---- Sound ------------------------------------------------------------------------------------

ClipCheck examineClip(const Clip & clip) {
    ClipCheck check;
    if (clip.empty() || clip.sample_rate <= 0) {
        check.problem = ClipCheck::Problem::Silent;
        return check;
    }
    const std::vector<std::int16_t> & samples = clip.samples;
    size_t loud = 0;
    for (const std::int16_t sample : samples) {
        if (magnitude(sample) >= 32700) ++loud;
    }
    // More than a sample in a thousand at the limit is a voice the microphone could not hold.
    check.clipped = loud * 1000 > samples.size();

    // A breath of room before the voice and after it; the rest of the silence says nothing of it.
    const int audible = static_cast<int>(kSilentPeak / 2 * 32768.0f);
    size_t first = 0;
    while (first < samples.size() && magnitude(samples[first]) <= audible) ++first;
    if (first == samples.size()) {
        check.problem = ClipCheck::Problem::Silent;
        return check;
    }
    size_t last = samples.size() - 1;
    while (last > first && magnitude(samples[last]) <= audible) --last;
    const auto count = [&clip](double seconds) { return static_cast<size_t>(seconds * clip.sample_rate); };
    check.voice.begin = first - std::min(first, count(kLeadSeconds));
    check.voice.end = std::min(samples.size(), last + 1 + count(kTailSeconds));
    if (check.voice.size() > count(kLongestVoiceSeconds)) {
        check.voice.end = check.voice.begin + count(kLongestVoiceSeconds);
        check.shortened = true;
    }
    int peak = 0;
    for (size_t i = check.voice.begin; i < check.voice.end; ++i) peak = std::max(peak, magnitude(samples[i]));
    if (static_cast<float>(peak) / 32768.0f < kSilentPeak) {
        check.problem = ClipCheck::Problem::Silent;
    } else if (static_cast<double>(check.voice.size()) / clip.sample_rate < kShortestVoiceSeconds) {
        check.problem = ClipCheck::Problem::TooShort;
    }
    return check;
}

Clip cutClip(const Clip & clip, ClipRange range) {
    Clip cut;
    cut.sample_rate = clip.sample_rate;
    range.end = std::min(range.end, clip.samples.size());
    if (range.size() == 0 || clip.sample_rate <= 0) return cut;
    cut.samples.assign(clip.samples.begin() + static_cast<std::ptrdiff_t>(range.begin),
                       clip.samples.begin() + static_cast<std::ptrdiff_t>(range.end));
    int peak = 0;
    for (const std::int16_t sample : cut.samples) peak = std::max(peak, magnitude(sample));
    const float level = static_cast<float>(peak) / 32768.0f;
    const float gain = level > 0.0f && level < kWantedPeak * 0.8f ? std::min(kWantedPeak / level, kMostGain) : 1.0f;
    const size_t fade = std::min(static_cast<size_t>(kFadeSeconds * clip.sample_rate), cut.samples.size() / 2);
    for (size_t i = 0; i < cut.samples.size(); ++i) {
        float factor = gain;
        if (i < fade) factor *= static_cast<float>(i) / static_cast<float>(fade);
        const size_t left = cut.samples.size() - 1 - i;
        if (left < fade) factor *= static_cast<float>(left) / static_cast<float>(fade);
        if (factor == 1.0f) continue;
        cut.samples[i] = static_cast<std::int16_t>(std::clamp(std::lround(static_cast<float>(cut.samples[i]) * factor), -32767L, 32767L));
    }
    return cut;
}

ClipCheck tidyClip(Clip & clip) {
    const ClipCheck check = examineClip(clip);
    if (check.problem != ClipCheck::Problem::Silent) clip = cutClip(clip, check.voice);
    return check;
}

Clip loadClip(const QString & path) {
    audio::WavAudio wav;
    try {
        wav = audio::read_wav_file(path_of(path), 600.0);
    } catch (const Error & e) {
        if (e.code() == ErrorCode::IoError) {
            throw std::runtime_error(Recordings::tr("The file could not be opened.").toStdString());
        }
        throw std::runtime_error(
            Recordings::tr("This is not a recording the program can read. It reads WAV files that are not compressed, "
                           "of ten minutes at most; an audio editor saves any other recording as one.")
                .toStdString());
    }
    const std::vector<float> mono = wav.channels > 1 ? audio::downmix_to_mono(wav.samples, wav.channels) : std::move(wav.samples);
    Clip clip;
    clip.sample_rate = wav.sample_rate;
    audio::float_to_s16(mono, clip.samples);
    return clip;
}

QString recordingId(const QString & name) {
    QString id;
    bool gap = false;
    for (const QChar original : name.trimmed()) {
        QChar c = original;
        // A Latin letter with an accent is filed under the letter: "José" is "jose".
        if (c.unicode() < 0x250 && c.decompositionTag() == QChar::Canonical && !c.decomposition().isEmpty()) {
            c = c.decomposition().at(0);
        }
        if (c.isLetterOrNumber()) {
            if (gap && !id.isEmpty()) id += QLatin1Char('-');
            gap = false;
            id += c.toLower();
        } else {
            gap = true;
        }
    }
    return id.isEmpty() ? QStringLiteral("voice") : id;
}

QString recordingScript(const QString & language) {
    static const struct {
        const char * prefix;
        const char * text;
    } kScripts[] = {
        {"es", "Hola, esta es mi voz. Hoy hace una tarde tranquila y voy a leer unas frases despacio y con claridad. "
               "Me gusta pasear por el parque, escuchar m\u00fasica y charlar con mis amigos. \u00bfQu\u00e9 te parece si empezamos ya?"},
        {"fr", "Bonjour, voici ma voix. C'est un apr\u00e8s-midi tranquille et je vais lire quelques phrases lentement et clairement. "
               "J'aime me promener dans le parc, \u00e9couter de la musique et discuter avec mes amis. Et si on commen\u00e7ait maintenant ?"},
        {"de", "Hallo, das ist meine Stimme. Es ist ein ruhiger Nachmittag, und ich lese ein paar S\u00e4tze langsam und deutlich vor. "
               "Ich gehe gern im Park spazieren, h\u00f6re Musik und unterhalte mich mit Freunden. Wollen wir jetzt anfangen?"},
        {"it", "Ciao, questa \u00e8 la mia voce. \u00c8 un pomeriggio tranquillo e legger\u00f2 alcune frasi lentamente e con chiarezza. "
               "Mi piace passeggiare nel parco, ascoltare musica e chiacchierare con gli amici. Che ne dici se cominciamo adesso?"},
        {"pt", "Ol\u00e1, esta \u00e9 a minha voz. Est\u00e1 uma tarde tranquila e vou ler algumas frases devagar e com clareza. "
               "Gosto de passear no parque, ouvir m\u00fasica e conversar com os meus amigos. Que tal come\u00e7armos agora?"},
    };
    for (const auto & script : kScripts) {
        if (language.startsWith(QLatin1String(script.prefix), Qt::CaseInsensitive)) return QString::fromUtf8(script.text);
    }
    return QStringLiteral("Hello, this is my voice. It is a quiet afternoon, and I am going to read a few sentences slowly and clearly. "
                          "I like walking in the park, listening to music and talking with my friends. Shall we begin now?");
}

// ---- The recordings ---------------------------------------------------------------------------

Recordings::Recordings(QObject * parent) : QObject(parent) {}

Recordings::~Recordings() {
    waiting_.clear();
    if (worker_.joinable()) worker_.join();
}

void Recordings::refresh() {
    // One question waiting is enough: its answer is as fresh as that of a second one.
    for (const Task & task : waiting_) {
        if (!task.change) return;
    }
    post(Task{});
}

void Recordings::add(const NewRecording & recording) {
    const QString id = recordingId(recording.name);
    const QString consent = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    post(Task{[recording, id, consent](const QString & folder) {
                  NewVoice voice;
                  voice.id = id.toStdString();
                  voice.name = recording.name.trimmed().toStdString();
                  voice.language = recording.language.toStdString();
                  voice.gender = recording.gender.toStdString();
                  voice.text = recording.text.simplified().toStdString();
                  voice.consent = consent.toStdString();
                  add_voice(path_of(folder), voice, recording.clip.sample_rate, 1, recording.clip.samples);
              },
              id});
}

void Recordings::remove(const QString & id) {
    post(Task{[id](const QString & folder) { remove_voice(path_of(folder), id.toStdString()); }, QString()});
}

void Recordings::post(Task task) {
    waiting_.push_back(std::move(task));
    startNext();
}

void Recordings::startNext() {
    if (busy_ || waiting_.empty()) return;
    Task task = std::move(waiting_.front());
    waiting_.pop_front();
    busy_ = true;
    if (worker_.joinable()) worker_.join();
    worker_ = std::thread([this, task = std::move(task)] {
        QList<RecordingInfo> recordings;
        QStringList cloning;
        QString folder;
        QString error;
        bool wrote = false;
        try {
            sdk::ConnectOptions options;
            options.client_name = "reader";
            sdk::Client client(options);
            folder = QDir::toNativeSeparators(object_of(client.call("recordings")).value(QLatin1String("folder")).toString());
            if (task.change) {
                if (folder.isEmpty()) throw std::runtime_error(tr("the speech service did not say where recordings are kept").toStdString());
                task.change(folder);
                wrote = true;
            }
            // The service reads its folders again: what was just written, or what somebody put
            // there by hand.
            client.call("refresh");
            for (const QJsonValue & value : object_of(client.call("recordings")).value(QLatin1String("recordings")).toArray()) {
                const QJsonObject object = value.toObject();
                RecordingInfo info;
                info.id = object.value(QLatin1String("id")).toString();
                info.name = object.value(QLatin1String("name")).toString();
                info.language = object.value(QLatin1String("language")).toString();
                info.gender = object.value(QLatin1String("gender")).toString();
                info.has_text = object.value(QLatin1String("has_text")).toBool();
                info.shipped = object.value(QLatin1String("shipped")).toBool();
                recordings.append(info);
            }
            // Which installed models speak with a recording: what the service found when it
            // tried them, and the word of the catalog for the ones it has not tried.
            QHash<QString, QString> names;
            for (const QJsonValue & value : object_of(client.call("models")).value(QLatin1String("models")).toArray()) {
                const QJsonObject model = value.toObject();
                if (!model.value(QLatin1String("installed")).toBool()) continue;
                const QString model_id = model.value(QLatin1String("id")).toString();
                names.insert(model_id, model.value(QLatin1String("name")).toString(model_id));
                const QJsonObject found = model.value(QLatin1String("preparation")).toObject();
                const QString state = found.value(QLatin1String("state")).toString();
                const bool clones = state == QLatin1String("ready")
                                        ? found.value(QLatin1String("recorded_voices")).toBool()
                                        : state != QLatin1String("failed") &&
                                              model.value(QLatin1String("capabilities")).toObject().value(QLatin1String("voice_cloning")).toBool();
                if (clones) cloning.append(names.value(model_id));
            }
            // And the voices those models made of the recordings. A model that speaks several
            // languages lists a recording once for each, as "es-ana".
            for (const QJsonValue & value : object_of(client.call("voices")).value(QLatin1String("voices")).toArray()) {
                const QJsonObject voice = value.toObject();
                if (!voice.value(QLatin1String("recorded")).toBool() || !voice.value(QLatin1String("installed")).toBool()) continue;
                const QString id = voice.value(QLatin1String("id")).toString();
                const QString language = voice.value(QLatin1String("language")).toString();
                for (RecordingInfo & info : recordings) {
                    if (id != info.id && id != language + QLatin1Char('-') + info.id) continue;
                    const QString model = voice.value(QLatin1String("model")).toString();
                    info.voices.append(RecordedVoice{id, model, names.value(model, model), language});
                    break;
                }
            }
        } catch (const std::exception & e) {
            error = QString::fromUtf8(e.what());
        }
        // The user's own first, then the ones that came with the program; by name in each.
        std::sort(recordings.begin(), recordings.end(), [](const RecordingInfo & a, const RecordingInfo & b) {
            if (a.shipped != b.shipped) return !a.shipped;
            return a.name.localeAwareCompare(b.name) < 0;
        });
        QMetaObject::invokeMethod(
            this,
            [this, recordings, cloning, folder, error, written = wrote, new_id = task.added,
             asked_to_change = static_cast<bool>(task.change)] {
                busy_ = false;
                if (!error.isEmpty()) {
                    emit failed(asked_to_change && !written ? tr("The voice was not saved: %1").arg(error) : error);
                    // What is in the folder may have changed all the same.
                    if (written) refresh();
                } else {
                    recordings_ = recordings;
                    cloning_models_ = cloning;
                    folder_ = folder;
                    loaded_ = true;
                    emit changed();
                    if (!new_id.isEmpty() && find(new_id)) emit added(new_id);
                }
                startNext();
            },
            Qt::QueuedConnection);
    });
}

const RecordingInfo * Recordings::find(const QString & id) const {
    for (const RecordingInfo & recording : recordings_) {
        if (recording.id == id) return &recording;
    }
    return nullptr;
}

QString Recordings::soundFile(const QString & id) const {
    const RecordingInfo * const recording = find(id);
    if (!recording) return {};
    // The ones that came with the program are next to it, where the service looks for them.
    const QString folder = recording->shipped ? QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("voices")) : folder_;
    const QString file = QDir(folder).filePath(id + QStringLiteral(".wav"));
    return QFileInfo::exists(file) ? file : QString();
}

const RecordedVoice * Recordings::voiceFor(const QString & id) const {
    const RecordingInfo * const recording = find(id);
    if (!recording || recording->voices.isEmpty()) return nullptr;
    const QString primary = recording->language.section(QLatin1Char('-'), 0, 0);
    const RecordedVoice * best = &recording->voices.first();
    int best_points = -1;
    for (const RecordedVoice & voice : recording->voices) {
        int points = 0;
        if (!recording->language.isEmpty() && voice.language.compare(recording->language, Qt::CaseInsensitive) == 0) points = 2;
        else if (!primary.isEmpty() && voice.language.section(QLatin1Char('-'), 0, 0).compare(primary, Qt::CaseInsensitive) == 0) points = 1;
        if (points > best_points) {
            best = &voice;
            best_points = points;
        }
    }
    return best;
}

// ---- Listening --------------------------------------------------------------------------------

ClipPlayer::ClipPlayer(QObject * parent) : QObject(parent), player_(std::make_unique<audio_out::Player>()) {}

ClipPlayer::~ClipPlayer() {
    {
        std::lock_guard lock(mutex_);
        cancelled_ = true;
    }
    player_->stop();
    if (worker_.joinable()) worker_.join();
}

void ClipPlayer::play(const Clip & clip) {
    stop();
    if (clip.empty() || clip.sample_rate <= 0) return;
    const unsigned run = ++run_;
    {
        std::lock_guard lock(mutex_);
        cancelled_ = false;
    }
    rate_ = clip.sample_rate;
    opened_ = false;
    playing_ = true;
    emit playingChanged(true);
    worker_ = std::thread([this, clip, run] {
        QString error;
        try {
            {
                // Either stop() came first and nothing is opened, or the device is open before
                // stop() silences it.
                std::lock_guard lock(mutex_);
                if (cancelled_) throw std::runtime_error(std::string());
                player_->open(clip.sample_rate, 1, 2000);
                opened_ = true;
            }
            if (player_->write(clip.samples.data(), clip.samples.size())) player_->drain();
        } catch (const std::exception & e) {
            error = QString::fromUtf8(e.what());
        }
        player_->close();
        QMetaObject::invokeMethod(
            this,
            [this, run, error] {
                if (run != run_ || !playing_) return;  // stop() said so already
                playing_ = false;
                if (!error.isEmpty()) emit failed(error);
                emit playingChanged(false);
            },
            Qt::QueuedConnection);
    });
}

double ClipPlayer::position() const {
    // What the device was handed, which is a moment ahead of what is heard.
    return playing_ && opened_ && rate_ > 0 ? static_cast<double>(player_->played_frames()) / rate_ : 0.0;
}

void ClipPlayer::stop() {
    if (worker_.joinable()) {
        {
            std::lock_guard lock(mutex_);
            cancelled_ = true;
        }
        player_->stop();
        worker_.join();
    }
    if (!playing_) return;
    playing_ = false;
    emit playingChanged(false);
}

}  // namespace utts::reader
