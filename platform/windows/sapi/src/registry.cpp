#include "registry.h"

#include <stdexcept>

#include "speech_plan.h"
#include "utts/sapi/ids.h"

namespace utts::sapi {

namespace {

HKEY root_of(Scope scope) { return scope == Scope::Machine ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER; }

REGSAM view_flag(View view) { return view == View::Bits64 ? KEY_WOW64_64KEY : KEY_WOW64_32KEY; }

std::wstring class_key() { return std::wstring(L"Software\\Classes\\CLSID\\") + kEngineClsid; }

std::wstring tokens_key(Store store) { return store == Store::System ? kSystemVoiceTokens : kDevVoiceTokens; }

[[noreturn]] void fail(const std::wstring & what, const std::wstring & key, LSTATUS status) {
    throw std::runtime_error(utf8_from_wide(what + L" " + key) + " (error " + std::to_string(status) + ")" +
                             (status == ERROR_ACCESS_DENIED ? ": administrator rights are needed" : ""));
}

class Key {
public:
    Key() = default;
    ~Key() {
        if (key_) RegCloseKey(key_);
    }
    Key(const Key &) = delete;
    Key & operator=(const Key &) = delete;

    static bool open(Key & out, HKEY root, const std::wstring & path, REGSAM access) {
        return RegOpenKeyExW(root, path.c_str(), 0, access, &out.key_) == ERROR_SUCCESS;
    }
    static void create(Key & out, HKEY root, const std::wstring & path, REGSAM access) {
        const LSTATUS status =
            RegCreateKeyExW(root, path.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE, access, nullptr, &out.key_, nullptr);
        if (status != ERROR_SUCCESS) fail(L"cannot create", path, status);
    }
    HKEY get() const { return key_; }

