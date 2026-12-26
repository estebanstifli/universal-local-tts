// The engine as an application sees it: through ISpVoice, with the real service and a real model.

#include <doctest/doctest.h>

#include <algorithm>
#include <string>

#include "support.h"

using namespace sapitest;

namespace {

// The service and the registration are set up in main(), after doctest has already evaluated
// the decorators of every test case, so a test that needs them leaves by itself.
#define NEEDS_SERVICE()                    \
    if (!environment().available) return;  \
    static_cast<void>(0)

const wchar_t * const kSentence = L"The weather is fine today, so we are going for a walk.";

void check_is_speech(const Spoken & spoken, double min_seconds, double max_seconds) {
    INFO(spoken.outcome());
    CHECK(SUCCEEDED(spoken.result));
    CHECK(spoken.seconds() > min_seconds);
    CHECK(spoken.seconds() < max_seconds);
    CHECK(spoken.peak() > 1000);
}

}  // namespace

TEST_CASE("a voice speaks through SAPI") {
    NEEDS_SERVICE();
    const Spoken spoken = speak(environment().english_token, kSentence);
    check_is_speech(spoken, 1.5, 10.0);
    CHECK(spoken.of(SPEI_START_INPUT_STREAM).size() == 1);
    CHECK(spoken.of(SPEI_END_INPUT_STREAM).size() == 1);
    MESSAGE("spoke ", spoken.seconds(), " s in ", spoken.elapsed_ms, " ms, peak ", spoken.peak());
}

TEST_CASE("the Spanish voice speaks Spanish text with its accents") {
    NEEDS_SERVICE();
    const std::wstring text = L"Ma\u00F1ana por la ma\u00F1ana saldremos a caminar si no llueve.";
    const Spoken spoken = speak(environment().spanish_token, text);
    check_is_speech(spoken, 1.5, 10.0);
    // Every word event points at a whole word of the original text, accents included.
    const std::vector<Event> words = spoken.of(SPEI_WORD_BOUNDARY);
    REQUIRE(words.size() == 10);
    CHECK(text.substr(static_cast<size_t>(words[0].lparam), words[0].wparam) == L"Ma\u00F1ana");
    CHECK(text.substr(static_cast<size_t>(words[3].lparam), words[3].wparam) == L"ma\u00F1ana");
    CHECK(text.substr(static_cast<size_t>(words[9].lparam), words[9].wparam) == L"llueve");
}

TEST_CASE("sentence and word events point into the text and follow the audio") {
    NEEDS_SERVICE();
    const std::wstring text = L"Hello there. This is the second sentence.";
    const Spoken spoken = speak(environment().english_token, text);
    check_is_speech(spoken, 1.5, 10.0);

    const std::vector<Event> sentences = spoken.of(SPEI_SENTENCE_BOUNDARY);
    REQUIRE(sentences.size() == 2);
    CHECK(text.substr(static_cast<size_t>(sentences[0].lparam), sentences[0].wparam) == L"Hello there.");
    CHECK(text.substr(static_cast<size_t>(sentences[1].lparam), sentences[1].wparam) == L"This is the second sentence.");
    CHECK(sentences[0].audio_offset == 0);
    CHECK(sentences[1].audio_offset > sentences[0].audio_offset);

    const std::vector<Event> words = spoken.of(SPEI_WORD_BOUNDARY);
    const std::vector<std::wstring> expected = {L"Hello", L"there", L"This", L"is", L"the", L"second", L"sentence"};
    REQUIRE(words.size() == expected.size());
    const ULONGLONG total_bytes = spoken.samples.size() * 2;
    ULONGLONG previous = 0;
    for (size_t i = 0; i < words.size(); ++i) {
        CHECK(text.substr(static_cast<size_t>(words[i].lparam), words[i].wparam) == expected[i]);
        CHECK(words[i].audio_offset >= previous);
        CHECK(words[i].audio_offset < total_bytes);
        CHECK(words[i].audio_offset % 2 == 0);
        previous = words[i].audio_offset;
    }
}

TEST_CASE("a bookmark arrives between the sentences around it") {
    NEEDS_SERVICE();
    const Spoken spoken = speak(environment().english_token,
                                L"This comes first. <bookmark mark=\"42\"/> And this comes after the mark.",
                                SpeakOptions{SPF_IS_XML});
    check_is_speech(spoken, 2.0, 12.0);
    const std::vector<Event> bookmarks = spoken.of(SPEI_TTS_BOOKMARK);
    REQUIRE(bookmarks.size() == 1);
    CHECK(bookmarks[0].text == L"42");
    CHECK(bookmarks[0].wparam == 42);
    CHECK(bookmarks[0].audio_offset > 0);
    CHECK(bookmarks[0].audio_offset < spoken.samples.size() * 2);

    // NVDA sends utterances that are nothing but a mark, and waits for it.
    const Spoken only = speak(environment().english_token, L"<bookmark mark=\"7\"/>", SpeakOptions{SPF_IS_XML});
    CHECK(SUCCEEDED(only.result));
    REQUIRE(only.of(SPEI_TTS_BOOKMARK).size() == 1);
    CHECK(only.of(SPEI_TTS_BOOKMARK)[0].text == L"7");
    CHECK(only.samples.empty());
}

