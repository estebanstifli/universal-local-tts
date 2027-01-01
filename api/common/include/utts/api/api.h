#pragma once

#include <functional>
#include <string>

#include <nlohmann/json.hpp>

#include "utts/core/service/tts_service.h"

namespace utts::api {

using json = nlohmann::json;

// The service's management API as JSON in, JSON out. The IPC server and the REST server are both
// thin transports over this class, so the two cannot drift apart.
class Api {
public:
    explicit Api(TtsService & service);

    // Dispatches a control method by name:
    //   status, models, voices {model?, language?}, languages, devices, memory, metrics,
    //   load {model?}, unload {model?}, cancel {id? | client?}, refresh,
    //   download {model?}, downloads, cancel_download {model?}, remove {model},
    //   prepare {model?}, recordings,
    //   check {model?, voice?}, check_status, cancel_check,
    //   config, set_config {default_model?, backend?, device?, threads?, max_loaded_models?,
    //                       idle_unload_seconds?, min_free_memory_mb?, models_dir?}
    // Throws Error(NotFound) for an unknown method and whatever the operation itself throws.
    json call(const std::string & method, const json & params);

    json status();
    json models();
    json voices(const std::string & model_filter = {}, const std::string & language_filter = {});
    json languages();
    json devices();
    json memory();
    json metrics();
    json load(const std::string & model);
    json unload(const std::string & model);  // empty: every loaded model
    json cancel(const json & params);
    json refresh();
    // Installing and removing models. `download` answers at once with where the download stands;
    // `downloads` is asked for the progress.
    json download(const std::string & model);  // empty: the default model
    json downloads();
    json cancel_download(const std::string & model);  // empty: every download
    json remove(const std::string & model);
    // Preparing a model again (a download that ends does it by itself): it is loaded and says a
    // sentence, and `models` tells what came of it under `preparation`. Answers at once.
    json prepare(const std::string & model);  // empty: the default model
    // The voice store: the recordings that the models which clone a voice speak with.
    json recordings();
    // Checking the computer: a model is measured on the processor and on every graphics card
    // the engine finds, each in a process of its own. `check` answers at once with how it
    // stands; `check_status` is asked for the progress, and afterwards for what was found: the
    // figures of each, which is the fastest, the settings that make the service use it, and a
    // report in plain text that names the computer's parts and nothing of whoever uses it.
    json check(const std::string & model = {}, const std::string & voice = {});  // empty: the defaults
    json check_status();
    json cancel_check();
    // The settings that can be changed while the service runs, and changing them. `set_config`
    // answers with what `config` would: the settings as they are afterwards. After a change of
    // `models_dir` the answer also has `models_moved`: which models went to the new folder and
    // which stayed, and why. That call lasts as long as moving them does.
    json config();
    json set_config(const json & changes);

    TtsService & service() noexcept { return service_; }

    // Extra fields merged into status(), e.g. where the REST server listens.
    void set_status_extension(std::function<json()> extension) { status_extension_ = std::move(extension); }

private:
    // "cpu", and what else the engine library can run on here.
    json engine_backends() const;
    json check_json(const CheckReport & report);

    TtsService & service_;
    json engine_build_;  // audiocpp-build.json, when it ships next to the executable
    std::function<json()> status_extension_;
};

// Builds a synthesis request from JSON:
//   text (required), model, voice, language, speed, volume, priority ("interactive" | "normal" |
//   "batch"), input_format ("plain" | "markdown"), seed, options {name: value}, client
// Throws Error(InvalidArgument) naming the offending field.
SynthesisRequest parse_synthesis(const json & params, const std::string & default_client);

json to_json(const SynthesisStats & stats);
json to_json(const SegmentInfo & segment);
json to_json(const DownloadStatus & status);
// {code, name, message}
json error_body(ErrorCode code, const std::string & message);

}  // namespace utts::api
