// utts-service: the per-user TTS service. Owns the models, serves local IPC and the REST API.

#include <cctype>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

#include "../common/args.h"
#include "../common/interrupt.h"
#include "utts/api/api.h"
#include "utts/core/config.h"
#include "utts/core/inference/engine.h"
#include "utts/core/inference/system_voices.h"
#include "utts/core/log.h"
#include "utts/core/models/catalog.h"
#include "utts/core/models/voice_store.h"
#include "utts/core/platform/platform.h"
#include "utts/core/service/tts_service.h"
#include "utts/ipc/server.h"
#include "utts/rest/server.h"

using namespace utts;

namespace {

constexpr int kExitOk = 0;
constexpr int kExitFailure = 1;
constexpr int kExitUsage = 2;
constexpr int kExitAlreadyRunning = 3;

struct Shutdown {
    std::mutex mutex;
    std::condition_variable changed;
    bool requested = false;

    void request() {
        {
            std::lock_guard lock(mutex);
            requested = true;
        }
        changed.notify_all();
    }
    void wait() {
        std::unique_lock lock(mutex);
        changed.wait(lock, [this] { return requested; });
    }
};

Shutdown g_shutdown;

struct Options {
    std::filesystem::path config_path;
    std::vector<std::filesystem::path> model_dirs;
    std::filesystem::path catalog_path;
    std::filesystem::path log_file;
    std::string endpoint;
    std::string backend;
    std::string profile;
    std::string log_level;
    int threads = -1;
    int port = -1;
    std::optional<int> device;  // -1 is a value: whichever card is best
    bool no_rest = false;
    std::optional<bool> system_voices;
    bool print_config = false;
    // Not for people: what the service starts a copy of itself with, to prepare a model where
    // the engine can stop the program without stopping the service.
    std::string prepare_model;
    std::filesystem::path prepare_out;
    // And to measure one, for the check of the computer.
    std::string measure_model;
    std::string measure_voice;
    std::filesystem::path measure_out;
};

// As long as a model that is read from a slow disk and speaks slowly may take, twice over (the
// graphics card, then the processor); short enough that one which never ends is given up.
constexpr auto kPrepareDeadline = std::chrono::minutes(20);
// A model that takes longer than this to load and say four sentences is not one to read with on
// what it was tried on, and whoever asked for the check is waiting for it.
constexpr auto kMeasureDeadline = std::chrono::minutes(5);

// How a copy of this program that was started to do one thing ended, when it did not end well.
std::string what_became_of(const platform::ProgramRun & run, std::chrono::minutes deadline, const char * program) {
    if (!run.started) return std::string("the program that ") + program + " could not be started";
    if (run.timed_out) return "it was given up after " + std::to_string(deadline.count()) + " minutes";
    if (!run.ended) return "it was stopped";
    char code[32];
    if (run.exit_code > 0xFFFF) {
        std::snprintf(code, sizeof(code), "0x%llX", static_cast<unsigned long long>(run.exit_code));
    } else {
        std::snprintf(code, sizeof(code), "%lld", run.exit_code);
    }
    return std::string("the engine stopped the program (") + code + ")";
}

void print_usage() {
    std::puts(
        "utts-service " UTTS_VERSION_STRING " - Universal Local TTS service\n"
        "\n"
        "Usage: utts-service [options]\n"
        "\n"
        "  --config <file>       Configuration file (default: the per-user config.json)\n"
        "  --models-dir <dir>    Models directory in audio.cpp layout; repeatable\n"
        "  --catalog <file>      Model catalog (default: catalog/models.json next to the executable)\n"
        "  --endpoint <name>     IPC endpoint (default: the per-user endpoint)\n"
        "  --backend <name>      Inference backend: cpu, cuda, vulkan, metal, best\n"
        "  --device <n>          Which graphics card, as `utts devices` numbers them; -1, the\n"
        "                        default, is the one with the most memory of its own\n"
        "  --threads <n>         Inference threads (default: physical cores, at most 8)\n"
        "  --profile <name>      low-power or performance\n"
        "  --port <n>            REST port (default 7701)\n"
        "  --no-rest             Do not start the REST API\n"
        "  --no-system-voices    Do not offer the voices of the operating system as a model\n"
        "  --system-voices       Offer them, whatever the configuration file says\n"
        "  --log-level <level>   debug, info, warn, error\n"
        "  --log-file <file>     Also write the log to this file\n"
        "  --print-config        Print the effective configuration and exit\n"
        "  --version, --help");
}

log::Level parse_level(const std::string & name) {
    if (name == "debug") return log::Level::Debug;
    if (name == "warn" || name == "warning") return log::Level::Warn;
    if (name == "error") return log::Level::Error;
    if (name == "off") return log::Level::Off;
    return log::Level::Info;
}

// Timestamped lines to stderr and, when given, to a file.
void install_log_sink(const std::filesystem::path & file, bool own_file = true) {
    auto stream = std::make_shared<std::ofstream>();
    if (!file.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(file.parent_path(), ec);
        // Keep one previous log; never let it grow without bound. The file of another process,
        // which this one adds lines to, is left where it is.
        if (own_file && std::filesystem::exists(file, ec) && std::filesystem::file_size(file, ec) > 2u * 1024u * 1024u) {
            std::filesystem::rename(file, std::filesystem::path(file).concat(".1"), ec);
        }
        stream->open(file, std::ios::app);
    }
    log::set_sink([stream](log::Level level, const std::string & message) {
        static const char * const labels[] = {"DEBUG", "INFO ", "WARN ", "ERROR", ""};
        const std::time_t now = std::time(nullptr);
        std::tm local{};
#ifdef _WIN32
        localtime_s(&local, &now);
#else
        localtime_r(&now, &local);
#endif
        char stamp[32];
        std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &local);
        std::fprintf(stderr, "%s %s %s\n", stamp, labels[static_cast<int>(level)], message.c_str());
        std::fflush(stderr);
        if (stream->is_open()) {
            *stream << stamp << ' ' << labels[static_cast<int>(level)] << ' ' << message << '\n';
            stream->flush();
        }
    });
}

