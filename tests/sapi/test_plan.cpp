// The part of the SAPI engine that is pure logic: fragments in, service requests and event
// positions out. No COM, no service.

#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "speech_plan.h"

using namespace utts::sapi;

namespace {

// Builds fragments the way SAPI does: pieces of one source string, each with its offset.
struct Source {
    std::wstring text;
    std::vector<Fragment> fragments;

    Source & say(const std::wstring & piece, Fragment::Action action = Fragment::Action::Speak, int rate = 0,
                 unsigned volume = 100) {
        Fragment fragment;
        fragment.action = action;
        fragment.source_offset = static_cast<uint32_t>(text.size());
        fragment.rate_adjust = rate;
        fragment.volume = volume;
        pieces_.push_back(piece);
        text += piece;
        fragments.push_back(fragment);
        return *this;
    }
    // A tag: it takes room in the source text and is not spoken.
    Source & tag(const std::wstring & markup) {
        text += markup;
        return *this;
    }
    std::vector<Step> plan() {
        // The views are made last, once the pieces no longer move.
        for (size_t i = 0; i < fragments.size(); ++i) fragments[i].text = pieces_[i];
        return plan_speech(fragments);
    }
    std::wstring at(SourceRange range) const { return text.substr(range.offset, range.length); }

private:
    std::vector<std::wstring> pieces_;
};

}  // namespace

TEST_CASE("fragments with the same voice state become one request") {
    Source source;
    source.say(L"Hello ").tag(L"<emph>").say(L"world").tag(L"</emph>").say(L", how are you?");
    const std::vector<Step> steps = source.plan();
    REQUIRE(steps.size() == 1);
    CHECK(steps[0].kind == Step::Kind::Speak);
    CHECK(steps[0].text == "Hello world, how are you?");
    CHECK(steps[0].spans.size() == 3);
}

TEST_CASE("a change of rate or volume starts a new request") {
    Source source;
    source.say(L"Normal. ").say(L"Fast. ", Fragment::Action::Speak, 5).say(L"Quiet.", Fragment::Action::Speak, 5, 40);
    const std::vector<Step> steps = source.plan();
    REQUIRE(steps.size() == 3);
    CHECK(steps[0].rate_adjust == 0);
    CHECK(steps[1].rate_adjust == 5);
    CHECK(steps[1].volume == 100);
    CHECK(steps[2].volume == 40);
    CHECK(steps[2].text == "Quiet.");
}

TEST_CASE("bookmarks and silences split the text and keep their place") {
    Source source;
    source.say(L"First. ");
    Fragment bookmark;
    bookmark.action = Fragment::Action::Bookmark;
    bookmark.text = L"42";
    bookmark.source_offset = 7;
    Fragment silence;
    silence.action = Fragment::Action::Silence;
    silence.silence_ms = 500;
    Fragment speak;
    speak.action = Fragment::Action::Speak;
    speak.text = L"First. ";
    Fragment second = speak;
    second.text = L"Second.";
    second.source_offset = 30;

    const std::vector<Step> steps = plan_speech({speak, bookmark, silence, second});
    REQUIRE(steps.size() == 4);
    CHECK(steps[0].kind == Step::Kind::Speak);
    CHECK(steps[1].kind == Step::Kind::Bookmark);
    CHECK(steps[1].bookmark == L"42");
    CHECK(steps[1].source_offset == 7);
    CHECK(steps[2].kind == Step::Kind::Silence);
    CHECK(steps[2].silence_ms == 500);
    CHECK(steps[3].text == "Second.");
    CHECK(source_range(steps[3], 0, 7).offset == 30);
}

TEST_CASE("text with nothing to say produces no request") {
    Fragment blank;
    blank.text = L"   \r\n ";
    Fragment marks;
    marks.text = L"...";
    Fragment empty;
    Fragment ignored;
    ignored.action = Fragment::Action::Ignore;
    ignored.text = L"<unknown/>";
    Fragment zero_silence;
    zero_silence.action = Fragment::Action::Silence;
    CHECK(plan_speech({blank}).empty());
    CHECK(plan_speech({marks}).empty());
    CHECK(plan_speech({empty, ignored, zero_silence}).empty());
    CHECK(plan_speech({}).empty());
}

TEST_CASE("sentences that a tag left without a space between them are kept apart") {
    Source source;
    source.tag(L"<p>").say(L"One.").tag(L"</p><p>").say(L"Two.").tag(L"</p>");
    const std::vector<Step> steps = source.plan();
    REQUIRE(steps.size() == 1);
    CHECK(steps[0].text == "One. Two.");
    // The inserted space belongs to no source text.
    CHECK(source.at(source_range(steps[0], 5, 4)) == L"Two.");
    CHECK(source.at(source_range(steps[0], 0, 4)) == L"One.");

    // A tag in the middle of a word must not split it.
    Source word;
    word.say(L"un").tag(L"<emph>").say(L"believ").tag(L"</emph>").say(L"able");
    CHECK(word.plan()[0].text == "unbelievable");
}

