// The voices of Windows, spoken through SAPI 5 into memory. The same interface reaches the
// classic voices (Speech\Voices) and the OneCore ones (Speech_OneCore\Voices); voices added by
// others, such as the natural voices of Narrator through an adapter, are tokens of the first
// and come along by themselves.
#include "utts/core/inference/system_voices.h"

#include <windows.h>

#include <objbase.h>
#include <sapi.h>
#include <shlwapi.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstring>
#include <set>

#include "utts/core/error.h"
#include "utts/core/log.h"

namespace utts {

namespace {

using Microsoft::WRL::ComPtr;

// What the audio is asked for in. A voice that makes another rate is converted by SAPI.
constexpr int kSampleRate = 24000;

// SPDFID_WaveFormatEx, which sapi.h only declares.
constexpr GUID kWaveFormatEx = {0xC31ADBAE, 0x527F, 0x4FF5, {0xA2, 0x30, 0xF6, 0x2B, 0xB6, 0x1F, 0xF7, 0x0C}};

constexpr const wchar_t * kCategories[] = {
    L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Speech\\Voices",
    L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Speech_OneCore\\Voices",
    L"HKEY_CURRENT_USER\\SOFTWARE\\Microsoft\\Speech\\Voices",
};

// What this program's own voices say of who made them (platform/windows/sapi).
constexpr wchar_t kOwnVendor[] = L"Universal Local TTS";

// COM for a thread that never asked for it: while one of these lives, such a thread is in the
// multithreaded apartment, and what was made there can be used from any of them.
class ComUse {
public:
    ComUse() : result_(CoIncrementMTAUsage(&cookie_)) {}
    ~ComUse() {
        if (SUCCEEDED(result_)) CoDecrementMTAUsage(cookie_);
    }
    ComUse(const ComUse &) = delete;
    ComUse & operator=(const ComUse &) = delete;
    bool usable() const { return SUCCEEDED(result_); }

private:
    CO_MTA_USAGE_COOKIE cookie_ = nullptr;
    HRESULT result_;
};

std::string utf8(const wchar_t * text) {
    if (!text || !*text) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1) return {};
    std::string out(static_cast<size_t>(size - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), size, nullptr, nullptr);
    return out;
}

std::wstring wide(const std::string & text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0) return {};
    std::wstring out(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

std::string failure(const char * what, HRESULT result) {
    char code[16];
    std::snprintf(code, sizeof(code), "0x%08lX", static_cast<unsigned long>(result));
    return std::string("the voices of Windows: ") + what + " (" + code + ")";
}

std::wstring value_of(ISpDataKey * key, const wchar_t * name) {
    if (!key) return {};
    LPWSTR raw = nullptr;
    if (FAILED(key->GetStringValue(name, &raw)) || !raw) return {};
    std::wstring value = raw;
    CoTaskMemFree(raw);
    return value;
}

// "409" or "409;9": the first of the language ids a voice gives, as "en-US".
std::string language_of(const std::wstring & ids) {
    const std::wstring first = ids.substr(0, ids.find(L';'));
    if (first.empty()) return {};
    wchar_t * end = nullptr;
    const unsigned long lcid = std::wcstoul(first.c_str(), &end, 16);
    if (end == first.c_str() || lcid == 0) return {};
    wchar_t name[LOCALE_NAME_MAX_LENGTH];
    if (LCIDToLocaleName(static_cast<LCID>(lcid), name, LOCALE_NAME_MAX_LENGTH, 0) <= 0) return {};
    return utf8(name);
}

// "Microsoft David Desktop - English (United States)" -> "Microsoft David Desktop".
std::wstring without_language(std::wstring name) {
    if (const size_t dash = name.find(L" - "); dash != std::wstring::npos && dash > 0) name.resize(dash);
    return name;
}

class SystemSession final : public IEngineSession {
public:
    EngineAudio synthesize(const EngineRequest & request) override {
        if (!com_.usable()) throw Error(ErrorCode::EngineError, "the voices of Windows: COM cannot be used in this process");
        HRESULT result = S_OK;
        if (!voice_) {
            result = CoCreateInstance(__uuidof(SpVoice), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&voice_));
            if (FAILED(result)) throw Error(ErrorCode::EngineError, failure("the speech interface of the system is not there", result));
            token_.clear();
            named_ = false;
        }
        if (!request.voice.empty() && (!named_ || request.voice != token_)) {
            ComPtr<ISpObjectToken> token;
            result = CoCreateInstance(__uuidof(SpObjectToken), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&token));
            if (SUCCEEDED(result)) result = token->SetId(nullptr, wide(request.voice).c_str(), FALSE);
            if (SUCCEEDED(result)) result = voice_->SetVoice(token.Get());
            if (FAILED(result)) {
                voice_.Reset();
                throw Error(ErrorCode::EngineError, failure("the voice is not installed any more, or cannot be opened", result));
            }
            token_ = request.voice;
            named_ = true;
        }

        ComPtr<IStream> memory;
        memory.Attach(SHCreateMemStream(nullptr, 0));
        ComPtr<ISpStream> stream;
        result = memory ? CoCreateInstance(__uuidof(SpStream), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&stream)) : E_OUTOFMEMORY;
        WAVEFORMATEX format = {};
        format.wFormatTag = WAVE_FORMAT_PCM;
        format.nChannels = 1;
        format.nSamplesPerSec = kSampleRate;
        format.wBitsPerSample = 16;
        format.nBlockAlign = 2;
        format.nAvgBytesPerSec = kSampleRate * 2;
        if (SUCCEEDED(result)) result = stream->SetBaseStream(memory.Get(), kWaveFormatEx, &format);
        // FALSE: the format stays the one asked for, whatever the voice makes.
        if (SUCCEEDED(result)) result = voice_->SetOutput(stream.Get(), FALSE);
        if (FAILED(result)) {
            voice_.Reset();
            throw Error(ErrorCode::EngineError, failure("no place to put the audio", result));
        }
        // Not XML: a "<" in the text is a "<". Speak returns when everything has been said.
        const std::wstring text = wide(request.text);
        result = voice_->Speak(text.c_str(), SPF_IS_NOT_XML, nullptr);
        if (FAILED(result)) {
            voice_.Reset();
            throw Error(ErrorCode::EngineError, failure("the voice did not speak", result));
        }

