// Names shared by the SAPI 5 engine DLL, the registration tool and the tests.
#pragma once

namespace utts::sapi {

// Class id of the engine, the same in the 64-bit and in the 32-bit DLL.
inline constexpr wchar_t kEngineClsid[] = L"{80B17508-4032-403D-A8EC-6D02729A4E49}";
inline constexpr wchar_t kEngineDescription[] = L"Universal Local TTS SAPI 5 engine";

// File names of the two builds of the engine. They sit next to utts-service.exe, which is where
// the engine looks for the service when it has to start it.
inline constexpr wchar_t kEngineDll64[] = L"utts-sapi64.dll";
inline constexpr wchar_t kEngineDll32[] = L"utts-sapi32.dll";

// Every voice token this project writes starts with this, so that removing them never touches a
// voice that belongs to someone else.
inline constexpr wchar_t kTokenPrefix[] = L"UniversalTTS-";

// Values of a voice token that the engine reads. The rest of the token is standard SAPI.
inline constexpr wchar_t kTokenModel[] = L"UttsModel";
inline constexpr wchar_t kTokenVoice[] = L"UttsVoice";
inline constexpr wchar_t kTokenSampleRate[] = L"UttsSampleRate";

// Where the system looks for voices: only this key, in HKEY_LOCAL_MACHINE, is enumerated.
inline constexpr wchar_t kSystemVoiceTokens[] = L"SOFTWARE\\Microsoft\\Speech\\Voices\\Tokens";
// Tokens for development and tests, in HKEY_CURRENT_USER. No application lists them; a program
// that knows the path can open one and speak with it, which needs no administrator rights.
inline constexpr wchar_t kDevVoiceTokens[] = L"SOFTWARE\\UniversalTTS\\SAPI\\Tokens";

}  // namespace utts::sapi
