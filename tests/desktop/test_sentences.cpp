// Splitting text into the sentences the reader follows.

#include <doctest/doctest.h>

#include <QByteArray>
#include <QStringList>

#include "sentences.h"

using namespace utts::reader;

namespace {

QStringList split(const QByteArray & text) {
    QStringList sentences;
    for (const Span & span : splitSentences(text, 0, text.size())) sentences.append(QString::fromUtf8(text.mid(span.offset, span.length)));
    return sentences;
}

}  // namespace

TEST_CASE("sentences: full stops, question and exclamation marks end a sentence") {
    CHECK(split("This is the first sentence. Is this the second one? Yes, it certainly is! And a last one") ==
          QStringList{QStringLiteral("This is the first sentence."), QStringLiteral("Is this the second one?"),
                      QStringLiteral("Yes, it certainly is!"), QStringLiteral("And a last one")});
}

TEST_CASE("sentences: a full stop inside a number or a name is not an end") {
    CHECK(split("The value of pi is 3.14159 and the site is example.com today. Next sentence here.") ==
          QStringList{QStringLiteral("The value of pi is 3.14159 and the site is example.com today."),
                      QStringLiteral("Next sentence here.")});
}

TEST_CASE("sentences: abbreviations and other very short pieces stay with what follows") {
    CHECK(split("Dr. Watson came at once. No. It cannot be true, he said.") ==
          QStringList{QStringLiteral("Dr. Watson came at once."), QStringLiteral("No. It cannot be true, he said.")});
}

TEST_CASE("sentences: closing quotation marks and brackets belong to the sentence they close") {
    const QByteArray text = "He said \"come here now.\" She answered (rather slowly.) \xC2\xABNo quiero ir.\xC2\xBB Then they left.";
    CHECK(split(text) == QStringList{QStringLiteral("He said \"come here now.\""), QStringLiteral("She answered (rather slowly.)"),
                                     QString::fromUtf8("\xC2\xABNo quiero ir.\xC2\xBB"), QStringLiteral("Then they left.")});
}

TEST_CASE("sentences: ellipses and repeated marks end one sentence, not several") {
    CHECK(split("Well, I do not know... Maybe tomorrow?! Or maybe never\xE2\x80\xA6 Who can tell.") ==
          QStringList{QStringLiteral("Well, I do not know..."), QStringLiteral("Maybe tomorrow?!"),
                      QString::fromUtf8("Or maybe never\xE2\x80\xA6"), QStringLiteral("Who can tell.")});
}

TEST_CASE("sentences: a line break ends a sentence, as in headings and lists") {
    CHECK(split("A heading without a full stop\nThe paragraph under it starts here.\r\n\r\n- one item of a list\n- another item of it") ==
          QStringList{QStringLiteral("A heading without a full stop"), QStringLiteral("The paragraph under it starts here."),
                      QStringLiteral("- one item of a list"), QStringLiteral("- another item of it")});
}

TEST_CASE("sentences: Chinese and Japanese full stops need no space after them") {
    // Two sentences of six characters each: eighteen bytes, so neither is merged away.
    const QByteArray text = "\xE4\xBB\x8A\xE5\xA4\xA9\xE5\xA4\xA9\xE6\xB0\x94\xE5\xBE\x88\xE5\xA5\xBD\xE3\x80\x82"
                            "\xE6\x88\x91\xE4\xBB\xAC\xE5\x8E\xBB\xE5\x85\xAC\xE5\x9B\xAD\xE5\x90\xA7\xEF\xBC\x81";
    const std::vector<Span> spans = splitSentences(text, 0, text.size());
    REQUIRE(spans.size() == 2);
    CHECK(spans[0].offset == 0);
    CHECK(spans[0].length == 21);
    CHECK(spans[1].offset == 21);
    CHECK(spans[1].length == 21);
}

TEST_CASE("sentences: positions are relative to the whole text when only a part is split") {
    const QByteArray text = "Skipped sentence here.   Wanted sentence one.  Wanted sentence two.   Also skipped.";
    const qsizetype from = text.indexOf("Wanted");
    const qsizetype to = text.indexOf("Also");
    const std::vector<Span> spans = splitSentences(text, from, to - from);
    REQUIRE(spans.size() == 2);
    CHECK(text.mid(spans[0].offset, spans[0].length) == "Wanted sentence one.");
    CHECK(text.mid(spans[1].offset, spans[1].length) == "Wanted sentence two.");
}

TEST_CASE("sentences: nothing but white space gives nothing, and no range reaches outside the text") {
    CHECK(splitSentences("", 0, 0).empty());
    CHECK(splitSentences("  \n\t \r\n ", 0, 9).empty());
    const QByteArray text = "Short text.";
    CHECK(splitSentences(text, 500, 10).empty());
    CHECK(splitSentences(text, -5, 3).size() == 1);
    const std::vector<Span> all = splitSentences(text, 0, 100000);
    REQUIRE(all.size() == 1);
    CHECK(all[0].offset == 0);
    CHECK(all[0].length == text.size());
}

TEST_CASE("sentences: every character that is not white space is in exactly one sentence") {
    const QByteArray text = "  One sentence here.\n\nAnother one, with 2.5 numbers!  \"A quoted one?\" Ok. "
                            "\xC2\xBFY una en espa\xC3\xB1ol?   Fin";
    const std::vector<Span> spans = splitSentences(text, 0, text.size());
    QByteArray covered(text.size(), ' ');
    qsizetype previous_end = 0;
    for (const Span & span : spans) {
        REQUIRE(span.offset >= previous_end);
        REQUIRE(span.length > 0);
        REQUIRE(span.offset + span.length <= text.size());
        for (qsizetype i = span.offset; i < span.offset + span.length; ++i) covered[i] = text[i];
        previous_end = span.offset + span.length;
    }
    for (qsizetype i = 0; i < text.size(); ++i) {
        const bool space = text[i] == ' ' || text[i] == '\n';
        if (!space) CHECK(covered[i] == text[i]);
    }
}
