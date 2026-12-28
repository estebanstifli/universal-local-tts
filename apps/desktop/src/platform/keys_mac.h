// macOS: which key of the keyboard types a character.
#pragma once

namespace utts::reader {

// The virtual key code of the key that types `character` (a lowercase letter or a digit) with
// nothing else held, on the keyboard layout in use; -1 when no key does. A layout that types
// another script is asked through the Latin one that goes with it. On the main thread only: the
// system's keyboard services work nowhere else.
int macKeyForCharacter(char16_t character);

// The same on a keyboard with the U.S. layout, which is what the key codes are named after.
int macAnsiKeyForCharacter(char16_t character);

}  // namespace utts::reader
