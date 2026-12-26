// The reader against the real service and a real model. The audio goes to a device that plays
// at the pace of a sound card and makes no sound, so what is checked is what a listener would
// get: which sentence is being heard, and when.

#include <doctest/doctest.h>

#include <QElapsedTimer>
#include <QList>
#include <QPair>

#include <chrono>
#include <string>

#include "reader.h"
#include "support.h"
#include "utts.hpp"

using namespace utts::reader;
using desktoptest::wait_until;

namespace {

constexpr int kPatience = 180000;  // a cold model on a slow machine

// Everything a reader says about itself, in order.
struct Recorder {
    explicit Recorder(Reader & reader) {
        QObject::connect(&reader, &Reader::stateChanged, &reader, [this](Reader::State state) { states.append(state); });
        QObject::connect(&reader, &Reader::started, &reader, [this](const ReadRequest &) { ++started; });
        QObject::connect(&reader, &Reader::sentenceChanged, &reader, [this, &reader](qsizetype offset, qsizetype length) {
            sentences.append(reader.request().text.mid(offset, length));
            offsets.append(offset);
        });
        QObject::connect(&reader, &Reader::finished, &reader, [this](bool was_completed) {
            ++finished;
            completed = was_completed;
        });
        QObject::connect(&reader, &Reader::failed, &reader, [this](const QString & message) { failure = message; });
    }
    bool ended() const { return finished > 0 || !failure.isEmpty(); }

    QList<Reader::State> states;
    QStringList sentences;
    QList<qsizetype> offsets;
    int started = 0;
    int finished = 0;
    bool completed = false;
    QString failure;
};

ReadRequest request(const QString & text) {
    ReadRequest result;
    result.text = text;
    result.source = QStringLiteral("test");
    return result;
}

const QString kOne = QStringLiteral("The first sentence opens the reading.");
const QString kTwo = QStringLiteral("The second sentence follows it closely.");
const QString kThree = QStringLiteral("A third sentence keeps the voice busy.");
const QString kFour = QStringLiteral("The fourth sentence is nearly the last.");
const QString kFive = QStringLiteral("And the fifth sentence ends the text.");

QString five() { return QStringList{kOne, kTwo, kThree, kFour, kFive}.join(QLatin1Char(' ')); }

}  // namespace

TEST_CASE("reader: a text is read to its end, and each sentence is reported as it is heard") {
    NEEDS_SERVICE();
    Reader reader;
    Recorder record(reader);
    const QString text = QStringList{kOne, kTwo, kThree}.join(QStringLiteral("  "));
    CHECK(reader.state() == Reader::State::Idle);
    CHECK_FALSE(reader.active());

    QElapsedTimer clock;
    reader.read(request(text));
    CHECK(reader.state() == Reader::State::Starting);
    CHECK(reader.active());
    REQUIRE(wait_until([&] { return reader.state() == Reader::State::Speaking; }, kPatience));
    clock.start();
    REQUIRE(wait_until([&] { return record.ended(); }, kPatience));
    const qint64 heard_ms = clock.elapsed();

    CHECK(record.failure.toStdString() == "");
    CHECK(record.started == 1);
    CHECK(record.finished == 1);
    CHECK(record.completed);
    CHECK(reader.state() == Reader::State::Idle);
    CHECK(record.states == QList<Reader::State>{Reader::State::Starting, Reader::State::Speaking, Reader::State::Idle});
    CHECK(record.sentences == QStringList{kOne, kTwo, kThree});
    CHECK(reader.currentSentence() == kThree);
    CHECK(reader.progress() > 0.5);
    // Three sentences take seconds to say: the reading ended when the audio had been played,
    // not when it had been synthesized.
    CHECK(heard_ms > 3000);
    MESSAGE("three sentences were heard in " << heard_ms << " ms");
}

TEST_CASE("reader: positions are counted as the text box counts them, whatever the alphabet") {
    NEEDS_SERVICE();
    Reader reader;
    Recorder record(reader);
    // Characters of one, two, three and four bytes before the second sentence.
    const QString first = QString::fromUtf8("The caf\xC3\xA9 costs 3\xE2\x82\xAC and plays music \xF0\x9F\x8E\xA7 all day.");
    const QString second = QStringLiteral("This sentence must be found in its place.");
    reader.read(request(first + QLatin1Char('\n') + second));
    REQUIRE(wait_until([&] { return record.ended(); }, kPatience));
    CHECK(record.failure.toStdString() == "");
    CHECK(record.completed);
    CHECK(record.sentences == QStringList{first, second});
}