// Reads the REST token, creating it on first run. Only the current user can read the file.
std::string load_or_create_token(const std::filesystem::path & path) {
    {
        std::ifstream file(path, std::ios::binary);
        std::string token;
        if (file && std::getline(file, token)) {
            while (!token.empty() && (token.back() == '\r' || token.back() == '\n' || token.back() == ' ')) token.pop_back();
            if (token.size() >= 32) return token;
        }
    }
    const std::string token = platform::random_hex(32);
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    platform::write_private_file(path, token + "\n");
    return token;
}

// The catalog of the program, with the voices the system brings as one more model of it, and
// the engine that speaks with both.
std::shared_ptr<Catalog> load_catalog(const ServiceConfig & config) {
    auto catalog = Catalog::from_file(config.catalog_path);
    catalog->set_model_roots(config.model_dirs);
    if (config.system_voices) {
        if (auto model = system_voices_model(list_system_voices(), system_language())) catalog->add_built_in(std::move(*model));
    }
    return catalog;
}

std::unique_ptr<IEngine> make_engine(const ServiceConfig & config) {
    return config.system_voices ? with_system_voices(make_audiocpp_engine()) : make_audiocpp_engine();
}

}  // namespace

int main(int argc, char ** argv) {
    Options options;
    apps::ArgReader args(apps::utf8_args(argc, argv));
    bool ok = true;
    while (!args.done() && ok) {
        const std::string arg = args.next();
        if (arg == "--help" || arg == "-h") {
            print_usage();
            return kExitOk;
        } else if (arg == "--version") {
            std::puts(UTTS_VERSION_STRING);
            return kExitOk;
        } else if (arg == "--config") options.config_path = platform::path_from_utf8(args.value(ok));
        else if (arg == "--models-dir") options.model_dirs.push_back(platform::path_from_utf8(args.value(ok)));
        else if (arg == "--catalog") options.catalog_path = platform::path_from_utf8(args.value(ok));
        else if (arg == "--endpoint") options.endpoint = args.value(ok);
        else if (arg == "--backend") options.backend = args.value(ok);
        else if (arg == "--profile") options.profile = args.value(ok);
        else if (arg == "--threads") options.threads = std::atoi(args.value(ok).c_str());
        else if (arg == "--device") options.device = std::max(-1, std::atoi(args.value(ok).c_str()));
        else if (arg == "--prepare") options.prepare_model = args.value(ok);
        else if (arg == "--prepare-out") options.prepare_out = platform::path_from_utf8(args.value(ok));
        else if (arg == "--measure") options.measure_model = args.value(ok);
        else if (arg == "--measure-voice") options.measure_voice = args.value(ok);
        else if (arg == "--measure-out") options.measure_out = platform::path_from_utf8(args.value(ok));
        else if (arg == "--port") options.port = std::atoi(args.value(ok).c_str());
        else if (arg == "--no-rest") options.no_rest = true;
        else if (arg == "--no-system-voices") options.system_voices = false;
        else if (arg == "--system-voices") options.system_voices = true;
        else if (arg == "--log-level") options.log_level = args.value(ok);
        else if (arg == "--log-file") options.log_file = platform::path_from_utf8(args.value(ok));
        else if (arg == "--print-config") options.print_config = true;
        else {
            std::fprintf(stderr, "unknown option: %s\n", arg.c_str());
            ok = false;
        }
    }
    if (!ok) {
        print_usage();
        return kExitUsage;
    }

    try {
        ServiceConfig config = options.config_path.empty() ? load_config_or_default(default_config_path())
                                                           : load_config(options.config_path);
        // Settings changed while the service runs go back into the file they were read from.
        config.file = options.config_path.empty() ? default_config_path() : options.config_path;
        if (!options.profile.empty()) apply_profile(config, options.profile);
        if (!options.backend.empty()) config.backend = options.backend;
        if (options.threads > 0) config.threads = options.threads;
        if (options.device) config.device = *options.device;
        if (options.port >= 0) config.rest_port = options.port;
        if (options.no_rest) config.rest_enabled = false;
        if (options.system_voices) config.system_voices = *options.system_voices;
        if (!options.log_level.empty()) config.log_level = options.log_level;
        if (!options.model_dirs.empty()) config.model_dirs = options.model_dirs;
        if (!options.catalog_path.empty()) config.catalog_path = options.catalog_path;
        // Where the models are: the command line, the user's configuration, what the installer
        // was told, the per-user default; the first of them that says.
        const InstallDefaults installed_with = load_install_defaults(platform::executable_dir());
        if (config.model_dirs.empty() && !installed_with.models_dir.empty()) config.model_dirs.push_back(installed_with.models_dir);
        if (config.model_dirs.empty()) config.model_dirs.push_back(default_models_dir());
        // Full paths, spelt the way of this system: they are shown to people, and a folder named
        // from where the service happened to be started would mean another one tomorrow.
        for (std::filesystem::path & dir : config.model_dirs) {
            std::error_code ec;
            const std::filesystem::path full = std::filesystem::absolute(dir, ec);
            dir = (ec ? dir : full).lexically_normal();
        }
        if (config.catalog_path.empty()) config.catalog_path = platform::executable_dir() / "catalog" / "models.json";
        // What the service learns of the models it prepares, and the recordings that the models
        // which clone a voice speak with: the user's own, and the ones that came with the program.
        config.state_dir = platform::user_data_dir();
        config.voices_dir = platform::user_data_dir() / "voices";
        config.shipped_voices_dir = platform::executable_dir() / "voices";

        if (options.print_config) {
            const auto path = std::filesystem::temp_directory_path() / ("utts-config-" + platform::random_hex(4) + ".json");
            save_config(path, config);
            std::ifstream file(path);
            std::fputs(std::string(std::istreambuf_iterator<char>(file), {}).c_str(), stdout);
            file.close();
            std::error_code ec;
            std::filesystem::remove(path, ec);
            return kExitOk;
        }

        if (!options.prepare_model.empty()) {
            // A copy of the service that prepares one model and ends. It serves nobody, keeps
            // nothing, and may be stopped by the engine: the service that started it reads what
            // it wrote, or that it wrote nothing.
            platform::fail_quietly();
            install_log_sink(options.log_file, false);
            log::set_level(parse_level(config.log_level));
            config.auto_prepare = false;
            config.preload_default_model = false;
            config.state_dir.clear();
            config.file.clear();
            auto catalog = load_catalog(config);
            TtsService service(make_engine(config), catalog, config);
            const auto model = catalog->named_model(options.prepare_model);
            std::map<std::string, Preparation> found;
            found[model->id] = service.prepare_here(model->id);
            save_preparations(options.prepare_out, found);
            return kExitOk;
        }

        if (!options.measure_model.empty()) {
            // A copy of the service that measures one model on what its command line names, and
            // ends. What preparing the model found is read, so that it is run the way the
            // service runs it; nothing is written but the file that was asked for.
            platform::fail_quietly();
            install_log_sink(options.log_file, false);
            log::set_level(parse_level(config.log_level));
            config.auto_prepare = false;
            config.preload_default_model = false;
            config.file.clear();
            auto catalog = load_catalog(config);
            TtsService service(make_engine(config), catalog, config);
            save_measurement(options.measure_out, service.measure_here(options.measure_model, options.measure_voice));
            return kExitOk;
        }

        const std::string endpoint = options.endpoint.empty() ? ipc::default_endpoint() : options.endpoint;
        // One service per user and endpoint. A second copy would load the models a second time.
        // An endpoint of its own, named on the command line or in UTTS_ENDPOINT, is a service
        // of its own: it does not keep the user's usual one from running, nor the other way round.
        std::string lock_name = "utts-service";
        std::string own_endpoint = options.endpoint;
        if (own_endpoint.empty()) {
            if (const char * named = std::getenv("UTTS_ENDPOINT"); named && *named) own_endpoint = named;
        }
        for (const char c : own_endpoint) lock_name.push_back(std::isalnum(static_cast<unsigned char>(c)) ? c : '-');
        const auto instance = platform::InstanceLock::try_acquire(lock_name);
        if (!instance) {
            std::fprintf(stderr, "utts-service is already running for this user.\n");
            return kExitAlreadyRunning;
        }

        install_log_sink(options.log_file);
        log::set_level(parse_level(config.log_level));
        apps::on_interrupt([] { g_shutdown.request(); });
        if (!installed_with.problem.empty()) log::warn("install.json was not used: ", installed_with.problem);

        std::error_code ec;
        std::filesystem::create_directories(config.model_dirs.front(), ec);
        auto catalog = load_catalog(config);
        size_t installed = 0;
        size_t downloadable = 0;
        for (const auto & model : catalog->models()) {
            installed += model->installed && !model->built_in ? 1 : 0;
            downloadable += model->built_in ? 0 : 1;
        }

        auto engine = make_engine(config);
        log::info("utts-service ", UTTS_VERSION_STRING, " starting, engine ", engine->name(), " ", engine->version());
        log::info("models: ", installed, " of ", downloadable, " installed in ",
                  platform::utf8_from_path(config.model_dirs.front()));
        if (installed == 0) log::warn("no model is installed yet; synthesis requests will fail until one is");
        if (const auto system = catalog->find_model(kSystemVoicesModel)) {
            log::info("voices of the system: ", system->voices.size(), ", '", system->default_voice, "' when none is named");
        }

        // A model is prepared by a copy of this program: see --prepare above.
        if (const std::filesystem::path program = platform::executable_path(); !program.empty()) {
            const std::filesystem::path catalog_file = std::filesystem::absolute(config.catalog_path, ec);
            config.prepare_elsewhere = [program, catalog_file, options, level = config.log_level](const PrepareJob & job) {
                PrepareOutcome outcome;
                const std::filesystem::path out =
                    platform::user_data_dir() / ("preparing-" + platform::random_hex(4) + ".json");
                std::vector<std::string> arguments{"--prepare", job.model, "--prepare-out", platform::utf8_from_path(out),
                                                   "--catalog", platform::utf8_from_path(catalog_file),
                                                   "--backend", job.backend, "--device", std::to_string(job.device),
                                                   "--threads", std::to_string(job.threads), "--log-level", level};
                for (const auto & dir : job.model_dirs) {
                    arguments.emplace_back("--models-dir");
                    arguments.push_back(platform::utf8_from_path(dir));
                }
                if (!options.config_path.empty()) {
                    arguments.emplace_back("--config");
                    arguments.push_back(platform::utf8_from_path(std::filesystem::absolute(options.config_path)));
                }
                if (options.system_voices) arguments.emplace_back(*options.system_voices ? "--system-voices" : "--no-system-voices");
                if (!options.log_file.empty()) {
                    arguments.emplace_back("--log-file");
                    arguments.push_back(platform::utf8_from_path(std::filesystem::absolute(options.log_file)));
                }
                const platform::ProgramRun run = platform::run_program(program, arguments, kPrepareDeadline, job.cancelled);
                std::error_code gone;
                if (run.ended && run.exit_code == kExitOk) {
                    try {
                        const auto found = load_preparations(out);
                        if (const auto it = found.find(job.model); it != found.end()) {
                            outcome.ended = true;
                            outcome.found = it->second;
                        }
                    } catch (const Error &) {
                    }
                    if (!outcome.ended) outcome.problem = "it ended without saying what it found";
                } else {
                    outcome.problem = what_became_of(run, kPrepareDeadline, "prepares a model");
                }
                std::filesystem::remove(out, gone);
                return outcome;
            };
            // And measured by one, for the check of the computer: see --measure above.
            config.measure_elsewhere = [program, catalog_file, options, level = config.log_level](const MeasureJob & job) {
                MeasureOutcome outcome;
                const std::filesystem::path out =
                    platform::user_data_dir() / ("measuring-" + platform::random_hex(4) + ".json");
                std::vector<std::string> arguments{"--measure", job.model, "--measure-out", platform::utf8_from_path(out),
                                                   "--catalog", platform::utf8_from_path(catalog_file),
                                                   "--backend", job.target.backend, "--device", std::to_string(job.target.device),
                                                   "--threads", std::to_string(job.target.threads), "--log-level", level};
                if (!job.voice.empty()) {
                    arguments.emplace_back("--measure-voice");
                    arguments.push_back(job.voice);
                }
                for (const auto & dir : job.model_dirs) {
                    arguments.emplace_back("--models-dir");
                    arguments.push_back(platform::utf8_from_path(dir));
                }
                if (!options.config_path.empty()) {
                    arguments.emplace_back("--config");
                    arguments.push_back(platform::utf8_from_path(std::filesystem::absolute(options.config_path)));
                }
                if (options.system_voices) arguments.emplace_back(*options.system_voices ? "--system-voices" : "--no-system-voices");
                if (!options.log_file.empty()) {
                    arguments.emplace_back("--log-file");
                    arguments.push_back(platform::utf8_from_path(std::filesystem::absolute(options.log_file)));
                }
                const platform::ProgramRun run = platform::run_program(program, arguments, kMeasureDeadline, job.cancelled);
                std::error_code gone;
                if (run.ended && run.exit_code == kExitOk) {
                    try {
                        outcome.found = load_measurement(out);
                        outcome.ended = true;
                    } catch (const Error &) {
                        outcome.problem = "it ended without saying what it found";
                    }
                } else {
                    outcome.problem = what_became_of(run, kMeasureDeadline, "measures a model");
                }
                std::filesystem::remove(out, gone);
                return outcome;
            };
        }

        TtsService service(std::move(engine), catalog, config);
        api::Api api(service);

        ipc::ServerOptions ipc_options;
        ipc_options.endpoint = endpoint;
        ipc_options.on_shutdown_request = [] { g_shutdown.request(); };
        ipc::Server ipc_server(api, ipc_options);

        // What `status` says of this process. It is in place before the first client can
        // connect: a client that asks whose copy this service is must never find the answer
        // missing because it asked early. The REST server starts after that, so what is said of
        // it is kept under a lock.
        std::mutex rest_mutex;
        std::unique_ptr<rest::Server> rest_server;
        std::string rest_error;
        const std::string program_dir = platform::utf8_from_path(platform::executable_dir());
        api.set_status_extension([&] {
            // `program_dir` tells one copy of the program from another: an installer stops the
            // service of the copy it replaces and no other.
            api::json extra = {{"pid", platform::process_id()},
                               {"endpoint", ipc_server.endpoint()},
                               {"program_dir", program_dir}};
            api::json dirs = api::json::array();
            // As they are now: the folder can be changed while the service runs.
            for (const auto & dir : service.config().model_dirs) dirs.push_back(platform::utf8_from_path(dir));
            extra["model_dirs"] = dirs;
            std::lock_guard<std::mutex> lock(rest_mutex);
            if (rest_server) {
                extra["rest"] = {{"enabled", true},
                                 {"host", rest_server->host()},
                                 {"port", rest_server->port()},
                                 {"token_file", platform::utf8_from_path(default_token_path())}};
            } else {
                extra["rest"] = {{"enabled", false}};
                if (!rest_error.empty()) extra["rest"]["error"] = rest_error;
            }
            return extra;
        });

        try {
            ipc_server.start();
        } catch (const Error & e) {
            if (e.code() != ErrorCode::Busy) throw;
            std::fprintf(stderr, "%s\n", e.what());
            return kExitAlreadyRunning;
        }
        log::info("IPC listening on ", ipc_server.endpoint());

        if (config.rest_enabled) {
            rest::ServerOptions rest_options;
            rest_options.host = config.rest_host;
            rest_options.port = config.rest_port;
            rest_options.allowed_origins = config.rest_allowed_origins;
            rest_options.allowed_hosts = config.rest_allowed_hosts;
            rest_options.require_token = config.rest_require_token;
            rest_options.allow_remote = config.rest_allow_remote;
            rest_options.openapi_path = platform::executable_dir() / "docs" / "openapi.yaml";
            rest_options.on_shutdown_request = [] { g_shutdown.request(); };
            try {
                rest_options.token = load_or_create_token(default_token_path());
                auto starting = std::make_unique<rest::Server>(api, rest_options);
                starting->start();
                log::info("REST listening on http://", starting->host(), ":", starting->port());
                std::lock_guard<std::mutex> lock(rest_mutex);
                rest_server = std::move(starting);
            } catch (const Error & e) {
                // The IPC endpoint is what the desktop integrations need; a busy port must not
                // take the whole service down.
                log::error("REST API not started: ", e.what());
                std::lock_guard<std::mutex> lock(rest_mutex);
                rest_error = e.what();
            }
        }

        g_shutdown.wait();
        log::info("shutting down");
        // Let the reply to a shutdown request reach its client before connections are closed.
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        if (rest_server) rest_server->stop();
        ipc_server.stop();
        api.set_status_extension(nullptr);
        return kExitOk;
    } catch (const Error & e) {
        std::fprintf(stderr, "utts-service: %s\n", e.what());
        log::error("fatal: ", e.what());
        return kExitFailure;
    } catch (const std::exception & e) {
        std::fprintf(stderr, "utts-service: %s\n", e.what());
        return kExitFailure;
    }
}
