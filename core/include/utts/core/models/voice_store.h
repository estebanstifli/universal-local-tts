#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <span>
#include <string>
#include <vector>

#include "utts/core/models/catalog.h"

namespace utts {

// The voice store: folders of recordings that the models which clone a voice speak with.
//
// A folder has the layout audio.cpp's own tools read (their --voice-dir), so the same folder
// serves both:
//
//   <name>.wav     somebody speaking, a few seconds of it
//   prompt_text    what is said in each recording, one line for each: "<name>|<the words>"
//   <name>.json    optional, ours: { "name": "...", "language": "es-ES", "gender": "female",
//                                    "consent": "2026-12-29T16:20:00Z" }
//
// A recording with no line in prompt_text is still a voice: most models need only the sound.
// The ones that need the words leave it out.
//
// `shipped` marks the recordings that came with the program. Nothing is thrown for a folder
// that is not there or a file that cannot be read: what can be read is what there is.
std::vector<ReferenceVoice> read_voice_folder(const std::filesystem::path & folder, bool shipped);

// The voices of the user's folder and then those that came with the program. A name that is in
// both is the user's.
std::vector<ReferenceVoice> read_voice_store(const std::filesystem::path & users, const std::filesystem::path & shipped);

// A recording to add to a folder of the store.
struct NewVoice {
    std::string id;        // the name of its files: see usable_voice_id()
    std::string name;      // as the person calls it; the id when empty
    std::string language;  // BCP 47 of what is said, or ""
    std::string gender;    // "female", "male" or ""
    std::string text;      // what is said in it, or ""
    // When the person who adds it said that the voice is their own, or that they have the
    // permission of who speaks: a moment in ISO 8601. Kept with the recording, and never empty
    // for a recording added through a program of this project.
    std::string consent;
};

// The shortest and the longest recording a voice is copied from, in seconds. Under the first
// there is too little of the voice; over the second the models that read it take long and use
// much memory, and gain nothing.
inline constexpr double kShortestVoiceSeconds = 2.0;
inline constexpr double kLongestVoiceSeconds = 30.0;

// Whether a recording can be called that: a voice is asked for by its name, alone or after a
// language ("es-anna") or a model ("model/anna"), and "+" and "(" make a blend of voices.
bool usable_voice_id(const std::string & id);

// Writes "<id>.wav" (16-bit, as many channels as `channels`), "<id>.json" and the line of
// prompt_text into `folder`, which is made when it is not there. A recording of that id that is
// there already is replaced. Throws Error(InvalidArgument) for an id that cannot be used or a
// recording that is too short or too long, and Error(IoError) when a file cannot be written.
ReferenceVoice add_voice(const std::filesystem::path & folder, const NewVoice & voice, int sample_rate, int channels,
                         std::span<const int16_t> samples);

// Takes a recording out of a folder: its sound, its description and its line of prompt_text.
// Returns whether it was there. Throws Error(IoError) when a file cannot be deleted.
bool remove_voice(const std::filesystem::path & folder, const std::string & id);

// What preparing each model found, kept between runs of the service in one file. A file that is
// not there, or cannot be understood, is no records. Only what ended, well or badly, is kept.
std::map<std::string, Preparation> load_preparations(const std::filesystem::path & file);
// Replaces the file in one step. Throws Error(IoError).
void save_preparations(const std::filesystem::path & file, const std::map<std::string, Preparation> & records);

}  // namespace utts
