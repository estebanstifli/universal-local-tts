// What the SAPI tests share: the service and registration they run against, and a helper that
// speaks through the real SAPI voice object into memory.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include <windows.h>

#include <sapi.h>

namespace sapitest {

// Set up once in main(). When `available` is false the tests that need the service are skipped
// and `reason` says why. When they were asked for (`requested`), that is a failure of the run.
struct Environment {
    bool requested = false;
    bool available = false;
    std::string reason;
    std::wstring english_token;  // token ids, as SAPI wants them
    std::wstring spanish_token;
    int sample_rate = 24000;
};
const Environment & environment();

struct Event {
    SPEVENTENUM id = SPEI_UNDEFINED;
    ULONGLONG audio_offset = 0;  // bytes into the audio of that Speak call
    WPARAM wparam = 0;
    LPARAM lparam = 0;
    std::wstring text;           // for bookmarks: the mark
};

struct Spoken {
    HRESULT result = E_FAIL;
    const char * stage = "nothing";  // what `result` is the result of
    std::vector<int16_t> samples;
    std::vector<Event> events;
    int sample_rate = 0;
    double elapsed_ms = 0;

    double seconds() const { return sample_rate > 0 ? static_cast<double>(samples.size()) / sample_rate : 0; }
    int peak() const;
    // The longest run of consecutive zero samples, in seconds.
    double longest_silence() const;
    std::vector<Event> of(SPEVENTENUM id) const;
    // For failure messages: the stage and its HRESULT.
    std::string outcome() const {
        char text[96];
        std::snprintf(text, sizeof(text), "%s -> 0x%08lX", stage, static_cast<unsigned long>(result));
        return text;
    }
};

struct SpeakOptions {
    DWORD flags = SPF_DEFAULT;
    long rate = 0;              // ISpVoice::SetRate
    USHORT volume = 100;        // ISpVoice::SetVolume
    int output_sample_rate = 0; // 0: the voice's own rate
    // When positive: speak asynchronously, stop after this many milliseconds, and report how
    // long stopping took in `stop_ms`.
    int stop_after_ms = 0;
    double * stop_ms = nullptr;
};

// Speaks `text` with the voice behind `token_id` through ISpVoice, into a memory stream.
Spoken speak(const std::wstring & token_id, const std::wstring & text, const SpeakOptions & options = {});

}  // namespace sapitest
