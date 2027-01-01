#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <string>

#include "utts/core/text/text.h"

using namespace utts::text;

namespace {

std::vector<std::string> texts(const std::vector<Segment> & segments) {
    std::vector<std::string> out;
    for (const Segment & segment : segments) out.push_back(segment.text);
    return out;
}

// Letters and digits only: what must survive segmentation untouched and in order.
std::string word_characters(std::string_view text) {
    std::string out;
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (std::isalnum(byte) || byte >= 0x80) out.push_back(c);
    }
    return out;
}

// Budgets alone, without the early end of the first segment, which has its own tests.
SegmenterOptions budget(size_t first, size_t max) {
    SegmenterOptions options;
    options.first_chunk_chars = first;
    options.max_chunk_chars = max;
    options.quick_start_chars = 0;
    return options;
}

}  // namespace

TEST_CASE("utf-8 decoding and repair") {
    char32_t cp = 0;
    CHECK(decode_utf8("ñ", 0, cp) == 2);
    CHECK(cp == 0x00F1);
    CHECK(decode_utf8("€", 0, cp) == 3);
    CHECK(cp == 0x20AC);
    CHECK(decode_utf8("😀", 0, cp) == 4);
    CHECK(cp == 0x1F600);

    // Invalid input always advances by one byte and yields U+FFFD.
    CHECK(decode_utf8("\xFF", 0, cp) == 1);
    CHECK(cp == 0xFFFD);
    CHECK(decode_utf8("\xC3", 0, cp) == 1);  // truncated sequence
    CHECK(cp == 0xFFFD);
    CHECK(decode_utf8("\xC0\x80", 0, cp) == 1);  // overlong encoding
    CHECK(cp == 0xFFFD);
    CHECK(decode_utf8("\xED\xA0\x80", 0, cp) == 1);  // UTF-16 surrogate
    CHECK(cp == 0xFFFD);

    CHECK(sanitize_utf8("a\xFF" "b") == "a\xEF\xBF\xBD" "b");
    CHECK(sanitize_utf8("señor") == "señor");
    CHECK(count_code_points("ñandú") == 5);
    CHECK(count_code_points("") == 0);

    std::string out;
    append_utf8(out, 0x00F1);
    append_utf8(out, 0x1F600);
    CHECK(out == "ñ😀");
}

TEST_CASE("normalize_for_speech cleans whitespace and typography") {
    CHECK(normalize_for_speech("  Hello \n\t world  ") == "Hello world");
    CHECK(normalize_for_speech("a\xC2\xA0" "b") == "a b");               // no-break space
    CHECK(normalize_for_speech("a\xE2\x80\x8B" "b") == "ab");            // zero-width space
    CHECK(normalize_for_speech("\xEF\xBB\xBFhello") == "hello");         // byte-order mark
    CHECK(normalize_for_speech("“Hi” it’s") == "\"Hi\" it's");
    CHECK(normalize_for_speech("bell\x07 rings") == "bell rings");
    CHECK(normalize_for_speech("") == "");
    CHECK(normalize_for_speech(" \n ") == "");
}

