// What the macOS voices make of the markup the system hands them: no macOS needed for it.
#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "speech_request.h"

using namespace utts::macvoices;

namespace {

std::string describe(const std::vector<Step> & steps) {
    std::string out;
    for (const Step & step : steps) {
        if (!out.empty()) out += " | ";
        if (step.kind == Step::Kind::Silence) {
            out += "silence " + std::to_string(step.silence_ms);
        } else {
            out += "[" + step.text + "]";
            if (step.speed != 1.0f) out += " x" + std::to_string(static_cast<int>(step.speed * 100 + 0.5f));
            if (step.volume != 1.0f) out += " v" + std::to_string(static_cast<int>(step.volume * 100 + 0.5f));
        }
    }
    return out;
}

}  // namespace

TEST_CASE("macvoices: what the say command sends is one stretch of text") {
    // As measured on macOS 15: the text in a <prosody> without attributes.
    CHECK(describe(plan_speech("<speak><prosody>Hello from the probe.</prosody></speak>")) == "[Hello from the probe.]");
    CHECK(plan_speech("<speak></speak>").empty());
    CHECK(plan_speech("<speak>  \n </speak>").empty());
    CHECK(plan_speech("").empty());
}

TEST_CASE("macvoices: entities, comments and character data are text, and unknown tags are dropped") {
    CHECK(describe(plan_speech("<?xml version=\"1.0\"?><speak version=\"1.1\" xml:lang=\"en-US\">Tom &amp; Jerry &lt;3 "
                               "caf&#233; &#x4e2d;<!-- not spoken --> and <![CDATA[a < b & c]]>.</speak>")) ==
          "[Tom & Jerry <3 caf\xC3\xA9 \xE4\xB8\xAD and a < b & c.]");
    CHECK(describe(plan_speech("<speak><voice name=\"x\"><emphasis level=\"strong\">Really</emphasis> good, <lang xml:lang=\"es\">amigo</lang>.</voice></speak>")) ==
          "[Really good, amigo.]");
    CHECK(describe(plan_speech("<speak>one<mark name=\"m\"/>two</speak>")) == "[onetwo]");
    // Text that was never escaped is spoken as it is.
    CHECK(describe(plan_speech("a < b and R&D")) == "[a < b and R&D]");
}

TEST_CASE("macvoices: the rate and the volume of a prosody tag apply to what is inside it") {
    CHECK(describe(plan_speech("<speak>Before. <prosody rate=\"150%\">Quick.</prosody> After.</speak>")) ==
          "[Before. ] | [Quick.] x150 | [ After.]");
    CHECK(describe(plan_speech("<speak><prosody rate=\"slow\" volume=\"soft\">Quiet <prosody rate=\"200%\">and odd</prosody> words</prosody></speak>")) ==
          "[Quiet ] x75 v50 | [and odd] x150 v50 | [ words] x75 v50");
    // The same rate on both sides of a tag is one request: the service sees whole sentences.
    CHECK(describe(plan_speech("<speak><prosody rate=\"fast\">One <emphasis>two</emphasis></prosody><prosody rate=\"fast\"> three.</prosody></speak>")) ==
          "[One two three.] x150");
    // A tag that is never closed lasts to the end; a closing tag with no opening one is nothing.
    CHECK(describe(plan_speech("<speak><prosody rate=\"x-slow\">slow and never closed")) == "[slow and never closed] x50");
    CHECK(describe(plan_speech("<speak>a</prosody> b</speak>")) == "[a b]");
    // Closing an outer tag closes what was left open inside it.
    CHECK(describe(plan_speech("<speak><p><prosody volume=\"x-loud\">loud</p> normal</speak>")) == "[loud] v200 | [  normal]");
}

TEST_CASE("macvoices: rates are names, percentages, changes or plain numbers") {
    CHECK(apply_rate("", 1.0f) == doctest::Approx(1.0f));
    CHECK(apply_rate("medium", 1.5f) == doctest::Approx(1.5f));
    CHECK(apply_rate("x-slow", 1.0f) == doctest::Approx(0.5f));
    CHECK(apply_rate("slow", 1.0f) == doctest::Approx(0.75f));
    CHECK(apply_rate("Fast", 1.0f) == doctest::Approx(1.5f));
    CHECK(apply_rate("x-fast", 1.0f) == doctest::Approx(2.0f));
    CHECK(apply_rate("150%", 1.0f) == doctest::Approx(1.5f));
    CHECK(apply_rate(" 80 % ", 1.0f) == doctest::Approx(0.8f));
    CHECK(apply_rate("+20%", 1.0f) == doctest::Approx(1.2f));
    CHECK(apply_rate("-10%", 2.0f) == doctest::Approx(1.8f));
    CHECK(apply_rate("1.5", 1.0f) == doctest::Approx(1.5f));
    CHECK(apply_rate("1000%", 1.0f) == doctest::Approx(4.0f));
    CHECK(apply_rate("1%", 1.0f) == doctest::Approx(0.25f));
    // What cannot be read changes nothing.
    CHECK(apply_rate("quickly", 1.3f) == doctest::Approx(1.3f));
    CHECK(apply_rate("-100%", 1.3f) == doctest::Approx(1.3f));
    CHECK(apply_rate("0", 1.3f) == doctest::Approx(1.3f));
    CHECK(apply_rate("+2st", 1.3f) == doctest::Approx(1.3f));
    CHECK(apply_rate("nan", 1.3f) == doctest::Approx(1.3f));
}

