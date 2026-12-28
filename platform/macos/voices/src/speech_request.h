// What macOS hands to a voice is SSML: the text in <speak>, with the rate and the volume the
// person chose in <prosody>, and whatever markup an application wrote itself. This turns it
// into what the voice does with it: stretches of text to send to the service, each with its
// speed and volume, and silences.
//
// Nothing here touches macOS or the service, so all of it is unit-tested on every platform.
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace utts::macvoices {

struct Step {
    enum class Kind { Speak, Silence };
    Kind kind = Kind::Speak;
    std::string text;         // Speak: the text, UTF-8
    float speed = 1.0f;       // Speak: a multiplier of the voice's own rate
    float volume = 1.0f;      // Speak: a multiplier, 0 to 2
    unsigned silence_ms = 0;  // Silence
};

// The steps of a request. Text that shares its speed and volume is one step, so that the
// service sees whole sentences and not the pieces a tag cut them into. Tags that are not known
// are dropped and their content kept; text that is only white space is not a step.
std::vector<Step> plan_speech(std::string_view ssml);

// The value of a rate attribute as a multiplier of `current`: a name (x-slow to x-fast), a
// percentage ("150%"), a change ("+20%", "-10%") or a plain number ("1.5"). What cannot be
// read leaves the rate as it is. The result is kept between 0.25 and 4.
float apply_rate(std::string_view value, float current);

// The value of a volume attribute as a multiplier of `current`: a name (silent to x-loud), a
// change in decibels ("+6dB"), a percentage or a number from 0 to 100. Kept between 0 and 2.
float apply_volume(std::string_view value, float current);

}  // namespace utts::macvoices