TEST_CASE("strip_markdown keeps the words and drops the markup") {
    CHECK(strip_markdown("# Title\n\nSome **bold** and _italic_ text.") == "Title.\n\nSome bold and italic text.");
    CHECK(strip_markdown("## Already ends.") == "Already ends.");
    CHECK(strip_markdown("See [the docs](https://example.com/x) now.") == "See the docs now.");
    CHECK(strip_markdown("![alt text](pic.png)") == "alt text");
    CHECK(strip_markdown("Before\n```cpp\nint x = 1;\n```\nAfter") == "Before\nAfter");
    CHECK(strip_markdown("use my_var_name here") == "use my_var_name here");
    CHECK(strip_markdown("2 * 3 is six") == "2 * 3 is six");
    CHECK(strip_markdown("- one\n- two\n* three") == "one\ntwo\nthree");
    CHECK(strip_markdown("- [x] done\n- [ ] pending") == "done\npending");
    CHECK(strip_markdown("> quoted text") == "quoted text");
    CHECK(strip_markdown("| A | B |\n|---|---|\n| 1 | 2 |") == "A, B\n\n1, 2");
    CHECK(strip_markdown("call `foo()` now") == "call foo() now");
    CHECK(strip_markdown("&lt;tag&gt; &#65;&#x42; &amp; more") == "<tag> AB & more");
    CHECK(strip_markdown("R&D budget") == "R&D budget");
    CHECK(strip_markdown("<b>bold</b> and <i>italic</i>") == "bold and italic");
    CHECK(strip_markdown("a < b and b > a") == "a < b and b > a");
    CHECK(strip_markdown("visit <https://example.com>") == "visit https://example.com");
    CHECK(strip_markdown("~~gone~~ stays") == "gone stays");
    CHECK(strip_markdown("") == "");
}

TEST_CASE("segment_text returns nothing for blank input") {
    CHECK(segment_text("").empty());
    CHECK(segment_text("  \n\t ").empty());
}

TEST_CASE("a short text is one segment with exact offsets") {
    const auto segments = segment_text("  Hello world.  ");
    REQUIRE(segments.size() == 1);
    CHECK(segments[0].text == "Hello world.");
    CHECK(segments[0].offset == 2);
    CHECK(segments[0].length == 12);
}

TEST_CASE("sentences are packed up to the budget and never split when they fit") {
    const std::string text = "The first sentence is here. The second sentence is here. The third sentence is here.";
    CHECK(texts(segment_text(text, budget(40, 40))) ==
          std::vector<std::string>{"The first sentence is here.", "The second sentence is here.",
                                   "The third sentence is here."});
    CHECK(texts(segment_text(text, budget(60, 60))) ==
          std::vector<std::string>{"The first sentence is here. The second sentence is here.",
                                   "The third sentence is here."});
    CHECK(segment_text(text, budget(240, 240)).size() == 1);
}

TEST_CASE("the first segment is short and the budget then grows up to the model's limit") {
    std::string text;
    for (int i = 0; i < 40; ++i) text += "This sentence keeps the stream going. ";  // 37 characters each
    const auto segments = segment_text(text, budget(80, 240));
    REQUIRE(segments.size() >= 4);
    CHECK(count_code_points(segments[0].text) == 75);   // two sentences fit 80
    CHECK(count_code_points(segments[1].text) == 113);  // budget 75 + 75: three
    for (size_t i = 2; i < segments.size() - 1; ++i) CHECK(count_code_points(segments[i].text) == 227);  // six fit 240
    CHECK(count_code_points(segments.back().text) <= 240);
}

TEST_CASE("the first segment ends with the opening sentence so that audio starts early") {
    const std::string text = "The first sentence is here. The second sentence is here. The third sentence is here.";
    const auto segments = texts(segment_text(text));
    REQUIRE(segments.size() >= 2);
    CHECK(segments[0] == "The first sentence is here.");

    // An opening too short to be worth a segment of its own takes the next sentence along.
    CHECK(texts(segment_text("Hi. This is the sentence that follows the greeting.")) ==
          std::vector<std::string>{"Hi. This is the sentence that follows the greeting."});
    CHECK(texts(segment_text("Hi. Good morning to you all. And this is the third sentence of the text.")).front() ==
          "Hi. Good morning to you all.");

    // Switched off, the first segment is filled up to its budget.
    SegmenterOptions packed;
    packed.quick_start_chars = 0;
    CHECK(texts(segment_text(text, packed)).front() == "The first sentence is here. The second sentence is here.");
}

