// The SAPI 5 engine: a COM object that SAPI creates for a voice token and asks to speak. It holds
// no model. Every request goes to the per-user TTS service over the client SDK, so all the
// applications that use a voice share the models the service keeps loaded.
#pragma once

#include <atomic>
#include <mutex>
#include <string>

#include <windows.h>

#include <sapi.h>
#include <sapiddk.h>

#include "speech_plan.h"
#include "utts.h"

namespace utts::sapi {

// Live objects and server locks, for DllCanUnloadNow.
extern std::atomic<long> g_object_count;
extern std::atomic<long> g_lock_count;

class Engine final : public ISpTTSEngine, public ISpObjectWithToken {
public:
    Engine();

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID iid, void ** object) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // ISpObjectWithToken
    STDMETHODIMP SetObjectToken(ISpObjectToken * token) override;
    STDMETHODIMP GetObjectToken(ISpObjectToken ** token) override;

    // ISpTTSEngine
    STDMETHODIMP Speak(DWORD flags, REFGUID format_id, const WAVEFORMATEX * format, const SPVTEXTFRAG * fragments,
                       ISpTTSEngineSite * site) override;
    STDMETHODIMP GetOutputFormat(const GUID * target_format_id, const WAVEFORMATEX * target_format,
                                 GUID * output_format_id, WAVEFORMATEX ** output_format) override;

private:
    ~Engine();

    struct Output;
    HRESULT speak_text(const Step & step, Output & output);
    HRESULT write_silence(unsigned milliseconds, Output & output);
    HRESULT write_samples(const int16_t * samples, size_t count, double volume, Output & output);
    void add_bookmark(const Step & step, Output & output);
    utts_status connect();
    void disconnect();

    std::atomic<long> references_{1};
    std::mutex mutex_;  // one Speak at a time
    ISpObjectToken * token_ = nullptr;
    std::string model_;
    std::string voice_;
    int sample_rate_ = 24000;
    utts_client * client_ = nullptr;
};

}  // namespace utts::sapi
