// Tests of the SAPI 5 engine through SAPI itself: the test creates the system's own ISpVoice,
// points it at one of our voice tokens and listens to what comes out.
//
// The engine is registered for the current user only while the tests run, with tokens outside the
// system's voice list, so nothing here needs administrator rights or shows up in other programs.
// The exception is a run with administrator rights, as on a CI machine: SAPI refuses to speak
// with a voice token of the user in such a process (E_ACCESSDENIED), so there the class and the
// tokens go to the machine's half of the registry, and whatever was there before is put back
// afterwards. The service is a private instance on its own endpoint.
//
//   UTTS_SAPI_TEST_SERVICE   path of utts-service.exe
//   UTTS_TEST_MODELS_DIR     models directory with the default model
//
// Without them only the tests that need no service run. With them, not being able to run the
// rest is a failure.

#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>

#include <windows.h>

#include <sapi.h>
#include <wrl/client.h>

#include "registry.h"
#include "speech_plan.h"
#include "support.h"
#include "utts.h"
#include "utts/sapi/ids.h"

using Microsoft::WRL::ComPtr;
using namespace utts::sapi;

namespace sapitest {

namespace {

Environment g_environment;
HANDLE g_service = nullptr;
// Where the engine class and the two test tokens are put. The first placement that SAPI really
// speaks through is used.
struct Placement {
    Scope scope;
    Store store;
    const char * name;
};
const Placement kPlacements[] = {
    {Scope::User, Store::Private, "class and tokens of the user"},
    {Scope::Machine, Store::Private, "class and tokens of the machine, tokens outside the voice list"},
    {Scope::Machine, Store::System, "class and tokens of the machine, tokens in the system's voice list"},
};
const Placement * g_placement = nullptr;
std::wstring g_previous_class;  // what was registered before the tests, to put it back
bool g_registered = false;      // the tests changed the registry and have to undo it

// The user's private tokens are in a key that 64-bit and 32-bit programs share; everything of
// the machine is kept apart for each.
View token_view(const Placement & placement) { return placement.scope == Scope::User ? View::Bits64 : kNativeView; }
const wchar_t * const kEnglishToken = L"UniversalTTS-test-english";
const wchar_t * const kSpanishToken = L"UniversalTTS-test-spanish";

std::wstring env(const wchar_t * name) {
    wchar_t value[1024];
    const DWORD length = GetEnvironmentVariableW(name, value, 1024);
    return length > 0 && length < 1024 ? std::wstring(value, length) : std::wstring();
}

std::filesystem::path program_directory() {
    wchar_t path[MAX_PATH * 4];
    const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH * 4);
    return std::filesystem::path(std::wstring(path, length)).parent_path();
}

// The first installed voice of a language, or the default voice when `language` is null.
bool pick_voice(utts_client * client, const char * language, VoiceSpec & spec) {
    utts_voice_list * list = nullptr;
    if (utts_voices(client, nullptr, language, &list) != UTTS_OK) return false;
    const utts_voice * chosen = nullptr;
    for (size_t i = 0; i < utts_voice_list_count(list); ++i) {
        const utts_voice * voice = utts_voice_list_get(list, i);
        if (!voice->installed) continue;
        if (!chosen || (voice->is_default && !chosen->is_default)) chosen = voice;
    }
    if (chosen) {
        spec.model = wide_from_utf8(chosen->model);
        spec.voice = wide_from_utf8(chosen->id);
        spec.name = L"UTTS test " + wide_from_utf8(chosen->name);
        spec.description = spec.name;
        spec.gender = L"Female";
        const LCID lcid = LocaleNameToLCID(wide_from_utf8(chosen->language).c_str(), 0);
        spec.language = lcid ? lcid : 0x409;
        spec.version = L"test";
    }
    utts_voice_list_free(list);
    return chosen != nullptr;
}

// Whether COM can create the engine in this process, which is what SAPI will do.
HRESULT create_engine() {
    CLSID clsid{};
    if (FAILED(CLSIDFromString(kEngineClsid, &clsid))) return E_INVALIDARG;
    ComPtr<IUnknown> engine;
    return CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&engine));
}