TEST_CASE("each segment records the kind of break it ends at") {
    const auto breaks = [](std::string_view text, const SegmenterOptions & options) {
        std::vector<Break> out;
        for (const Segment & segment : segment_text(text, options)) out.push_back(segment.ends_at);
        return out;
    };
    CHECK(breaks("One sentence here. Another sentence here.", budget(24, 24)) ==
          std::vector<Break>{Break::Sentence, Break::Sentence});
    // Too long for the budget: cut at the comma, then at the end.
    CHECK(breaks("This part comes first, and this part comes second.", budget(30, 30)) ==
          std::vector<Break>{Break::Clause, Break::Sentence});
    // No punctuation to cut at: between words.
    CHECK(breaks("these are many plain words without any punctuation at all", budget(30, 30)) ==
          std::vector<Break>{Break::Word, Break::Sentence});
    // Not even a space.
    CHECK(breaks(std::string(50, 'a'), budget(30, 30)) == std::vector<Break>{Break::Word, Break::Sentence});
}

TEST_CASE("later budgets follow how fast the engine is expected to be") {
    std::string text;
    for (int i = 0; i < 60; ++i) text += "This sentence keeps the stream going. ";  // 37 characters each
    const auto lengths = [&](double rtf) {
        SegmenterOptions options;
        options.expected_rtf = rtf;
        std::vector<size_t> out;
        for (const Segment & segment : segment_text(text, options)) out.push_back(count_code_points(segment.text));
        return out;
    };
    // Twice as fast as playback: a segment may be as long as everything before it plus the first.
    const auto normal = lengths(0.5);
    REQUIRE(normal.size() >= 6);
    CHECK(normal[0] == 37);   // the opening sentence
    CHECK(normal[1] == 37);   // budget 37 + 37: a second sentence and its space would be 75
    CHECK(normal[2] == 75);   // budget 37 + 74: two sentences
    CHECK(normal[3] == 151);  // budget 37 + 149: four
    CHECK(normal[4] == 227);  // capped at 240: six
    CHECK(normal[5] == 227);
    // Much faster than playback: straight to the largest segments.
    const auto fast = lengths(0.05);
    REQUIRE(fast.size() >= 2);
    CHECK(fast[0] == 37);
    CHECK(fast[1] == 227);
    CHECK(fast.size() < normal.size());
    // Barely faster than playback: the budget grows slowly, so segments stay short for longer.
    const auto barely = lengths(0.85);
    REQUIRE(barely.size() > normal.size());
    for (size_t i = 0; i < 6; ++i) CHECK(barely[i] == 37);
    CHECK(*std::max_element(barely.begin(), barely.end()) == 227);
    // Not ahead of the playback at all: the budget does not grow, there being nothing to grow
    // it with, and every sentence is said by itself.
    for (const double rtf : {kKeepsUpRtf, 1.0, 3.0}) {
        const auto slow = lengths(rtf);
        REQUIRE(slow.size() == 60);
        for (const size_t length : slow) CHECK(length == 37);
    }
    // Nonsense values fall back to something sane instead of misbehaving.
    for (const double rtf : {0.0, -1.0, 1e9, std::nan(""), static_cast<double>(INFINITY)}) {
        const auto any = lengths(rtf);
        CHECK(any.size() >= 3);
        for (const size_t length : any) CHECK(length <= 240);
    }
    CHECK(lengths(0.0) == normal);
    CHECK(lengths(std::nan("")) == normal);
}