TEST_CASE("reader: pausing holds the reading where it is, and resuming goes on from there") {
    NEEDS_SERVICE();
    Reader reader;
    Recorder record(reader);
    reader.read(request(five()));
    REQUIRE(wait_until([&] { return !record.sentences.isEmpty(); }, kPatience));

    reader.pause();
    CHECK(reader.state() == Reader::State::Paused);
    desktoptest::wait(300);  // a change of sentence that was already on its way
    const qsizetype heard = record.sentences.size();
    desktoptest::wait(4000);  // longer than any of these sentences
    CHECK(record.sentences.size() == heard);
    CHECK(record.finished == 0);
    CHECK(reader.state() == Reader::State::Paused);

    reader.togglePause();
    CHECK(reader.state() == Reader::State::Speaking);
    REQUIRE(wait_until([&] { return record.ended(); }, kPatience));
    CHECK(record.completed);
    CHECK(record.sentences == QStringList{kOne, kTwo, kThree, kFour, kFive});
}

TEST_CASE("reader: stopping silences it at once and leaves the service free for the next text") {
    NEEDS_SERVICE();
    Reader reader;
    Recorder record(reader);
    QString longer;
    for (int i = 0; i < 12; ++i) longer += five() + QLatin1Char(' ');
    reader.read(request(longer));
    REQUIRE(wait_until([&] { return !record.sentences.isEmpty(); }, kPatience));

    reader.stop();
    CHECK(reader.state() == Reader::State::Idle);
    CHECK(record.finished == 1);
    CHECK_FALSE(record.completed);
    const qsizetype heard = record.sentences.size();
    desktoptest::wait(1500);
    CHECK(record.sentences.size() == heard);
    CHECK(record.finished == 1);
    reader.stop();  // nothing to stop: nothing happens
    CHECK(record.finished == 1);

    // The service is not still busy with the sixty sentences that were cancelled.
    QElapsedTimer clock;
    clock.start();
    reader.read(request(kOne));
    REQUIRE(wait_until([&] { return record.finished == 2 || !record.failure.isEmpty(); }, kPatience));
    CHECK(record.completed);
    CHECK(record.sentences.last() == kOne);
    MESSAGE("a new text after a stop was read to its end in " << clock.elapsed() << " ms");
}

TEST_CASE("reader: a change of speed takes effect from the sentence being heard") {
    NEEDS_SERVICE();
    Reader reader;
    Recorder record(reader);
    reader.read(request(five()));
    REQUIRE(wait_until([&] { return record.sentences.size() >= 2; }, kPatience));
    const QString heard = record.sentences.last();
    const qsizetype before = record.sentences.size();

    reader.setSpeed(1.8);
    CHECK(reader.request().speed == doctest::Approx(1.8));
    CHECK(reader.state() == Reader::State::Starting);
    REQUIRE(wait_until([&] { return record.sentences.size() > before; }, kPatience));
    // The sentence that was interrupted is said again from its start, not skipped.
    CHECK(record.sentences.at(before) == heard);
    REQUIRE(wait_until([&] { return record.ended(); }, kPatience));
    CHECK(record.completed);
    CHECK(record.started == 1);   // the same text all along
    CHECK(record.finished == 1);  // and one ending
    CHECK(record.sentences.last() == kFive);
    // Nothing before the interrupted sentence was read a second time.
    CHECK(record.sentences.count(kOne) == 1);
}

TEST_CASE("reader: next and previous sentence move through the text") {
    NEEDS_SERVICE();
    Reader reader;
    Recorder record(reader);
    reader.read(request(five()));
    REQUIRE(wait_until([&] { return record.sentences.size() == 1; }, kPatience));
    CHECK(record.sentences.last() == kOne);

    reader.nextSentence();
    REQUIRE(wait_until([&] { return record.sentences.size() == 2; }, kPatience));
    CHECK(record.sentences.last() == kTwo);
    reader.nextSentence();
    REQUIRE(wait_until([&] { return record.sentences.size() == 3; }, kPatience));
    CHECK(record.sentences.last() == kThree);

    reader.previousSentence();
    REQUIRE(wait_until([&] { return record.sentences.size() == 4; }, kPatience));
    CHECK(record.sentences.last() == kTwo);
    reader.previousSentence();
    REQUIRE(wait_until([&] { return record.sentences.size() == 5; }, kPatience));
    CHECK(record.sentences.last() == kOne);
    // Before the first sentence there is only the first sentence.
    reader.previousSentence();
    REQUIRE(wait_until([&] { return record.sentences.size() == 6; }, kPatience));
    CHECK(record.sentences.last() == kOne);
    CHECK(record.finished == 0);

    SUBCASE("moving while paused stays paused") {
        reader.pause();
        reader.nextSentence();
        CHECK(reader.state() == Reader::State::Paused);
        desktoptest::wait(2500);
        CHECK(record.finished == 0);
        reader.resume();
        REQUIRE(wait_until([&] { return record.sentences.size() == 7; }, kPatience));
        CHECK(record.sentences.last() == kTwo);
        reader.stop();
    }
    SUBCASE("after the last sentence the reading is over") {
        reader.stop();
        reader.read(request(kFour + QLatin1Char(' ') + kFive));
        REQUIRE(wait_until([&] { return record.sentences.size() == 7; }, kPatience));
        reader.nextSentence();
        REQUIRE(wait_until([&] { return record.sentences.size() == 8; }, kPatience));
        CHECK(record.sentences.last() == kFive);
        const int ended = record.finished;
        reader.nextSentence();
        CHECK(reader.state() == Reader::State::Idle);
        CHECK(record.finished == ended + 1);
    }
}

