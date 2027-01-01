// utts-sapi: makes the voices of the TTS service available to Windows SAPI 5 applications, and
// removes them again.
//
// The system only lists voices found under HKEY_LOCAL_MACHINE, so a normal registration needs
// administrator rights. The tool asks the service which voices exist while it still runs as the
// user, and then hands that list to an elevated copy of itself, which does nothing but write the
// registry.
//
// Exit codes: 0 done, 1 failed, 2 wrong usage, 3 administrator rights were declined.

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <windows.h>

#include <shellapi.h>

#include <nlohmann/json.hpp>

#include "../common/args.h"
#include "registry.h"
#include "speech_plan.h"
#include "utts.h"
#include "utts/sapi/ids.h"

using namespace utts;
using namespace utts::sapi;
using json = nlohmann::json;

namespace {

constexpr int kExitFailed = 1;
constexpr int kExitUsage = 2;
constexpr int kExitDeclined = 3;
// Only from the elevated half, which has no other way to report: it runs on a hidden console, and
// it writes nothing but the registry.
constexpr int kExitBadPlan = 4;
constexpr int kExitRegistry = 5;

constexpr uintmax_t kMaxPlanBytes = 1024 * 1024;

void usage() {
    std::printf(
        "utts-sapi " UTTS_VERSION_STRING " - Universal Local TTS voices for Windows SAPI 5\n"
        "\n"
        "Usage: utts-sapi <command> [options]\n"
        "\n"
        "  register            Add the service's voices to the system's SAPI 5 voice list\n"
        "      --language <tags>   Only voices of these languages, e.g. es,en-GB\n"
        "      --voice <ids>       Only these voices, e.g. af_heart,ef_dora\n"
        "      --dev               For this user only and outside the system's voice list: needs no\n"
        "                          administrator rights, and only programs that open a voice by its\n"
        "                          token id can use it, and only when they do not run as\n"
        "                          administrator. Meant for tests.\n"
        "      --endpoint <name>   Ask a service on a non-default endpoint\n"
        "  unregister [--dev]  Remove the voices and the engine\n"
        "  list                Show what is registered\n"
        "\n"
        "register and unregister ask for administrator rights (one UAC prompt) unless --dev is given.\n"
        "The engine DLLs, utts-sapi64.dll and utts-sapi32.dll, must sit next to this program.\n");
}

std::filesystem::path program_path() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (length < path.size()) {
            path.resize(length);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

std::vector<std::string> split(const std::string & list) {
    std::vector<std::string> parts;
    std::stringstream stream(list);
    for (std::string part; std::getline(stream, part, ',');) {
        if (!part.empty()) parts.push_back(part);
    }
    return parts;
}

std::string lower(std::string text) {
    for (char & c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return text;
}

// "es" matches "es-ES"; "en-GB" matches only itself.
bool language_matches(const std::string & voice_language, const std::vector<std::string> & wanted) {
    if (wanted.empty()) return true;
    const std::string language = lower(voice_language);
    for (const std::string & tag : wanted) {
        const std::string prefix = lower(tag);
        if (language == prefix || language.rfind(prefix + "-", 0) == 0) return true;
    }
    return false;
}

std::wstring language_display_name(const std::wstring & tag) {
    wchar_t name[128];
    if (GetLocaleInfoEx(tag.c_str(), LOCALE_SENGLISHDISPLAYNAME, name, 128) > 0) return name;
    return tag;
}

struct Selection {
    std::vector<std::string> languages;
    std::vector<std::string> voices;
    std::string endpoint;
};

// Asks the service for its installed voices and describes each as a SAPI voice.
std::vector<VoiceSpec> voices_from_service(const Selection & selection) {
    utts_connect_options options;
    utts_connect_options_init(&options);
    options.client_name = "utts-sapi";
    if (!selection.endpoint.empty()) options.endpoint = selection.endpoint.c_str();
    utts_client * client = nullptr;
    if (utts_connect(&options, &client) != UTTS_OK) {
        throw std::runtime_error(std::string("cannot reach the TTS service: ") + utts_last_error(nullptr));
    }

    struct Model {
        std::string name;
        int sample_rate = 24000;
    };
    std::map<std::string, Model> models;
    utts_model_list * model_list = nullptr;
    if (utts_models(client, &model_list) == UTTS_OK) {
        for (size_t i = 0; i < utts_model_list_count(model_list); ++i) {
            const utts_model * model = utts_model_list_get(model_list, i);
            models[model->id] = Model{model->name, model->sample_rate > 0 ? model->sample_rate : 24000};
        }
        utts_model_list_free(model_list);
    }

    utts_voice_list * voice_list = nullptr;
    if (utts_voices(client, nullptr, nullptr, &voice_list) != UTTS_OK) {
        const std::string message = utts_last_error(client);
        utts_disconnect(client);
        throw std::runtime_error("cannot list the voices: " + message);
    }
    const std::set<std::string> wanted_voices(selection.voices.begin(), selection.voices.end());
    std::vector<VoiceSpec> voices;
    for (size_t i = 0; i < utts_voice_list_count(voice_list); ++i) {
        const utts_voice * voice = utts_voice_list_get(voice_list, i);
        if (!voice->installed) continue;
        // The voices the service has from Windows itself are in the system's list already.
        if (std::string(voice->model) == "system-voices") continue;
        if (!wanted_voices.empty() && !wanted_voices.count(voice->id)) continue;
        if (!language_matches(voice->language, selection.languages)) continue;

        const Model model = models.count(voice->model) ? models[voice->model] : Model{voice->model, 24000};
        const std::wstring language = wide_from_utf8(voice->language);
        VoiceSpec spec;
        spec.model = wide_from_utf8(voice->model);
        spec.voice = wide_from_utf8(voice->id);
        spec.token = token_name(spec.model, spec.voice);
        spec.name = L"UTTS " + wide_from_utf8(model.name) + L" " + wide_from_utf8(voice->name);
        spec.description = spec.name + L" - " + language_display_name(language);
        const std::string gender = lower(voice->gender);
        spec.gender = gender == "female" ? L"Female" : gender == "male" ? L"Male" : L"";
        // SAPI voices carry the locale of a place. A tag that names only a language, as a voice
        // that is not of any one country has, becomes that language's usual locale: es, es-ES.
        wchar_t specific[LOCALE_NAME_MAX_LENGTH] = L"";
        const bool neutral = language.find_first_of(L"-_") == std::wstring::npos;
        const bool resolved = neutral && ResolveLocaleName(language.c_str(), specific, LOCALE_NAME_MAX_LENGTH) > 0 && specific[0];
        const LCID lcid = LocaleNameToLCID(resolved ? specific : language.c_str(), 0);
        spec.language = lcid != 0 && lcid != LOCALE_CUSTOM_UNSPECIFIED ? lcid : 0x409;
        spec.sample_rate = model.sample_rate;
        spec.version = wide_from_utf8(UTTS_VERSION_STRING);
        voices.push_back(std::move(spec));
    }
    utts_voice_list_free(voice_list);
    utts_disconnect(client);

    // Programs choose a voice by its name. A voice the service lists once for each language it
    // speaks has the same name every time, so those get their language added.
    std::map<std::wstring, int> uses;
    for (const VoiceSpec & voice : voices) ++uses[voice.name];
    for (VoiceSpec & voice : voices) {
        if (uses[voice.name] < 2) continue;
        wchar_t language[128] = L"";
        if (GetLocaleInfoW(voice.language, LOCALE_SENGLISHLANGUAGENAME, language, 128) > 0) {
            voice.name += std::wstring(L" ") + language;
        } else {
            voice.name += L" " + voice.voice;
        }
    }
    return voices;
}

json to_json(const std::vector<VoiceSpec> & voices) {
    json list = json::array();
    for (const VoiceSpec & voice : voices) {
        list.push_back({{"token", utf8_from_wide(voice.token)},
                        {"name", utf8_from_wide(voice.name)},
                        {"description", utf8_from_wide(voice.description)},
                        {"model", utf8_from_wide(voice.model)},
                        {"voice", utf8_from_wide(voice.voice)},
                        {"gender", utf8_from_wide(voice.gender)},
                        {"language", voice.language},
                        {"sample_rate", voice.sample_rate},
                        {"version", utf8_from_wide(voice.version)}});
    }
    return json{{"voices", list}};
}

// The plan file was written by an unelevated process and is read by an elevated one, so nothing
// in it is trusted beyond being the text of a voice: bounded strings, a token name that
// write_voice_token checks again, and numbers within range. What the elevated half registers as
// code, the engine DLLs, never comes from the plan: it is whatever sits next to this program.
std::vector<VoiceSpec> from_json(const json & plan) {
    const auto text = [](const json & entry, const char * key) {
        const std::string value = entry.at(key).get<std::string>();
        if (value.size() > 200) throw std::runtime_error(std::string("the plan has an oversized ") + key);
        return wide_from_utf8(value);
    };
    std::vector<VoiceSpec> voices;
    for (const json & entry : plan.at("voices")) {
        VoiceSpec voice;
        voice.token = text(entry, "token");
        voice.name = text(entry, "name");
        voice.description = text(entry, "description");
        voice.model = text(entry, "model");
        voice.voice = text(entry, "voice");
        voice.gender = text(entry, "gender");
        voice.version = text(entry, "version");
        voice.language = static_cast<LCID>(entry.at("language").get<unsigned>() & 0xFFFFF);
        voice.sample_rate = entry.at("sample_rate").get<int>();
        if (voice.sample_rate < 8000 || voice.sample_rate > 192000) throw std::runtime_error("the plan has a bad sample rate");
        if (voices.size() >= 2000) throw std::runtime_error("the plan has too many voices");
        voices.push_back(std::move(voice));
    }
    return voices;
}

struct Dlls {
    std::filesystem::path bits64;
    std::filesystem::path bits32;
    bool has64 = false;
    bool has32 = false;
};

Dlls find_dlls() {
    Dlls dlls;
    const std::filesystem::path directory = program_path().parent_path();
    dlls.bits64 = directory / kEngineDll64;
    dlls.bits32 = directory / kEngineDll32;
    std::error_code ec;
    dlls.has64 = std::filesystem::exists(dlls.bits64, ec);
    dlls.has32 = std::filesystem::exists(dlls.bits32, ec);
    return dlls;
}

// Registers the engine and the voices in one scope. With Scope::Machine this must run elevated.
void write_registration(Scope scope, const std::vector<VoiceSpec> & voices) {
    const Dlls dlls = find_dlls();
    if (!dlls.has64 && !dlls.has32) {
        throw std::runtime_error("no engine DLL next to utts-sapi.exe; build them with scripts\\build-sapi.ps1");
    }
    struct Half {
        View view;
        bool present;
        const std::filesystem::path & dll;
    };
    for (const Half & half : {Half{View::Bits64, dlls.has64, dlls.bits64}, Half{View::Bits32, dlls.has32, dlls.bits32}}) {
        if (half.present) {
            register_engine_class(scope, half.view, half.dll.wstring());
        } else {
            unregister_engine_class(scope, half.view);
        }
    }
    if (scope == Scope::Machine) {
        // The system keeps a separate voice list for 64-bit and for 32-bit applications.
        for (const Half & half : {Half{View::Bits64, dlls.has64, dlls.bits64}, Half{View::Bits32, dlls.has32, dlls.bits32}}) {
            remove_voice_tokens(scope, half.view);
            if (!half.present) continue;
            for (const VoiceSpec & voice : voices) write_voice_token(scope, half.view, voice);
        }
    } else {
        // Development tokens live in a key that both kinds of application see.
        remove_voice_tokens(scope, View::Bits64);
        for (const VoiceSpec & voice : voices) write_voice_token(scope, View::Bits64, voice);
    }
}

void remove_registration(Scope scope) {
    for (const View view : {View::Bits64, View::Bits32}) {
        remove_voice_tokens(scope, view);
        unregister_engine_class(scope, view);
    }
}

// Runs this program again with administrator rights and waits for it.
int run_elevated(const std::wstring & arguments) {
    const std::wstring program = program_path().wstring();
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS;
    info.lpVerb = L"runas";
    info.lpFile = program.c_str();
    info.lpParameters = arguments.c_str();
    info.nShow = SW_HIDE;
    if (!ShellExecuteExW(&info) || !info.hProcess) {
        if (GetLastError() == ERROR_CANCELLED) {
            std::fprintf(stderr, "utts-sapi: administrator rights were not granted; nothing was changed.\n");
            return kExitDeclined;
        }
        std::fprintf(stderr, "utts-sapi: cannot ask for administrator rights (error %lu)\n", GetLastError());
        return kExitFailed;
    }
    WaitForSingleObject(info.hProcess, INFINITE);
    DWORD code = kExitFailed;
    GetExitCodeProcess(info.hProcess, &code);
    CloseHandle(info.hProcess);
    if (code == kExitBadPlan) {
        std::fprintf(stderr, "utts-sapi: the elevated step rejected the list of voices; nothing was changed.\n");
    } else if (code != 0) {
        std::fprintf(stderr,
                     "utts-sapi: the elevated step could not write the registry. Running this command from a\n"
                     "prompt opened as administrator shows the reason.\n");
    }
    return static_cast<int>(code);
}

std::filesystem::path temp_file(const wchar_t * suffix) {
    wchar_t directory[MAX_PATH + 1];
    GetTempPathW(MAX_PATH + 1, directory);
    return std::filesystem::path(directory) /
           (L"utts-sapi-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()) + suffix);
}

// The elevated half: `utts-sapi apply <plan>` and `utts-sapi remove`. It reads one file, writes
// the registry and reports through its exit code alone, so that whoever started it cannot make
// an administrator process write a file of their choosing.
int elevated_step(const std::string & command, apps::ArgReader & args) {
    std::vector<VoiceSpec> voices;
    if (command == "apply") {
        bool ok = true;
        const std::filesystem::path plan = apps::utf8_path(args.value(ok));
        if (!ok) return kExitUsage;
        try {
            std::error_code ec;
            const uintmax_t size = std::filesystem::file_size(plan, ec);
            if (ec || size > kMaxPlanBytes) throw std::runtime_error("the plan file is missing or too large");
            std::ifstream file(plan, std::ios::binary);
            if (!file) throw std::runtime_error("cannot read the plan file");
            voices = from_json(json::parse(file));
        } catch (const std::exception & e) {
            std::fprintf(stderr, "utts-sapi: %s\n", e.what());
            return kExitBadPlan;
        }
    }
    try {
        if (command == "apply") {
            write_registration(Scope::Machine, voices);
        } else {
            remove_registration(Scope::Machine);
        }
        return 0;
    } catch (const std::exception & e) {
        std::fprintf(stderr, "utts-sapi: %s\n", e.what());
        return kExitRegistry;
    }
}

// True when this process, running without administrator rights, can create files in `directory`.
bool can_write_to(const std::filesystem::path & directory) {
    const std::filesystem::path probe =
        directory / (L".utts-sapi-probe-" + std::to_wstring(GetCurrentProcessId()) + L".tmp");
    const HANDLE file = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                    FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    CloseHandle(file);
    return true;
}

// A system-wide registration makes other users' programs, and elevated ones, load the engine DLL
// from wherever it is. From a build folder that is a convenience for the developer and a hole for
// everybody else, so it is said out loud before the administrator prompt appears.
void warn_about_writable_location() {
    const std::filesystem::path directory = program_path().parent_path();
    if (process_is_elevated() || !can_write_to(directory)) return;
    std::fprintf(stderr,
                 "utts-sapi: warning: the engine DLLs are in a folder that this account can change without\n"
                 "administrator rights:\n"
                 "  %s\n"
                 "Once registered, every program that speaks with one of these voices loads code from there,\n"
                 "including programs of other users and programs running as administrator. That is acceptable\n"
                 "on a development machine. An installed copy belongs in a folder only administrators can\n"
                 "change, such as one under Program Files.\n",
                 utf8_from_wide(directory.wstring()).c_str());
}

std::wstring quoted(const std::filesystem::path & path) { return L"\"" + path.wstring() + L"\""; }

void print_scope(const char * title, Scope scope) {
    std::printf("%s\n", title);
    for (const View view : {View::Bits64, View::Bits32}) {
        const std::wstring dll = registered_engine_path(scope, view);
        std::printf("  engine, %s-bit: %s\n", view == View::Bits64 ? "64" : "32",
                    dll.empty() ? "not registered" : utf8_from_wide(dll).c_str());
    }
    for (const View view : {View::Bits64, View::Bits32}) {
        if (scope == Scope::User && view == View::Bits32) break;  // one key for both
        const std::vector<RegisteredVoice> voices = list_voice_tokens(scope, view);
        if (scope == Scope::Machine) {
            std::printf("  voices for %s-bit applications: %zu\n", view == View::Bits64 ? "64" : "32", voices.size());
        } else {
            std::printf("  voices: %zu\n", voices.size());
        }
        for (const RegisteredVoice & voice : voices) {
            std::printf("    %s\n", utf8_from_wide(voice.description).c_str());
            if (scope == Scope::User) std::printf("      %s\n", utf8_from_wide(voice.id).c_str());
        }
    }
}

int run(apps::ArgReader & args) {
    if (args.done()) {
        usage();
        return kExitUsage;
    }
    const std::string command = args.next();
    if (command == "--help" || command == "-h" || command == "help") {
        usage();
        return 0;
    }
    if (command == "--version") {
        std::printf("utts-sapi %s\n", UTTS_VERSION_STRING);
        return 0;
    }
    if (command == "apply" || command == "remove") return elevated_step(command, args);

    bool dev = false;
    Selection selection;
    while (!args.done()) {
        const std::string option = args.next();
        bool ok = true;
        if (option == "--dev") {
            dev = true;
        } else if (option == "--language") {
            selection.languages = split(args.value(ok));
        } else if (option == "--voice") {
            selection.voices = split(args.value(ok));
        } else if (option == "--endpoint") {
            selection.endpoint = args.value(ok);
        } else {
            std::fprintf(stderr, "utts-sapi: unknown option %s\n", option.c_str());
            return kExitUsage;
        }
        if (!ok) {
            std::fprintf(stderr, "utts-sapi: %s needs a value\n", option.c_str());
            return kExitUsage;
        }
    }

    if (command == "list") {
        print_scope("System voice list (all users)", Scope::Machine);
        print_scope("Development registration (this user, opened by token id)", Scope::User);
        return 0;
    }

    if (command == "register") {
        const std::vector<VoiceSpec> voices = voices_from_service(selection);
        if (voices.empty()) {
            std::fprintf(stderr, "utts-sapi: the service has no installed voice that matches\n");
            return kExitFailed;
        }
        const Dlls dlls = find_dlls();
        if (!dlls.has64 && !dlls.has32) {
            std::fprintf(stderr, "utts-sapi: no engine DLL next to utts-sapi.exe; build them with scripts\\build-sapi.ps1\n");
            return kExitFailed;
        }
        if (dev || process_is_elevated()) {
            write_registration(dev ? Scope::User : Scope::Machine, voices);
        } else {
            warn_about_writable_location();
            const std::filesystem::path plan = temp_file(L".json");
            std::ofstream(plan, std::ios::binary) << to_json(voices).dump();
            const int code = run_elevated(L"apply " + quoted(plan));
            std::error_code ec;
            std::filesystem::remove(plan, ec);
            if (code != 0) return code;
        }
        std::printf("Registered %zu voice(s)%s.\n", voices.size(),
                    dev ? " for development (this user only)" : " in the system's SAPI 5 voice list");
        if (dev && process_is_elevated()) {
            std::printf("Programs that run as administrator, this prompt included, will not find the engine: COM\n"
                        "ignores classes registered for one user in them.\n");
        }
        if (!dlls.has32) std::printf("utts-sapi32.dll is missing: 32-bit applications will not see the voices.\n");
        if (!dlls.has64) std::printf("utts-sapi64.dll is missing: 64-bit applications will not see the voices.\n");
        return 0;
    }

    if (command == "unregister") {
        if (dev || process_is_elevated()) {
            remove_registration(dev ? Scope::User : Scope::Machine);
        } else {
            const int code = run_elevated(L"remove");
            if (code != 0) return code;
        }
        std::printf("Removed the voices and the engine%s.\n", dev ? " of the development registration" : "");
        return 0;
    }

    std::fprintf(stderr, "utts-sapi: unknown command %s\n", command.c_str());
    return kExitUsage;
}

}  // namespace

int main(int argc, char ** argv) {
    apps::ArgReader args(apps::utf8_args(argc, argv));
    try {
        return run(args);
    } catch (const std::exception & e) {
        std::fprintf(stderr, "utts-sapi: %s\n", e.what());
        return kExitFailed;
    }
}