TEST_CASE("a fixed cost per inference call slows the growth of the budget") {
    std::string text;
    for (int i = 0; i < 60; ++i) text += "This sentence keeps the stream going. ";  // 37 characters each
    const auto lengths = [&](double overhead) {
        SegmenterOptions options;
        options.call_overhead_chars = overhead;
        std::vector<size_t> out;
        for (const Segment & segment : segment_text(text, options)) out.push_back(count_code_points(segment.text));
        return out;
    };
    const auto free_calls = lengths(0);
    const auto costly_calls = lengths(13);  // what Kokoro's padding amounts to
    REQUIRE(costly_calls.size() >= 6);
    CHECK(costly_calls[0] == 37);
    CHECK(costly_calls[1] == 37);   // budget 37 + 37 - 13
    CHECK(costly_calls[2] == 75);   // budget 37 + 74 - 26
    CHECK(costly_calls[3] == 113);  // budget 37 + 149 - 39: three sentences instead of four
    CHECK(costly_calls[4] == 227);
    CHECK(costly_calls.size() >= free_calls.size());
    // However costly, budgets do not drop below half the first budget.
    const auto absurd = lengths(1e12);
    for (size_t i = 0; i + 1 < absurd.size(); ++i) CHECK(absurd[i] == 37);
    CHECK(lengths(std::nan("")) == free_calls);
    CHECK(lengths(-5) == free_calls);
}

TEST_CASE("periods in abbreviations, initials, decimals and lowercase continuations do not end a sentence") {
    // If "Dr." ended a sentence, "I met Dr." would fit the first segment's budget.
    CHECK(texts(segment_text("Then we left. I met Dr. Smith.", budget(24, 24))) ==
          std::vector<std::string>{"Then we left.", "I met Dr. Smith."});
    CHECK(texts(segment_text("Then we left. I met J. Smith.", budget(24, 24))) ==
          std::vector<std::string>{"Then we left.", "I met J. Smith."});
    CHECK(texts(segment_text("Then we left. It was 3.5 km.", budget(24, 24))) ==
          std::vector<std::string>{"Then we left.", "It was 3.5 km."});
    CHECK(texts(segment_text("Vino el Sr. Ruiz. Luego nos fuimos.", budget(24, 24))) ==
          std::vector<std::string>{"Vino el Sr. Ruiz.", "Luego nos fuimos."});
    CHECK(texts(segment_text("Then we left. See vers. two now.", budget(24, 24))) ==
          std::vector<std::string>{"Then we left.", "See vers. two now."});
}

TEST_CASE("question marks, exclamations and ellipses end sentences") {
    CHECK(texts(segment_text("Is it really so? Yes it is! Well… maybe.", budget(18, 18))) ==
          std::vector<std::string>{"Is it really so?", "Yes it is!", "Well… maybe."});
    CHECK(texts(segment_text("¿Seguro que sí? ¡Claro que sí!", budget(18, 18))) ==
          std::vector<std::string>{"¿Seguro que sí?", "¡Claro que sí!"});
    CHECK(texts(segment_text("He said \"stop.\" Then he left.", budget(18, 18))) ==
          std::vector<std::string>{"He said \"stop.\"", "Then he left."});
    // An ellipsis followed by a capital does end the sentence.
    CHECK(texts(segment_text("I wonder... Never mind.", budget(18, 18))) ==
          std::vector<std::string>{"I wonder...", "Never mind."});
    CHECK(texts(segment_text("What?! No way.", budget(8, 8))) == std::vector<std::string>{"What?!", "No way."});
}

TEST_CASE("CJK full stops end sentences without a following space") {
    CHECK(texts(segment_text("你好。今天天气很好。", budget(8, 8))) == std::vector<std::string>{"你好。", "今天天气很好。"});
}

TEST_CASE("line breaks: paragraphs and short lines end sentences, wrapped lines do not") {
    // A heading or list item without punctuation gets a period so the voice pauses.
    CHECK(texts(segment_text("Title\n\nBody text here.")) == std::vector<std::string>{"Title. Body text here."});
    CHECK(texts(segment_text("Line one\nLine two")) == std::vector<std::string>{"Line one. Line two"});
    CHECK(texts(segment_text("Done:\n- first\n- second")) == std::vector<std::string>{"Done: - first. - second"});

    const std::string wrapped =
        "This is a long line of text that was wrapped by an email client at\nsome arbitrary column and continues here.";
    CHECK(texts(segment_text(wrapped, budget(240, 240))) ==
          std::vector<std::string>{"This is a long line of text that was wrapped by an email client at some arbitrary "
                                   "column and continues here."});
    CHECK(texts(segment_text("Windows line.\r\nNext line.")) == std::vector<std::string>{"Windows line. Next line."});
}

