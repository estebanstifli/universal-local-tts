// What Speech Dispatcher hands to an output module is SSML: the text wrapped in <speak>, with
// the characters < > & escaped and a <mark/> after each sentence. This turns it into what the
// module does with it: text to speak and marks to report, in order.
//
// Nothing here touches the service or the protocol, so all of it is unit-tested.
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace utts::speechd {

struct Step {
    enum class Kind { Text, Mark };
    Kind kind = Kind::Text;
    std::string text;  // the text to speak, or the name of the mark
};

// The steps of a message. Tags other than <mark> are dropped and their content kept; entities
// are decoded; text that is only white space is not a step.
std::vector<Step> parse_ssml(std::string_view ssml);

// The text of a message with its markup gone, for messages that are spoken in one piece.
std::string plain_text(std::string_view ssml);

}  // namespace utts::speechd