// Removes the test tokens and puts the engine class back the way the tests found it.
void unregister() {
    if (!g_registered || !g_placement) return;
    g_registered = false;
    try {
        remove_voice_token(g_placement->scope, g_placement->store, token_view(*g_placement), kEnglishToken);
        remove_voice_token(g_placement->scope, g_placement->store, token_view(*g_placement), kSpanishToken);
        if (g_previous_class.empty()) {
            unregister_engine_class(g_placement->scope, kNativeView);
        } else {
            register_engine_class(g_placement->scope, kNativeView, g_previous_class);
        }
    } catch (const std::exception & e) {
        std::fprintf(stderr, "cleaning the test registration up failed: %s\n", e.what());
    }
}

void set_up() {
    SetEnvironmentVariableW(L"UTTS_SAPI_DEBUG", L"1");  // the engine reports its failures on stderr
    const std::wstring service = env(L"UTTS_SAPI_TEST_SERVICE");
    const std::wstring models = env(L"UTTS_TEST_MODELS_DIR");
    if (service.empty() || models.empty()) {
        g_environment.reason = "UTTS_SAPI_TEST_SERVICE and UTTS_TEST_MODELS_DIR are not set";
        return;
    }
    g_environment.requested = true;
    const std::filesystem::path dll = program_directory() / (kNativeView == View::Bits64 ? kEngineDll64 : kEngineDll32);
    if (!std::filesystem::exists(dll)) {
        g_environment.reason = "the engine DLL is not next to the test program";
        return;
    }

    // A private service: the engine inside this process finds it through UTTS_ENDPOINT.
    const std::wstring endpoint = L"utts-sapi-test-" + std::to_wstring(GetCurrentProcessId());
    SetEnvironmentVariableW(L"UTTS_ENDPOINT", endpoint.c_str());
    std::wstring command = L"\"" + service + L"\" --endpoint " + endpoint + L" --no-rest --models-dir \"" + models + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(service.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr,
                        nullptr, &startup, &process)) {
        g_environment.reason = "cannot start the service (error " + std::to_string(GetLastError()) + ")";
        return;
    }
    // The service goes away with this process even when a test crashes: it is put in a job that
    // ends its processes when the last handle to it, which only this process has, is closed.
    if (const HANDLE job = CreateJobObjectW(nullptr, nullptr)) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
        AssignProcessToJobObject(job, process.hProcess);
    }
    ResumeThread(process.hThread);
    CloseHandle(process.hThread);
    g_service = process.hProcess;

    utts_connect_options options;
    utts_connect_options_init(&options);
    options.client_name = "sapi-tests";
    options.autostart = 0;
    options.timeout_ms = 20000;
    utts_client * client = nullptr;
    if (utts_connect(&options, &client) != UTTS_OK) {
        g_environment.reason = std::string("the service did not come up: ") + utts_last_error(nullptr);
        return;
    }
    VoiceSpec english;
    VoiceSpec spanish;
    const bool have_voices = pick_voice(client, "en", english) && pick_voice(client, "es", spanish);
    utts_model_list * models_list = nullptr;
    if (utts_models(client, &models_list) == UTTS_OK) {
        for (size_t i = 0; i < utts_model_list_count(models_list); ++i) {
            const utts_model * model = utts_model_list_get(models_list, i);
            if (wide_from_utf8(model->id) == english.model && model->sample_rate > 0) g_environment.sample_rate = model->sample_rate;
        }
        utts_model_list_free(models_list);
    }
    utts_disconnect(client);
    if (!have_voices) {
        g_environment.reason = "the service has no installed English and Spanish voice";
        return;
    }
    english.token = kEnglishToken;
    spanish.token = kSpanishToken;
    english.sample_rate = spanish.sample_rate = g_environment.sample_rate;

    std::string problems;
    for (const Placement & placement : kPlacements) {
        if (placement.scope == Scope::Machine && !process_is_elevated()) continue;
        g_placement = &placement;
        std::string problem;
        try {
            g_previous_class = registered_engine_path(placement.scope, kNativeView);
            g_registered = true;
            register_engine_class(placement.scope, kNativeView, dll.wstring());
            write_voice_token(placement.scope, placement.store, token_view(placement), english);
            write_voice_token(placement.scope, placement.store, token_view(placement), spanish);
            g_environment.english_token = token_id(placement.scope, placement.store, kEnglishToken);
            g_environment.spanish_token = token_id(placement.scope, placement.store, kSpanishToken);
            const HRESULT created = create_engine();
            const Spoken probe = speak(g_environment.english_token, L"Ready.");
            if (SUCCEEDED(created) && SUCCEEDED(probe.result) && !probe.samples.empty()) {
                g_environment.available = true;
                break;
            }
            char text[160];
            std::snprintf(text, sizeof(text), "creating the engine -> 0x%08lX, %s", static_cast<unsigned long>(created),
                          probe.outcome().c_str());
            problem = text;
        } catch (const std::exception & e) {
            problem = e.what();
        }
        std::printf("not usable here: %s (%s)\n", placement.name, problem.c_str());
        problems += std::string(placement.name) + ": " + problem + "; ";
        unregister();
    }
    if (!g_environment.available) {
        g_environment.reason = problems;
        return;
    }
    std::printf("registered for the tests: %s%s\n", g_placement->name,
                process_is_elevated() ? " (this process has administrator rights)" : "");
}

