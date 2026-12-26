// COM plumbing of the engine DLL: the class factory and the four exported functions.

#include <new>

#include <windows.h>

#include <olectl.h>

#include "engine.h"
#include "registry.h"
#include "utts/sapi/ids.h"

namespace {

HINSTANCE g_module = nullptr;

CLSID engine_clsid() {
    CLSID clsid{};
    CLSIDFromString(utts::sapi::kEngineClsid, &clsid);
    return clsid;
}

std::wstring module_path() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(g_module, path.data(), static_cast<DWORD>(path.size()));
        if (length < path.size()) {
            path.resize(length);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

// A static object: its reference count only has to keep the DLL loaded.
class Factory final : public IClassFactory {
public:
    STDMETHODIMP QueryInterface(REFIID iid, void ** object) override {
        if (!object) return E_POINTER;
        if (iid == IID_IUnknown || iid == IID_IClassFactory) {
            *object = static_cast<IClassFactory *>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override {
        ++utts::sapi::g_lock_count;
        return 2;
    }
    STDMETHODIMP_(ULONG) Release() override {
        --utts::sapi::g_lock_count;
        return 1;
    }
    STDMETHODIMP CreateInstance(IUnknown * outer, REFIID iid, void ** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        auto * engine = new (std::nothrow) utts::sapi::Engine();
        if (!engine) return E_OUTOFMEMORY;
        const HRESULT result = engine->QueryInterface(iid, object);
        engine->Release();
        return result;
    }
    STDMETHODIMP LockServer(BOOL lock) override {
        if (lock) {
            ++utts::sapi::g_lock_count;
        } else {
            --utts::sapi::g_lock_count;
        }
        return S_OK;
    }
};

Factory g_factory;

}  // namespace

// Nothing happens here beyond remembering the module: no threads, no connection, no model.
BOOL APIENTRY DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) g_module = module;
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void ** object) {
    if (!object) return E_POINTER;
    *object = nullptr;
    if (clsid != engine_clsid()) return CLASS_E_CLASSNOTAVAILABLE;
    return g_factory.QueryInterface(iid, object);
}

STDAPI DllCanUnloadNow() {
    return utts::sapi::g_object_count == 0 && utts::sapi::g_lock_count == 0 ? S_OK : S_FALSE;
}

// regsvr32 registers the class for the whole machine, in the registry view of this DLL's
// architecture. The voices are written by `utts-sapi register`, which knows which ones the
// service has; regsvr32 runs elevated and cannot ask a per-user service.
STDAPI DllRegisterServer() {
    try {
        utts::sapi::register_engine_class(utts::sapi::Scope::Machine, utts::sapi::kNativeView, module_path());
        return S_OK;
    } catch (...) {
        return SELFREG_E_CLASS;
    }
}

// Removes the class and, with it, the voices that would no longer work.
STDAPI DllUnregisterServer() {
    try {
        utts::sapi::remove_voice_tokens(utts::sapi::Scope::Machine, utts::sapi::kNativeView);
        utts::sapi::unregister_engine_class(utts::sapi::Scope::Machine, utts::sapi::kNativeView);
        return S_OK;
    } catch (...) {
        return SELFREG_E_CLASS;
    }
}