TEST_CASE("positions map back to UTF-16 offsets of the original text") {
    Source source;
    // "ñ" is two bytes and one unit; the emoji is four bytes and two units.
    source.tag(L"<x>").say(L"El ni\u00F1o ").tag(L"<y/>").say(L"sonr\u00EDe \U0001F600 hoy.");
    const std::vector<Step> steps = source.plan();
    REQUIRE(steps.size() == 1);
    const Step & step = steps[0];
    const std::vector<Word> words = words_in(step, 0, step.text.size());
    REQUIRE(words.size() == 5);
    CHECK(source.at(source_range(step, words[0].utf8_begin, words[0].utf8_length)) == L"El");
    CHECK(source.at(source_range(step, words[1].utf8_begin, words[1].utf8_length)) == L"ni\u00F1o");
    CHECK(source.at(source_range(step, words[2].utf8_begin, words[2].utf8_length)) == L"sonr\u00EDe");
    CHECK(source.at(source_range(step, words[3].utf8_begin, words[3].utf8_length)) == L"\U0001F600");
    CHECK(source.at(source_range(step, words[4].utf8_begin, words[4].utf8_length)) == L"hoy");
    // The whole request maps to everything from the first fragment to the end of the last.
    const SourceRange all = source_range(step, 0, step.text.size());
    CHECK(all.offset == 3);
    CHECK(all.offset + all.length == source.text.size());
    // Out-of-range input is clamped, never past the text.
    const SourceRange beyond = source_range(step, step.text.size() + 10, 50);
    CHECK(beyond.length == 0);
    CHECK(beyond.offset <= source.text.size());
}

TEST_CASE("words leave out the punctuation around them and anything that is only punctuation") {
    Fragment fragment;
    fragment.text = L"\"Wait,\" she said - (really?) ... yes!";
    const std::vector<Step> steps = plan_speech({fragment});
    REQUIRE(steps.size() == 1);
    std::vector<std::string> words;
    for (const Word & word : words_in(steps[0], 0, steps[0].text.size())) {
        words.push_back(steps[0].text.substr(word.utf8_begin, word.utf8_length));
    }
    CHECK(words == std::vector<std::string>{"Wait", "she", "said", "really", "yes"});
    // Only the words inside the given range.
    words.clear();
    for (const Word & word : words_in(steps[0], 8, 8)) words.push_back(steps[0].text.substr(word.utf8_begin, word.utf8_length));
    CHECK(words == std::vector<std::string>{"she", "said"});
}

TEST_CASE("sentences are split at their closing mark, not at a dot inside a number or a name") {
    Fragment fragment;
    fragment.text = L"Version 3.5 is out. Get it at example.com today!  Will you? Yes";
    const std::vector<Step> steps = plan_speech({fragment});
    REQUIRE(steps.size() == 1);
    std::vector<std::string> sentences;
    for (const Word & sentence : sentences_in(steps[0], 0, steps[0].text.size())) {
        sentences.push_back(steps[0].text.substr(sentence.utf8_begin, sentence.utf8_length));
    }
    CHECK(sentences == std::vector<std::string>{"Version 3.5 is out.", "Get it at example.com today!", "Will you?", "Yes"});

    Fragment chinese;
    chinese.text = L"\u4F60\u597D\u3002\u4ECA\u5929\u5929\u6C14\u5F88\u597D\uFF01";
    const std::vector<Step> zh = plan_speech({chinese});
    CHECK(sentences_in(zh[0], 0, zh[0].text.size()).size() == 2);
}

TEST_CASE("spelled-out text is sent letter by letter and maps to the whole fragment") {
    Source source;
    source.say(L"The code is ").tag(L"<spell>").say(L"AB1", Fragment::Action::SpellOut).tag(L"</spell>").say(L".");
    const std::vector<Step> steps = source.plan();
    REQUIRE(steps.size() == 1);
    CHECK(steps[0].text == "The code is A, B, 1.");
    const size_t at = steps[0].text.find("B");
    CHECK(source.at(source_range(steps[0], at, 1)) == L"AB1");
}

TEST_CASE("the SAPI rate scale triples the speed every ten steps") {
    CHECK(speed_from_rate(0) == doctest::Approx(1.0));
    CHECK(speed_from_rate(10) == doctest::Approx(3.0));
    CHECK(speed_from_rate(-10) == doctest::Approx(1.0 / 3.0));
    CHECK(speed_from_rate(5) == doctest::Approx(1.7320508));
    CHECK(speed_from_rate(25) == doctest::Approx(3.0));
    CHECK(speed_from_rate(-25) == doctest::Approx(1.0 / 3.0));
}

TEST_CASE("text converts between UTF-16 and UTF-8 both ways") {
    const std::wstring wide = L"ma\u00F1ana \U0001F600 \u4F60\u597D";
    CHECK(wide_from_utf8(utf8_from_wide(wide)) == wide);
    CHECK(utf8_from_wide(L"").empty());
    CHECK(wide_from_utf8("").empty());
}