void tear_down() {
    unregister();
    if (!g_service) return;
    // Ask the service to stop; it is our own child, so it is ended the hard way if it will not.
    utts_connect_options options;
    utts_connect_options_init(&options);
    options.autostart = 0;
    utts_client * client = nullptr;
    if (utts_connect(&options, &client) == UTTS_OK) {
        char * answer = nullptr;
        utts_call_json(client, "shutdown", nullptr, &answer);
        utts_string_free(answer);
        utts_disconnect(client);
    }
    if (WaitForSingleObject(g_service, 10000) != WAIT_OBJECT_0) TerminateProcess(g_service, 1);
    CloseHandle(g_service);
}

}  // namespace

const Environment & environment() { return g_environment; }

int Spoken::peak() const {
    int peak = 0;
    for (const int16_t sample : samples) peak = std::max(peak, std::abs(static_cast<int>(sample)));
    return peak;
}

double Spoken::longest_silence() const {
    size_t longest = 0;
    size_t run = 0;
    for (const int16_t sample : samples) {
        run = sample == 0 ? run + 1 : 0;
        longest = std::max(longest, run);
    }
    return sample_rate > 0 ? static_cast<double>(longest) / sample_rate : 0;
}

std::vector<Event> Spoken::of(SPEVENTENUM id) const {
    std::vector<Event> matching;
    for (const Event & event : events) {
        if (event.id == id) matching.push_back(event);
    }
    return matching;
}