TEST_CASE("a sentence longer than the budget is cut at clause marks, then spaces, then hard") {
    CHECK(texts(segment_text("word word word word; next next next next next", budget(30, 30))) ==
          std::vector<std::string>{"word word word word;", "next next next next next"});
    CHECK(texts(segment_text("alpha beta gamma, delta epsilon zeta eta theta", budget(30, 30))) ==
          std::vector<std::string>{"alpha beta gamma,", "delta epsilon zeta eta theta"});
    CHECK(texts(segment_text("alpha beta gamma delta epsilon zeta eta theta", budget(30, 30))) ==
          std::vector<std::string>{"alpha beta gamma delta", "epsilon zeta eta theta"});

    const std::string unbroken(100, 'x');
    const auto hard = segment_text(unbroken, budget(30, 30));
    REQUIRE(hard.size() == 4);
    for (const Segment & segment : hard) CHECK(segment.text.size() <= 30);
}

TEST_CASE("a sentence a little over the budget is kept whole") {
    // 48 characters against a budget of 40: a quarter over it is let through.
    const std::string fits = "This one sentence is forty-eight characters now.";
    REQUIRE(count_code_points(fits) == 48);
    CHECK(texts(segment_text(fits + " " + fits, budget(40, 240))) == std::vector<std::string>{fits, fits});
    // Not past what the model takes at once, though.
    const auto capped = segment_text(fits, budget(40, 44));
    REQUIRE(capped.size() == 2);
    for (const Segment & segment : capped) CHECK(count_code_points(segment.text) <= 44);
}

TEST_CASE("a cut between two words is the last resort") {
    const auto cut = [](std::string_view text, const SegmenterOptions & options) {
        std::vector<std::pair<std::string, Break>> out;
        for (const Segment & segment : segment_text(text, options)) out.emplace_back(segment.text, segment.ends_at);
        return out;
    };
    using Parts = std::vector<std::pair<std::string, Break>>;
    // No mark of punctuation inside the budget of 40, and the end of the sentence within twice
    // that: it is said whole, and whoever listens waits a little longer for it.
    const std::string plain = "alpha beta gamma delta epsilon zeta eta theta iota kappa lambda.";
    REQUIRE(count_code_points(plain) == 64);
    CHECK(cut(plain, budget(40, 240)) == Parts{{plain, Break::Sentence}});
    // A comma beyond the budget and within that reach: the cut is there.
    const std::string late_comma = "alpha beta gamma delta epsilon zeta eta theta iota, kappa lambda mu nu xi omicron pi rho sigma tau.";
    CHECK(cut(late_comma, budget(40, 240)) ==
          Parts{{"alpha beta gamma delta epsilon zeta eta theta iota,", Break::Clause},
                {"kappa lambda mu nu xi omicron pi rho sigma tau.", Break::Sentence}});
    // A comma inside the budget is still the first choice: the audio starts sooner.
    const std::string early_comma = "alpha beta gamma delta, epsilon zeta eta theta iota kappa lambda mu nu xi.";
    CHECK(cut(early_comma, budget(40, 240)).front() == std::pair<std::string, Break>{"alpha beta gamma delta,", Break::Clause});
    // Nothing within reach: between two words, where the budget says.
    std::string endless;
    for (int i = 0; i < 30; ++i) endless += "word ";
    endless += "end.";
    const auto parts = cut(endless, budget(40, 240));
    REQUIRE(parts.size() >= 2);
    CHECK(parts.front().second == Break::Word);
    CHECK(count_code_points(parts.front().first) <= 40);
}