        EngineAudio audio;
        audio.sample_rate = kSampleRate;
        audio.channels = 1;
        STATSTG about = {};
        LARGE_INTEGER start = {};
        if (SUCCEEDED(memory->Stat(&about, STATFLAG_NONAME)) && SUCCEEDED(memory->Seek(start, STREAM_SEEK_SET, nullptr))) {
            std::vector<int16_t> samples(static_cast<size_t>(about.cbSize.QuadPart / 2));
            size_t done = 0;
            while (done < samples.size()) {
                const size_t left = (samples.size() - done) * 2;
                ULONG read = 0;
                const ULONG wanted = static_cast<ULONG>(left < (1u << 20) ? left : (1u << 20));
                if (FAILED(memory->Read(reinterpret_cast<char *>(samples.data()) + done * 2, wanted, &read)) || read == 0) break;
                done += read / 2;
            }
            samples.resize(done);
            audio.samples.resize(samples.size());
            for (size_t i = 0; i < samples.size(); ++i) audio.samples[i] = static_cast<float>(samples[i]) / 32768.0f;
        }
        return audio;
    }

    std::string backend() const override { return "cpu"; }
    // SAPI has a rate of its own, in steps too coarse for what is asked here: the service changes
    // the speed of the audio, as it does for a model without one.
    bool supports_native_speed() const override { return false; }

private:
    ComUse com_;
    ComPtr<ISpVoice> voice_;
    std::string token_;
    bool named_ = false;
};

class SystemModel final : public IEngineModel {
public:
    std::string family() const override { return kSystemVoicesFamily; }
    std::vector<std::string> languages() const override {
        std::vector<std::string> languages;
        std::set<std::string> seen;
        for (const SystemVoice & voice : list_system_voices()) {
            if (!voice.language.empty() && seen.insert(voice.language).second) languages.push_back(voice.language);
        }
        return languages;
    }
    std::unique_ptr<IEngineSession> create_session(const EngineSessionSpec &) override { return std::make_unique<SystemSession>(); }
};

class SystemEngine final : public IEngine {
public:
    std::string name() const override { return "Windows speech"; }
    std::string version() const override { return "SAPI 5"; }
    std::vector<std::string> families() const override { return {kSystemVoicesFamily}; }
    std::unique_ptr<IEngineModel> load_model(const EngineModelSpec &) override { return std::make_unique<SystemModel>(); }
};

}  // namespace

std::vector<SystemVoice> list_system_voices() {
    std::vector<SystemVoice> voices;
    const ComUse com;
    if (!com.usable()) return voices;
    std::set<std::wstring> seen;
    for (const wchar_t * const id : kCategories) {
        ComPtr<ISpObjectTokenCategory> category;
        if (FAILED(CoCreateInstance(__uuidof(SpObjectTokenCategory), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&category)))) return voices;
        if (FAILED(category->SetId(id, FALSE))) continue;  // a system without that kind of voice
        ComPtr<IEnumSpObjectTokens> tokens;
        ULONG count = 0;
        if (FAILED(category->EnumTokens(nullptr, nullptr, &tokens)) || !tokens || FAILED(tokens->GetCount(&count))) continue;
        for (ULONG i = 0; i < count; ++i) {
            ComPtr<ISpObjectToken> token;
            if (FAILED(tokens->Item(i, &token)) || !token) continue;
            LPWSTR raw_id = nullptr;
            if (FAILED(token->GetId(&raw_id)) || !raw_id) continue;
            const std::wstring token_id = raw_id;
            CoTaskMemFree(raw_id);
            if (!seen.insert(token_id).second) continue;
            ComPtr<ISpDataKey> attributes;
            token->OpenKey(L"Attributes", &attributes);
            if (value_of(attributes.Get(), L"Vendor") == kOwnVendor) continue;
            std::wstring name = value_of(attributes.Get(), L"Name");
            if (name.empty()) name = without_language(value_of(token.Get(), nullptr));
            if (name.empty()) continue;
            SystemVoice voice;
            voice.token = utf8(token_id.c_str());
            voice.name = utf8(name.c_str());
            voice.language = language_of(value_of(attributes.Get(), L"Language"));
            const std::wstring gender = value_of(attributes.Get(), L"Gender");
            voice.gender = _wcsicmp(gender.c_str(), L"female") == 0 ? "female" : _wcsicmp(gender.c_str(), L"male") == 0 ? "male" : "";
            voices.push_back(std::move(voice));
        }
    }
    return voices;
}

std::string system_language() {
    wchar_t name[LOCALE_NAME_MAX_LENGTH];
    return GetUserDefaultLocaleName(name, LOCALE_NAME_MAX_LENGTH) > 0 ? utf8(name) : std::string();
}

std::unique_ptr<IEngine> make_system_voices_engine() { return std::make_unique<SystemEngine>(); }

}  // namespace utts