Spoken speak(const std::wstring & token_id, const std::wstring & text, const SpeakOptions & options) {
    Spoken spoken;
    spoken.sample_rate = options.output_sample_rate > 0 ? options.output_sample_rate : g_environment.sample_rate;

    ComPtr<ISpObjectToken> token;
    spoken.stage = "creating SpObjectToken";
    spoken.result = CoCreateInstance(__uuidof(SpObjectToken), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&token));
    if (FAILED(spoken.result)) return spoken;
    spoken.stage = "ISpObjectToken::SetId";
    spoken.result = token->SetId(nullptr, token_id.c_str(), FALSE);
    if (FAILED(spoken.result)) return spoken;

    ComPtr<ISpVoice> voice;
    spoken.stage = "creating SpVoice";
    spoken.result = CoCreateInstance(__uuidof(SpVoice), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&voice));
    if (FAILED(spoken.result)) return spoken;
    spoken.stage = "ISpVoice::SetVoice";
    spoken.result = voice->SetVoice(token.Get());
    if (FAILED(spoken.result)) return spoken;

    ComPtr<IStream> memory;
    CreateStreamOnHGlobal(nullptr, TRUE, &memory);
    ComPtr<ISpStream> stream;
    spoken.stage = "creating SpStream";
    spoken.result = CoCreateInstance(__uuidof(SpStream), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&stream));
    if (FAILED(spoken.result)) return spoken;
    WAVEFORMATEX format{};
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = 1;
    format.nSamplesPerSec = static_cast<DWORD>(spoken.sample_rate);
    format.wBitsPerSample = 16;
    format.nBlockAlign = 2;
    format.nAvgBytesPerSec = format.nSamplesPerSec * 2;
    spoken.stage = "ISpStream::SetBaseStream";
    spoken.result = stream->SetBaseStream(memory.Get(), SPDFID_WaveFormatEx, &format);
    if (FAILED(spoken.result)) return spoken;
    spoken.stage = "ISpVoice::SetOutput";
    spoken.result = voice->SetOutput(stream.Get(), FALSE);
    if (FAILED(spoken.result)) return spoken;
    spoken.stage = "ISpVoice::Speak";

    const ULONGLONG interest = SPFEI(SPEI_START_INPUT_STREAM) | SPFEI(SPEI_END_INPUT_STREAM) | SPFEI(SPEI_WORD_BOUNDARY) |
                               SPFEI(SPEI_SENTENCE_BOUNDARY) | SPFEI(SPEI_TTS_BOOKMARK);
    voice->SetInterest(interest, interest);
    voice->SetRate(options.rate);
    voice->SetVolume(options.volume);

    const auto start = std::chrono::steady_clock::now();
    if (options.stop_after_ms > 0) {
        spoken.result = voice->Speak(text.c_str(), options.flags | SPF_ASYNC, nullptr);
        std::this_thread::sleep_for(std::chrono::milliseconds(options.stop_after_ms));
        const auto stop = std::chrono::steady_clock::now();
        voice->Speak(nullptr, SPF_PURGEBEFORESPEAK, nullptr);
        voice->WaitUntilDone(30000);
        if (options.stop_ms) {
            *options.stop_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - stop).count();
        }
    } else {
        spoken.result = voice->Speak(text.c_str(), options.flags, nullptr);
    }
    spoken.elapsed_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

    for (;;) {
        SPEVENT raw[32];
        ULONG fetched = 0;
        if (FAILED(voice->GetEvents(32, raw, &fetched)) || fetched == 0) break;
        for (ULONG i = 0; i < fetched; ++i) {
            Event event;
            event.id = static_cast<SPEVENTENUM>(raw[i].eEventId);
            event.audio_offset = raw[i].ullAudioStreamOffset;
            event.wparam = raw[i].wParam;
            event.lparam = raw[i].lParam;
            if (raw[i].elParamType == SPET_LPARAM_IS_STRING || raw[i].elParamType == SPET_LPARAM_IS_POINTER) {
                if (raw[i].elParamType == SPET_LPARAM_IS_STRING && raw[i].lParam) {
                    event.text = reinterpret_cast<const wchar_t *>(raw[i].lParam);
                }
                CoTaskMemFree(reinterpret_cast<void *>(raw[i].lParam));
            } else if (raw[i].elParamType == SPET_LPARAM_IS_TOKEN || raw[i].elParamType == SPET_LPARAM_IS_OBJECT) {
                if (raw[i].lParam) reinterpret_cast<IUnknown *>(raw[i].lParam)->Release();
            }
            spoken.events.push_back(std::move(event));
        }
    }

    // Detach the voice from the stream before reading what it wrote.
    voice->SetOutput(nullptr, FALSE);
    voice.Reset();
    STATSTG stat{};
    memory->Stat(&stat, STATFLAG_NONAME);
    const LARGE_INTEGER zero{};
    memory->Seek(zero, STREAM_SEEK_SET, nullptr);
    spoken.samples.resize(static_cast<size_t>(stat.cbSize.QuadPart / 2));
    ULONG read = 0;
    if (!spoken.samples.empty()) {
        memory->Read(spoken.samples.data(), static_cast<ULONG>(spoken.samples.size() * 2), &read);
        spoken.samples.resize(read / 2);
    }
    return spoken;
}

}  // namespace sapitest

int main(int argc, char ** argv) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    sapitest::set_up();
    const sapitest::Environment & environment = sapitest::environment();
    if (!environment.available) {
        std::printf("%s: the tests that speak through SAPI %s: %s\n", environment.requested ? "ERROR" : "NOTE",
                    environment.requested ? "cannot run" : "are skipped", environment.reason.c_str());
    }
    int result = 1;
    {
        doctest::Context context(argc, argv);
        result = context.run();
    }
    if (environment.requested && !environment.available) result = 1;
    sapitest::tear_down();
    CoUninitialize();
    return result;
}