TEST_CASE("an engine that does not keep up with the playback is given whole sentences") {
    const std::string long_one =
        "The quick brown fox jumps over the lazy dog while the small grey cat sleeps on the warm red roof of the old barn.";
    REQUIRE(count_code_points(long_one) == 113);
    const std::string with_comma =
        "When the rain had stopped at last, the children ran out to the garden and did not come back until it was dark.";
    std::string text = with_comma;
    for (int i = 0; i < 3; ++i) text += " " + long_one;

    SegmenterOptions keeps_up;
    keeps_up.expected_rtf = 0.85;
    SegmenterOptions slow;
    slow.expected_rtf = 1.4;

    // The engine that keeps up, but barely: budgets of some 80 characters, which these sentences
    // do not fit, though they are within reach of them.
    const auto ahead = segment_text(text, keeps_up);
    // The slow one: the opening sentence is cut at its comma, to have something to play sooner,
    // and every other is a segment of its own, whatever its length.
    const auto behind = segment_text(text, slow);
    REQUIRE(behind.size() == 5);
    CHECK(behind[0].text == "When the rain had stopped at last,");
    CHECK(behind[0].ends_at == Break::Clause);
    CHECK(behind[1].text == "the children ran out to the garden and did not come back until it was dark.");
    for (size_t i = 2; i < behind.size(); ++i) {
        CHECK(behind[i].text == long_one);
        CHECK(behind[i].ends_at == Break::Sentence);
    }
    for (const Segment & segment : ahead) CHECK(segment.ends_at != Break::Word);

    // An opening sentence with no comma in it is not cut at all.
    const auto no_comma = segment_text(long_one + " " + long_one, slow);
    REQUIRE(no_comma.size() == 2);
    CHECK(no_comma[0].text == long_one);

    // What the model takes at once is still the limit: a sentence longer than that is cut at
    // its commas, and as few times as that allows.
    std::string endless;
    for (int i = 0; i < 12; ++i) endless += "this part of it goes on and on, ";
    endless += "and then it ends.";
    const auto pieces = segment_text(long_one + " " + endless, slow);
    REQUIRE(pieces.size() == 3);
    CHECK(pieces[1].ends_at == Break::Clause);
    CHECK(count_code_points(pieces[1].text) > 200);
    for (const Segment & segment : pieces) CHECK(count_code_points(segment.text) <= 240);
}

TEST_CASE("segments cover the input in order, without loss or overlap") {
    const std::string text =
        "Capítulo 1\n\nEl Dr. García llegó a las 9.30 h. ¿Quién lo esperaba? Nadie; ni siquiera su hermana, que "
        "vivía en la otra punta de la ciudad, sabía que volvería tan pronto de un viaje que había durado más de "
        "tres años y que lo había llevado por medio mundo.\n\n- Primer punto\n- Segundo punto\n\n"
        "Fin del texto con una palabra larguísima: " + std::string(120, 'z') + ". Adiós.";
    for (const auto & options : {budget(80, 240), budget(20, 40), budget(8, 8), budget(240, 240)}) {
        CAPTURE(options.first_chunk_chars);
        CAPTURE(options.max_chunk_chars);
        const auto segments = segment_text(text, options);
        REQUIRE_FALSE(segments.empty());

        std::string spoken;
        size_t previous_end = 0;
        for (size_t i = 0; i < segments.size(); ++i) {
            const Segment & segment = segments[i];
            CAPTURE(i);
            CHECK_FALSE(segment.text.empty());
            CHECK(segment.offset >= previous_end);
            CHECK(segment.offset + segment.length <= text.size());
            // The span is the segment's source text, give or take whitespace and an added period.
            CHECK(word_characters(text.substr(segment.offset, segment.length)) == word_characters(segment.text));
            // One extra character is allowed for the period added at a bare line break.
            CHECK(count_code_points(segment.text) <= std::max<size_t>(options.max_chunk_chars, 8) + 1);
            previous_end = segment.offset + segment.length;
            spoken += segment.text;
        }
        CHECK(word_characters(spoken) == word_characters(text));
    }
}