TEST_CASE("macvoices: volumes are names, decibels, percentages or numbers up to 100") {
    CHECK(apply_volume("", 1.0f) == doctest::Approx(1.0f));
    CHECK(apply_volume("silent", 1.0f) == doctest::Approx(0.0f));
    CHECK(apply_volume("x-soft", 1.0f) == doctest::Approx(0.25f));
    CHECK(apply_volume("soft", 1.0f) == doctest::Approx(0.5f));
    CHECK(apply_volume("loud", 1.0f) == doctest::Approx(1.5f));
    CHECK(apply_volume("x-loud", 1.0f) == doctest::Approx(2.0f));
    CHECK(apply_volume("-6dB", 1.0f) == doctest::Approx(0.501f).epsilon(0.01));
    CHECK(apply_volume("+6dB", 1.0f) == doctest::Approx(1.995f).epsilon(0.01));
    CHECK(apply_volume("+20dB", 1.0f) == doctest::Approx(2.0f));
    CHECK(apply_volume("50", 1.0f) == doctest::Approx(0.5f));
    CHECK(apply_volume("0", 1.0f) == doctest::Approx(0.0f));
    CHECK(apply_volume("50%", 1.0f) == doctest::Approx(0.5f));
    CHECK(apply_volume("-25%", 1.0f) == doctest::Approx(0.75f));
    CHECK(apply_volume("deafening", 0.7f) == doctest::Approx(0.7f));
    CHECK(apply_volume("-200%", 0.7f) == doctest::Approx(0.7f));
}

TEST_CASE("macvoices: a break is a silence, and paragraphs and sentences keep their words apart") {
    CHECK(describe(plan_speech("<speak>One.<break time=\"500ms\"/>Two.<break time=\"1.5s\"/><break time=\"250\"/>Three.</speak>")) ==
          "[One.] | silence 500 | [Two.] | silence 1750 | [Three.]");
    CHECK(describe(plan_speech("<speak>One<break strength=\"none\"/>two<break strength=\"x-weak\"/>three</speak>")) == "[One two three]");
    CHECK(describe(plan_speech("<speak>A<break/>B<break strength=\"weak\"/>C<break strength=\"strong\"/>D<break strength=\"x-strong\"/>E</speak>")) ==
          "[A] | silence 400 | [B] | silence 200 | [C] | silence 700 | [D] | silence 1000 | [E]");
    // No silence is longer than ten seconds, however it is asked for.
    CHECK(describe(plan_speech("<speak>A<break time=\"3600s\"/><break time=\"9s\"/>B</speak>")) == "[A] | silence 10000 | [B]");
    CHECK(describe(plan_speech("<speak>A<break time=\"soon\"/>B<break time=\"-2s\"/>C</speak>")) == "[A B C]");
    CHECK(describe(plan_speech("<speak><p><s>First sentence</s><s>Second one</s></p><p>Another paragraph</p></speak>")) ==
          "[  First sentence  Second one   Another paragraph ]");
}

TEST_CASE("macvoices: substitutions, descriptions and spelled text") {
    CHECK(describe(plan_speech("<speak>The <sub alias=\"World Wide Web Consortium\">W3C</sub> says <desc>a picture</desc>so.</speak>")) ==
          "[The World Wide Web Consortium says so.]");
    CHECK(describe(plan_speech("<speak>Spell <say-as interpret-as=\"characters\">caf\xC3\xA9 ok</say-as> and say <say-as interpret-as=\"date\">2026</say-as>.</speak>")) ==
          "[Spell c, a, f, \xC3\xA9, o, k,  and say 2026.]");
    // A break inside what is not spoken is not a silence either.
    CHECK(describe(plan_speech("<speak>A<sub alias=\"B\">x<break time=\"1s\"/>y</sub>C</speak>")) == "[ABC]");
}