    void set(const wchar_t * name, const std::wstring & value) {
        const LSTATUS status = RegSetValueExW(key_, name, 0, REG_SZ, reinterpret_cast<const BYTE *>(value.c_str()),
                                              static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
        if (status != ERROR_SUCCESS) fail(L"cannot write a value of", name ? name : L"(default)", status);
    }
    std::wstring get_string(const wchar_t * name) const {
        DWORD bytes = 0;
        if (RegGetValueW(key_, nullptr, name, RRF_RT_REG_SZ, nullptr, nullptr, &bytes) != ERROR_SUCCESS) return {};
        std::wstring value(bytes / sizeof(wchar_t), L'\0');
        if (RegGetValueW(key_, nullptr, name, RRF_RT_REG_SZ, nullptr, value.data(), &bytes) != ERROR_SUCCESS) return {};
        value.resize(wcsnlen(value.c_str(), value.size()));
        return value;
    }

private:
    HKEY key_ = nullptr;
};

std::wstring hex(LCID language) {
    wchar_t text[16];
    swprintf(text, 16, L"%X", static_cast<unsigned>(language));
    return text;
}

// Deletes parent\name with everything under it, in the given view. A key that is not there is
// not an error; one that is there and cannot be deleted is.
void delete_tree(HKEY root, const std::wstring & parent, const std::wstring & name, View view) {
    const std::wstring path = parent + L"\\" + name;
    {
        HKEY existing = nullptr;
        const LSTATUS status = RegOpenKeyExW(root, path.c_str(), 0, KEY_QUERY_VALUE | view_flag(view), &existing);
        if (status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND) return;
        if (status == ERROR_SUCCESS) RegCloseKey(existing);
    }
    HKEY key = nullptr;
    LSTATUS status = RegOpenKeyExW(root, parent.c_str(), 0,
                                   DELETE | KEY_ENUMERATE_SUB_KEYS | KEY_QUERY_VALUE | KEY_SET_VALUE | view_flag(view), &key);
    if (status != ERROR_SUCCESS) fail(L"cannot delete", path, status);
    status = RegDeleteTreeW(key, name.c_str());
    RegCloseKey(key);
    if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND) fail(L"cannot delete", path, status);
}

// The private tokens live in a key of our own: once the last one is gone, the empty keys that led
// to it go too. A key that still holds something is left alone, because deleting a key with
// subkeys fails.
void prune_private_keys(Scope scope, View view) {
    const HKEY root = root_of(scope);
    std::wstring path = kDevVoiceTokens;
    for (int level = 0; level < 3; ++level) {  // ...\Tokens, ...\SAPI, ...\UniversalTTS
        {
            Key key;
            DWORD values = 0;
            if (!Key::open(key, root, path, KEY_READ | view_flag(view))) break;
            if (RegQueryInfoKeyW(key.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &values, nullptr, nullptr,
                                 nullptr, nullptr) != ERROR_SUCCESS || values != 0) {
                break;
            }
        }
        if (RegDeleteKeyExW(root, path.c_str(), view_flag(view), 0) != ERROR_SUCCESS) break;
        const size_t slash = path.rfind(L'\\');
        if (slash == std::wstring::npos) break;
        path.resize(slash);
    }
}

}  // namespace

void register_engine_class(Scope scope, View view, const std::wstring & dll_path) {
    const HKEY root = root_of(scope);
    const REGSAM access = KEY_WRITE | view_flag(view);
    Key clsid;
    Key::create(clsid, root, class_key(), access);
    clsid.set(nullptr, kEngineDescription);
    Key server;
    Key::create(server, root, class_key() + L"\\InprocServer32", access);
    server.set(nullptr, dll_path);
    server.set(L"ThreadingModel", L"Both");
}

void unregister_engine_class(Scope scope, View view) {
    delete_tree(root_of(scope), L"Software\\Classes\\CLSID", kEngineClsid, view);
}

std::wstring registered_engine_path(Scope scope, View view) {
    Key server;
    if (!Key::open(server, root_of(scope), class_key() + L"\\InprocServer32", KEY_READ | view_flag(view))) return {};
    return server.get_string(nullptr);
}

std::wstring token_name(const std::wstring & model, const std::wstring & voice) {
    std::wstring name = std::wstring(kTokenPrefix) + model + L"-" + voice;
    for (wchar_t & c : name) {
        const bool plain = (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') ||
                           c == L'-' || c == L'_' || c == L'.';
        if (!plain) c = L'_';  // a backslash would be a subkey
    }
    return name;
}

std::wstring token_id(Scope scope, Store store, const std::wstring & token) {
    return std::wstring(scope == Scope::Machine ? L"HKEY_LOCAL_MACHINE\\" : L"HKEY_CURRENT_USER\\") + tokens_key(store) +
           L"\\" + token;
}

std::wstring token_id(Scope scope, const std::wstring & token) { return token_id(scope, default_store(scope), token); }

void write_voice_token(Scope scope, View view, const VoiceSpec & voice) {
    write_voice_token(scope, default_store(scope), view, voice);
}

void write_voice_token(Scope scope, Store store, View view, const VoiceSpec & voice) {
    if (voice.token.rfind(kTokenPrefix, 0) != 0 || voice.token.find(L'\\') != std::wstring::npos) {
        throw std::runtime_error("not a voice token of this project: " + utf8_from_wide(voice.token));
    }
    const HKEY root = root_of(scope);
    const REGSAM access = KEY_WRITE | view_flag(view);
    const std::wstring path = tokens_key(store) + L"\\" + voice.token;

    Key token;
    Key::create(token, root, path, access);
    token.set(nullptr, voice.description);
    token.set(L"409", voice.description);  // the name for an English user interface
    token.set(L"CLSID", kEngineClsid);
    token.set(kTokenModel, voice.model);
    token.set(kTokenVoice, voice.voice);
    token.set(kTokenSampleRate, std::to_wstring(voice.sample_rate));

    Key attributes;
    Key::create(attributes, root, path + L"\\Attributes", access);
    attributes.set(L"Name", voice.name);
    attributes.set(L"Language", hex(voice.language));
    attributes.set(L"Gender", voice.gender);
    attributes.set(L"Age", L"Adult");
    attributes.set(L"Vendor", L"Universal Local TTS");
    attributes.set(L"Version", voice.version);
}

void remove_voice_token(Scope scope, View view, const std::wstring & token) {
    remove_voice_token(scope, default_store(scope), view, token);
}

void remove_voice_token(Scope scope, Store store, View view, const std::wstring & token) {
    if (token.rfind(kTokenPrefix, 0) != 0 || token.find(L'\\') != std::wstring::npos) {
        throw std::runtime_error("not a voice token of this project: " + utf8_from_wide(token));
    }
    delete_tree(root_of(scope), tokens_key(store), token, view);
    if (store == Store::Private) prune_private_keys(scope, view);
}

std::vector<RegisteredVoice> list_voice_tokens(Scope scope, View view) {
    return list_voice_tokens(scope, default_store(scope), view);
}

std::vector<RegisteredVoice> list_voice_tokens(Scope scope, Store store, View view) {
    std::vector<RegisteredVoice> voices;
    Key tokens;
    if (!Key::open(tokens, root_of(scope), tokens_key(store), KEY_READ | view_flag(view))) return voices;
    const std::wstring prefix = kTokenPrefix;
    for (DWORD index = 0;; ++index) {
        wchar_t name[256];
        DWORD length = 256;
        const LSTATUS status = RegEnumKeyExW(tokens.get(), index, name, &length, nullptr, nullptr, nullptr, nullptr);
        if (status == ERROR_NO_MORE_ITEMS) break;
        if (status != ERROR_SUCCESS) continue;
        if (std::wstring(name).rfind(prefix, 0) != 0) continue;
        RegisteredVoice voice;
        voice.token = name;
        voice.id = token_id(scope, store, voice.token);
        Key token;
        if (Key::open(token, tokens.get(), name, KEY_READ | view_flag(view))) voice.description = token.get_string(nullptr);
        voices.push_back(std::move(voice));
    }
    return voices;
}

bool process_is_elevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    const BOOL ok = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size);
    CloseHandle(token);
    return ok && elevation.TokenIsElevated != 0;
}

size_t remove_voice_tokens(Scope scope, View view) { return remove_voice_tokens(scope, default_store(scope), view); }

size_t remove_voice_tokens(Scope scope, Store store, View view) {
    const std::vector<RegisteredVoice> voices = list_voice_tokens(scope, store, view);
    for (const RegisteredVoice & voice : voices) delete_tree(root_of(scope), tokens_key(store), voice.token, view);
    if (store == Store::Private) prune_private_keys(scope, view);
    return voices.size();
}

}  // namespace utts::sapi