TEST_CASE("segment text is normalized") {
    const auto segments = segment_text("Tabs\tand   “quotes”\xE2\x80\x8B here.");
    REQUIRE(segments.size() == 1);
    CHECK(segments[0].text == "Tabs and \"quotes\" here.");
}

TEST_CASE("digits and spoken symbols use up the budget faster than letters") {
    // 47 four-digit numbers are 235 characters, but several times as much speech.
    std::string numbers;
    for (int i = 0; i < 47; ++i) numbers += "1999 ";
    SegmenterOptions options;
    options.first_chunk_chars = 80;
    options.max_chunk_chars = 240;
    const auto segments = segment_text(numbers, options);
    REQUIRE(segments.size() >= 5);
    size_t total = 0;
    for (size_t i = 0; i < segments.size(); ++i) {
        size_t count = 0;
        for (size_t pos = 0; (pos = segments[i].text.find("1999", pos)) != std::string::npos; pos += 4) ++count;
        CAPTURE(i);
        CHECK(count >= 1);
        CHECK(count <= (i == 0 ? 3u : 10u));  // "1999 " costs 25: three fit in 80, nine or ten in 240
        total += count;
    }
    CHECK(total == 47);  // nothing lost

    // The same length in letters still fits in two segments.
    std::string words;
    for (int i = 0; i < 47; ++i) words += "word ";
    CHECK(segment_text(words, options).size() == 2);

    // Symbols that are read out as words count extra too.
    const std::string prices = "$1 & $2 & $3 & $4 & $5 & $6 & $7 & $8 & $9 & $1 & $2 & $3 & $4 & $5 & $6";
    CHECK(segment_text(prices, options).size() >= 3);
    CHECK(word_characters(numbers) == [&] {
        std::string joined;
        for (const Segment & segment : segments) joined += word_characters(segment.text);
        return joined;
    }());
}

TEST_CASE("a single run of digits with no spaces is still cut to the budget") {
    const std::string digits(300, '7');
    SegmenterOptions options;
    options.first_chunk_chars = 60;
    options.max_chunk_chars = 120;
    const auto segments = segment_text(digits, options);
    size_t total = 0;
    for (size_t i = 0; i < segments.size(); ++i) {
        CAPTURE(i);
        CHECK(segments[i].text.size() <= (i == 0 ? 10u : 20u));  // 6 per digit
        CHECK_FALSE(segments[i].text.empty());
        total += segments[i].text.size();
    }
    CHECK(total == 300);
}

TEST_CASE("split_in_two cuts at the whitespace nearest the middle") {
    std::string first, second;
    REQUIRE(split_in_two("one two three four five six", first, second));
    CHECK(first == "one two three");
    CHECK(second == "four five six");

    // No whitespace in the middle half: cut between two characters.
    REQUIRE(split_in_two("abcdefghijklmnop", first, second));
    CHECK(first == "abcdefgh");
    CHECK(second == "ijklmnop");
    REQUIRE(split_in_two("a bcdefghijklmnopqrstuvwxy z", first, second));
    CHECK(first + second == "a bcdefghijklmnopqrstuvwxy z");
    CHECK(first.size() == 14);

    // Multi-byte characters are never cut in half.
    REQUIRE(split_in_two("ñandúñandúñandúñandú", first, second));
    CHECK(first == "ñandúñandú");
    CHECK(second == "ñandúñandú");
    REQUIRE(split_in_two("这个极其复杂的基础设施仍然正常运转", first, second));
    CHECK(first + second == "这个极其复杂的基础设施仍然正常运转");
    CHECK(count_code_points(first) == 8);

    // Too short to be worth splitting.
    CHECK_FALSE(split_in_two("", first, second));
    CHECK_FALSE(split_in_two("boom.", first, second));
    CHECK_FALSE(split_in_two("1234567", first, second));
    CHECK(split_in_two("12345678", first, second));
}
