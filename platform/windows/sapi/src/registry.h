// What the engine needs in the registry: its COM class and one token per voice. Used by the DLL
// (regsvr32), by the registration tool and by the tests.
#pragma once

#include <string>
#include <vector>

#include <windows.h>

namespace utts::sapi {

// Machine: HKEY_LOCAL_MACHINE, where the system looks for voices; needs administrator rights.
// User: HKEY_CURRENT_USER, for development and tests. The class works for the user's own
// processes; the tokens live outside the system's voice list and have to be opened by path.
enum class Scope { Machine, User };

// The 64-bit and the 32-bit halves of the registry, which 64-bit Windows keeps apart for COM
// classes and for the system's voice tokens.
enum class View { Bits64, Bits32 };

#if defined(_WIN64)
inline constexpr View kNativeView = View::Bits64;
#else
inline constexpr View kNativeView = View::Bits32;
#endif

struct VoiceSpec {
    std::wstring token;        // key name, starts with kTokenPrefix
    std::wstring name;         // the name applications select the voice by; unique
    std::wstring description;  // what voice lists show: the name and the language
    std::wstring model;
    std::wstring voice;
    std::wstring gender;       // "Female", "Male" or empty
    LCID language = 0x409;
    int sample_rate = 24000;
    std::wstring version;
};

// All of these throw std::runtime_error with a message that names the key and the system error.

void register_engine_class(Scope scope, View view, const std::wstring & dll_path);
void unregister_engine_class(Scope scope, View view);
// The DLL the class points to, or an empty string when the class is not registered there.
std::wstring registered_engine_path(Scope scope, View view);

void write_voice_token(Scope scope, View view, const VoiceSpec & voice);
// Removes one voice token of this project, if it is there.
void remove_voice_token(Scope scope, View view, const std::wstring & token);
// Removes every voice token of this project and returns how many there were.
size_t remove_voice_tokens(Scope scope, View view);

struct RegisteredVoice {
    std::wstring token;
    std::wstring description;
    std::wstring id;  // the full token id, as SAPI wants it
};
std::vector<RegisteredVoice> list_voice_tokens(Scope scope, View view);

// The id SAPI uses for a token: its registry path, e.g. "HKEY_LOCAL_MACHINE\SOFTWARE\...".
std::wstring token_id(Scope scope, const std::wstring & token);

// A key name made of a model and a voice id, e.g. "UniversalTTS-kokoro-82m-af_heart".
std::wstring token_name(const std::wstring & model, const std::wstring & voice);

// True when this process runs with administrator rights. Such a process may write the machine's
// half of the registry, and COM hides the classes of Scope::User from it.
bool process_is_elevated();

}  // namespace utts::sapi