TEST_CASE("the rate of the voice changes how long the same text takes") {
    NEEDS_SERVICE();
    SpeakOptions fast;
    fast.rate = 5;
    SpeakOptions slow;
    slow.rate = -5;
    const Spoken normal = speak(environment().english_token, kSentence);
    const Spoken faster = speak(environment().english_token, kSentence, fast);
    const Spoken slower = speak(environment().english_token, kSentence, slow);
    check_is_speech(normal, 1.5, 10.0);
    check_is_speech(faster, 0.8, 10.0);
    check_is_speech(slower, 1.5, 20.0);
    MESSAGE("rate -5: ", slower.seconds(), " s, 0: ", normal.seconds(), " s, +5: ", faster.seconds(), " s");
    CHECK(faster.seconds() < normal.seconds() * 0.85);
    CHECK(slower.seconds() > normal.seconds() * 1.15);

    // The same through a tag, for part of the text only.
    const Spoken tagged = speak(environment().english_token,
                                std::wstring(L"<rate absspeed=\"5\">") + kSentence + L"</rate>", SpeakOptions{SPF_IS_XML});
    CHECK(tagged.seconds() < normal.seconds() * 0.85);
}

TEST_CASE("the volume of the voice scales the samples") {
    NEEDS_SERVICE();
    SpeakOptions quiet;
    quiet.volume = 25;
    const Spoken full = speak(environment().english_token, kSentence);
    const Spoken quarter = speak(environment().english_token, kSentence, quiet);
    check_is_speech(full, 1.5, 10.0);
    CHECK(SUCCEEDED(quarter.result));
    MESSAGE("peak at volume 100: ", full.peak(), ", at 25: ", quarter.peak());
    CHECK(quarter.peak() > full.peak() * 0.15);
    CHECK(quarter.peak() < full.peak() * 0.35);

    SpeakOptions mute;
    mute.volume = 0;
    CHECK(speak(environment().english_token, kSentence, mute).peak() == 0);
}

TEST_CASE("a silence tag adds that much silence") {
    NEEDS_SERVICE();
    const Spoken spoken = speak(environment().english_token, L"Before the pause. <silence msec=\"1500\"/> After the pause.",
                                SpeakOptions{SPF_IS_XML});
    check_is_speech(spoken, 3.0, 12.0);
    CHECK(spoken.longest_silence() >= 1.5);
    CHECK(spoken.longest_silence() < 2.5);
}

TEST_CASE("SAPI converts the audio to the format the application asked for") {
    NEEDS_SERVICE();
    SpeakOptions options;
    options.output_sample_rate = 16000;
    const Spoken native = speak(environment().english_token, kSentence);
    const Spoken converted = speak(environment().english_token, kSentence, options);
    check_is_speech(converted, 1.5, 10.0);
    CHECK(converted.sample_rate == 16000);
    // The same speech, give or take what two runs of the model differ by.
    CHECK(converted.seconds() == doctest::Approx(native.seconds()).epsilon(0.15));
}

TEST_CASE("stopping a long text returns at once and the voice keeps working") {
    NEEDS_SERVICE();
    std::wstring text;
    for (int i = 0; i < 30; ++i) {
        text += L"This is sentence number " + std::to_wstring(i + 1) + L" of a long text that nobody will hear to the end. ";
    }
    double stop_ms = 0;
    SpeakOptions options;
    options.stop_after_ms = 2500;
    options.stop_ms = &stop_ms;
    const Spoken stopped = speak(environment().english_token, text, options);
    MESSAGE("stopped in ", stop_ms, " ms with ", stopped.seconds(), " s of audio written");
    CHECK(SUCCEEDED(stopped.result));
    CHECK(stop_ms < 1500);
    // The whole text is about two minutes of speech; only what was ready in 2.5 s can be there.
    CHECK(stopped.seconds() < 60.0);
    CHECK(stopped.of(SPEI_END_INPUT_STREAM).size() == 1);

    const Spoken after = speak(environment().english_token, kSentence);
    check_is_speech(after, 1.5, 10.0);
}

TEST_CASE("text with nothing to say succeeds with no audio") {
    NEEDS_SERVICE();
    const Spoken blank = speak(environment().english_token, L"   ");
    CHECK(SUCCEEDED(blank.result));
    CHECK(blank.samples.empty());
    const Spoken marks = speak(environment().english_token, L"...");
    CHECK(SUCCEEDED(marks.result));
    CHECK(marks.samples.empty());
}
