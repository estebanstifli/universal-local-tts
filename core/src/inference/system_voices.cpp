#include "utts/core/inference/system_voices.h"

#include <algorithm>
#include <cctype>
#include <set>
#include <utility>

namespace utts {

namespace {

// The engine the service is given: the one that runs the models, and the system's voices as one
// more family of it.
class WithSystemVoices final : public IEngine {
public:
    WithSystemVoices(std::unique_ptr<IEngine> models, std::unique_ptr<IEngine> system)
        : models_(std::move(models)), system_(std::move(system)) {}

    std::string name() const override { return models_->name(); }
    std::string version() const override { return models_->version(); }
    std::vector<std::string> families() const override {
        std::vector<std::string> all = models_->families();
        for (const std::string & family : system_->families()) all.push_back(family);
        return all;
    }
    std::vector<EngineDevice> devices() const override { return models_->devices(); }
    std::unique_ptr<IEngineModel> load_model(const EngineModelSpec & spec) override {
        return spec.family == kSystemVoicesFamily ? system_->load_model(spec) : models_->load_model(spec);
    }

private:
    std::unique_ptr<IEngine> models_;
    std::unique_ptr<IEngine> system_;
};

// "Microsoft David Desktop" -> "microsoft-david-desktop": what a client asks for.
std::string id_of(const std::string & name) {
    std::string id;
    for (const char c : name) {
        const unsigned char byte = static_cast<unsigned char>(c);
        if (byte >= 0x80) {
            id.push_back(c);  // a letter of another script is part of the name
        } else if (std::isalnum(byte)) {
            id.push_back(static_cast<char>(std::tolower(byte)));
        } else if (!id.empty() && id.back() != '-') {
            id.push_back('-');
        }
    }
    while (!id.empty() && id.back() == '-') id.pop_back();
    return id.empty() ? "voice" : id;
}

std::string primary_of(const std::string & language) { return language.substr(0, language.find('-')); }

}  // namespace

std::unique_ptr<IEngine> with_system_voices(std::unique_ptr<IEngine> engine) {
    std::unique_ptr<IEngine> system = make_system_voices_engine();
    if (!system) return engine;
    return std::make_unique<WithSystemVoices>(std::move(engine), std::move(system));
}

std::optional<ModelInfo> system_voices_model(const std::vector<SystemVoice> & voices, const std::string & language) {
    if (voices.empty()) return std::nullopt;
    ModelInfo model;
    model.id = kSystemVoicesModel;
#if defined(_WIN32)
    model.name = "Voices of Windows";
    model.description = "The voices installed in Windows, the ones Narrator and other programs speak with. Nothing to "
                        "download, and they speak at once on any computer: for when no model keeps up with the reading.";
    model.license.spdx = "Part of Windows";
    model.license.notes = "The voices belong to the system, or to whoever made the ones added to it: their terms are theirs.";
#else
    model.name = "Voices of the system";
    model.description = "The voices installed in the system. Nothing to download.";
    model.license.spdx = "Part of the system";
#endif
    model.family = kSystemVoicesFamily;
    model.tier = "light";
    model.verified = true;
    model.backends = {"cpu"};
    model.built_in = true;
    model.installed = true;
    // Nothing to find out by trying it: what it has is what the system lists.
    model.preparation.state = Preparation::State::Ready;
    model.preparation.backend = "cpu";
    model.preparation.voice_mode = "preset";
    model.preparation.program = UTTS_VERSION_STRING;

    std::set<std::string> ids;
    std::set<std::string> languages;
    for (const SystemVoice & found : voices) {
        VoiceInfo voice;
        voice.id = id_of(found.name);
        for (int n = 2; !ids.insert(voice.id).second; ++n) voice.id = id_of(found.name) + "-" + std::to_string(n);
        voice.engine_id = found.token;
        voice.name = found.name;
        voice.language = found.language;
        voice.gender = found.gender;
        if (!found.language.empty() && languages.insert(found.language).second) model.languages.push_back(found.language);
        model.voices.push_back(std::move(voice));
    }
    // The voice that speaks when none is named: one in the language of the system, of the same
    // country when there is one, and the first the system lists otherwise.
    const VoiceInfo * chosen = &model.voices.front();
    int best = 0;
    for (const VoiceInfo & voice : model.voices) {
        const int points = language.empty() ? 0 : voice.language == language ? 2 : primary_of(voice.language) == primary_of(language) ? 1 : 0;
        if (points > best) {
            best = points;
            chosen = &voice;
        }
    }
    model.default_voice = chosen->id;
    return model;
}

#if !defined(_WIN32)
std::vector<SystemVoice> list_system_voices() { return {}; }
std::string system_language() { return {}; }
std::unique_ptr<IEngine> make_system_voices_engine() { return nullptr; }
#endif

}  // namespace utts
