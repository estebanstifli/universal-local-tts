#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "utts/core/inference/engine.h"
#include "utts/core/models/catalog.h"

namespace utts {

// The voices the operating system brings, offered next to the models: nothing to download, and
// light enough for a computer on which no model keeps up with the playback. On Windows they are
// the SAPI 5 voices and the OneCore ones, spoken through SAPI into memory. Elsewhere there are
// none yet, and everything here says so by returning nothing.
//
// The voices this program registers with the system (see platform/windows/sapi) are left out:
// they speak through this service, which would be asking itself.

inline constexpr char kSystemVoicesFamily[] = "system_voices";
inline constexpr char kSystemVoicesModel[] = "system-voices";

struct SystemVoice {
    std::string token;     // what the system calls it: handed back to it to speak
    std::string name;      // "Microsoft David Desktop"
    std::string language;  // BCP 47, "" when the system does not say
    std::string gender;    // "female", "male" or ""
};

// The voices that are installed, in the order the system lists them.
std::vector<SystemVoice> list_system_voices();

// BCP 47 of the language the user's system is in, "" when it is not known.
std::string system_language();

// An engine whose one family is kSystemVoicesFamily. Null where the system has no voices this
// program can speak with.
std::unique_ptr<IEngine> make_system_voices_engine();

// `engine` with the system's voices added as one more family; `engine` itself where there are
// none.
std::unique_ptr<IEngine> with_system_voices(std::unique_ptr<IEngine> engine);

// The catalog entry the voices go under: a model that is always installed. Nothing when
// `voices` is empty. `language` is the one whose voice is the default, when one speaks it.
std::optional<ModelInfo> system_voices_model(const std::vector<SystemVoice> & voices, const std::string & language);

}  // namespace utts