TEST_CASE("reader: a new text replaces the one being read") {
    NEEDS_SERVICE();
    Reader reader;
    Recorder record(reader);
    reader.read(request(five()));
    REQUIRE(wait_until([&] { return !record.sentences.isEmpty(); }, kPatience));
    const qsizetype before = record.sentences.size();

    const QString other = QStringLiteral("A different text arrives now. It has two sentences of its own.");
    reader.read(request(other));
    CHECK(reader.request().text == other);
    REQUIRE(wait_until([&] { return record.ended(); }, kPatience));
    CHECK(record.started == 2);
    CHECK(record.finished == 1);  // the replaced reading does not also report an ending
    CHECK(record.completed);
    CHECK(record.sentences.mid(before) ==
          QStringList{QStringLiteral("A different text arrives now."), QStringLiteral("It has two sentences of its own.")});
}

TEST_CASE("reader: a voice that does not exist is reported, and the reader goes on working") {
    NEEDS_SERVICE();
    Reader reader;
    Recorder record(reader);
    ReadRequest bad = request(kOne);
    bad.voice = QStringLiteral("no-such-voice-anywhere");
    reader.read(bad);
    REQUIRE(wait_until([&] { return record.ended(); }, kPatience));
    CHECK_FALSE(record.failure.isEmpty());
    CHECK(record.finished == 0);
    CHECK(reader.state() == Reader::State::Idle);
    MESSAGE("an unknown voice is reported as: " << record.failure.toStdString());

    record.failure.clear();
    reader.read(request(kOne));
    REQUIRE(wait_until([&] { return record.ended(); }, kPatience));
    CHECK(record.failure.toStdString() == "");
    CHECK(record.completed);
}

TEST_CASE("reader: the output device is let go of a while after the last word, and taken again when needed") {
    NEEDS_SERVICE();
    Reader reader(nullptr, std::chrono::milliseconds(700));
    Recorder record(reader);
    CHECK_FALSE(reader.deviceOpen());
    reader.read(request(kOne));
    REQUIRE(wait_until([&] { return record.ended(); }, kPatience));
    REQUIRE(record.completed);
    // Still open for the next reading, which usually follows at once...
    CHECK(reader.deviceOpen());
    // ...and closed when none came, so that the computer can go to sleep.
    CHECK(wait_until([&] { return !reader.deviceOpen(); }, 5000));

    reader.read(request(kTwo));
    REQUIRE(wait_until([&] { return record.finished == 2 || !record.failure.isEmpty(); }, kPatience));
    CHECK(record.failure.toStdString() == "");
    CHECK(record.completed);
    CHECK(record.sentences.last() == kTwo);

    SUBCASE("a paused reading keeps its place and its device") {
        reader.read(request(five()));
        REQUIRE(wait_until([&] { return !record.sentences.isEmpty() && record.sentences.last() == kOne; }, kPatience));
        reader.pause();
        desktoptest::wait(2000);
        CHECK(reader.deviceOpen());
        CHECK(reader.state() == Reader::State::Paused);
        reader.stop();
    }
}

TEST_CASE("reader: the model is loaded ahead of the text when asked to") {
    NEEDS_SERVICE();
    utts::sdk::ConnectOptions options;
    options.autostart = false;
    utts::sdk::Client client(options);
    std::string model;
    for (const utts::sdk::Model & candidate : client.models()) {
        if (candidate.is_default) model = candidate.id;
    }
    REQUIRE_FALSE(model.empty());
    client.unload_model(model);
    const auto loaded = [&] {
        for (const utts::sdk::Model & candidate : client.models()) {
            if (candidate.id == model) return candidate.loaded;
        }
        return false;
    };
    REQUIRE_FALSE(loaded());

    Reader reader;
    Recorder record(reader);
    reader.warmUp(QString());
    REQUIRE(wait_until(loaded, kPatience));
    // Warming up is not a reading: nothing is announced.
    CHECK(record.states.isEmpty());
    CHECK(reader.state() == Reader::State::Idle);
}

TEST_CASE("reader: a service that was restarted between two readings is found again") {
    NEEDS_SERVICE();
    Reader reader;
    Recorder record(reader);
    reader.read(request(kOne));
    REQUIRE(wait_until([&] { return record.ended(); }, kPatience));
    REQUIRE(record.completed);

    desktoptest::stop_service();
    REQUIRE(desktoptest::start_service());

    reader.read(request(kTwo));
    REQUIRE(wait_until([&] { return record.finished == 2 || !record.failure.isEmpty(); }, kPatience));
    CHECK(record.failure.toStdString() == "");
    CHECK(record.completed);
    CHECK(record.sentences.last() == kTwo);
}
