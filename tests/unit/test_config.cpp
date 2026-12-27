#include <cstdlib>
#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "utts/core/config.h"
#include "utts/core/error.h"
#include "utts/core/platform/platform.h"

using namespace utts;

namespace {

std::filesystem::path temp_file(const std::string & contents) {
    const auto path = std::filesystem::temp_directory_path() / ("utts-test-" + platform::random_hex(6) + ".json");
    std::ofstream(path, std::ios::binary) << contents;
    return path;
}

}  // namespace

TEST_CASE("the default configuration is local-only") {
    const ServiceConfig config;
    CHECK(config.rest_host == "127.0.0.1");
    CHECK(config.rest_allowed_origins.empty());
    CHECK(config.backend == "cpu");
    CHECK(config.max_loaded_models == 1);
    CHECK(config.effective_threads() >= 1);
    CHECK(config.effective_threads() <= 8);
}

TEST_CASE("config files override defaults key by key") {
    const auto path = temp_file(R"({
        // comments are accepted
        "backend": "cuda", "threads": 6, "idle_unload_seconds": 42, "rest_port": 9000,
        "rest_allowed_origins": ["http://localhost:3000"], "model_dirs": ["C:/models", "D:/more"]})");
    const ServiceConfig config = load_config(path);
    CHECK(config.backend == "cuda");
    CHECK(config.threads == 6);
    CHECK(config.effective_threads() == 6);
    CHECK(config.idle_unload_seconds == 42);
    CHECK(config.rest_port == 9000);
    CHECK(config.rest_allowed_origins == std::vector<std::string>{"http://localhost:3000"});
    CHECK(config.model_dirs.size() == 2);
    CHECK(config.rest_host == "127.0.0.1");  // untouched keys keep their defaults
    std::filesystem::remove(path);
}

TEST_CASE("profiles set a baseline that explicit keys override") {
    ServiceConfig low;
    apply_profile(low, "low-power");
    CHECK(low.backend == "cpu");
    CHECK(low.threads >= 1);
    CHECK(low.threads <= 4);
    CHECK(low.idle_unload_seconds == 60);

    ServiceConfig fast;
    apply_profile(fast, "performance");
    CHECK(fast.backend == "best");
    CHECK(fast.preload_default_model);
    CHECK(fast.max_loaded_models == 2);

    CHECK_THROWS_AS(apply_profile(low, "turbo"), Error);

    const auto path = temp_file(R"({"profile": "performance", "backend": "cpu"})");
    const ServiceConfig config = load_config(path);
    CHECK(config.profile == "performance");
    CHECK(config.backend == "cpu");
    CHECK(config.preload_default_model);
    std::filesystem::remove(path);
}

TEST_CASE("bad config files are reported, missing ones fall back to defaults") {
    auto path = temp_file("{ nope");
    CHECK_THROWS_AS(load_config(path), Error);
    std::filesystem::remove(path);

    path = temp_file(R"({"threads": "many"})");
    CHECK_THROWS_AS(load_config(path), Error);
    std::filesystem::remove(path);

    path = temp_file("[1, 2]");
    CHECK_THROWS_AS(load_config(path), Error);
    std::filesystem::remove(path);

    CHECK(load_config_or_default("definitely-missing-config.json").rest_port == ServiceConfig{}.rest_port);
    CHECK_THROWS_AS(load_config("definitely-missing-config.json"), Error);
}

TEST_CASE("save_config round-trips") {
    ServiceConfig config;
    config.backend = "vulkan";
    config.threads = 3;
    config.max_loaded_models = 4;
    config.rest_port = 7999;
    config.rest_require_token = true;
    config.default_model = "kokoro-82m";
    config.model_dirs = {platform::path_from_utf8("D:/modelos/años")};
    const auto path = std::filesystem::temp_directory_path() / ("utts-test-" + platform::random_hex(6)) / "config.json";
    save_config(path, config);
    const ServiceConfig loaded = load_config(path);
    CHECK(loaded.backend == "vulkan");
    CHECK(loaded.threads == 3);
    CHECK(loaded.max_loaded_models == 4);
    CHECK(loaded.rest_port == 7999);
    CHECK(loaded.rest_require_token);
    CHECK(loaded.default_model == "kokoro-82m");
    REQUIRE(loaded.model_dirs.size() == 1);
    CHECK(loaded.model_dirs[0] == config.model_dirs[0]);
    std::filesystem::remove_all(path.parent_path());
}

TEST_CASE("an environment variable set for libraries is the one getenv() answers") {
    const std::string name = "UTTS_TEST_" + platform::random_hex(4);
    CHECK(std::getenv(name.c_str()) == nullptr);
    platform::set_environment_for_libraries(name, "one");
    const char * value = std::getenv(name.c_str());
    REQUIRE(value != nullptr);
    CHECK(std::string(value) == "one");
    platform::set_environment_for_libraries(name, "two");
    CHECK(std::string(std::getenv(name.c_str())) == "two");
}

TEST_CASE("a models folder is named by its full path, on any drive, and tidied") {
    const auto folder = [](const char * text) { return platform::utf8_from_path(models_dir_from_setting(text)); };
#ifdef _WIN32
    CHECK(folder("D:\\Speech\\models") == "D:\\Speech\\models");
    CHECK(folder("D:\\Speech\\models\\") == "D:\\Speech\\models");
    CHECK(folder("d:/Speech/other/../models/") == "d:\\Speech\\models");
    CHECK(folder("E:\\") == "E:\\");  // a whole drive is a folder too
    CHECK(folder("\\\\server\\share\\models") == "\\\\server\\share\\models");
    CHECK(folder("D:\\Voces en espa\xC3\xB1ol") == "D:\\Voces en espa\xC3\xB1ol");
    for (const char * bad : {"", "models", "..\\models", "D:models", "\\models", "/models"}) {
        CAPTURE(bad);
        CHECK_THROWS_AS(models_dir_from_setting(bad), Error);
    }
#else
    CHECK(folder("/srv/speech/models") == "/srv/speech/models");
    CHECK(folder("/srv/speech/models/") == "/srv/speech/models");
    CHECK(folder("/srv/speech/other/../models/") == "/srv/speech/models");
    CHECK(folder("/") == "/");
    CHECK(folder("/srv/voces en espa\xC3\xB1ol") == "/srv/voces en espa\xC3\xB1ol");
    for (const char * bad : {"", "models", "../models", "~/models"}) {
        CAPTURE(bad);
        CHECK_THROWS_AS(models_dir_from_setting(bad), Error);
    }
#endif
    SettingsChange change;
    CHECK(change.empty());
    change.models_dir = "models";
    CHECK_FALSE(change.empty());
    CHECK_THROWS_AS(validate(change), Error);
}

TEST_CASE("the model folders are written into a configuration file next to what is there") {
    const auto path = temp_file(R"({"rest_port": 7799, "note": "kept", "model_dirs": ["/somewhere/old"], "threads": 2})");
    const std::filesystem::path first = std::filesystem::temp_directory_path() / "utts first";
    const std::filesystem::path second = std::filesystem::temp_directory_path() / "utts-second";
    save_model_dirs(path, {first, second});
    ServiceConfig loaded = load_config(path);
    REQUIRE(loaded.model_dirs.size() == 2);
    CHECK(loaded.model_dirs[0] == first);
    CHECK(loaded.model_dirs[1] == second);
    CHECK(loaded.rest_port == 7799);
    CHECK(loaded.threads == 2);
    {
        std::ifstream file(path, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(file)), {});
        CHECK(text.find("\"note\"") != std::string::npos);
    }
    // The other settings are written without the folders: those have their own moment.
    SettingsChange change;
    change.threads = 5;
    change.models_dir = platform::utf8_from_path(second);
    save_settings(path, change);
    loaded = load_config(path);
    CHECK(loaded.threads == 5);
    REQUIRE(loaded.model_dirs.size() == 2);
    CHECK(loaded.model_dirs[0] == first);

    // A file that is not there yet is made; one that is not JSON is left as it is.
    std::filesystem::remove(path);
    save_model_dirs(path, {second});
    REQUIRE(load_config(path).model_dirs.size() == 1);
    std::ofstream(path, std::ios::binary | std::ios::trunc) << "{ not json";
    CHECK_THROWS_AS(save_model_dirs(path, {first}), Error);
    {
        std::ifstream file(path, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(file)), {});
        CHECK(text == "{ not json");
    }
    std::filesystem::remove(path);
}

TEST_CASE("what an installer leaves next to the program says where its models go") {
    const std::filesystem::path program = std::filesystem::temp_directory_path() / ("utts-test-" + platform::random_hex(6));
    std::filesystem::create_directories(program);
    const auto with = [&](const std::string & text) {
        std::ofstream(program / "install.json", std::ios::binary | std::ios::trunc) << text;
        return load_install_defaults(program);
    };
    // Nothing was left: the per-user default holds, and that is not a problem.
    CHECK(load_install_defaults(program).models_dir.empty());
    CHECK(load_install_defaults(program).problem.empty());

    // A full path, on whichever drive, is taken as it is.
    const std::filesystem::path elsewhere = std::filesystem::temp_directory_path() / "utts models" / "here";
    const std::u8string spelt = elsewhere.generic_u8string();
    InstallDefaults defaults = with(R"({"models_dir": ")" + std::string(spelt.begin(), spelt.end()) + R"(/"})");
    CHECK(defaults.problem.empty());
    CHECK(defaults.models_dir == elsewhere);

    // One that is not starts at the program's folder: a copy that is carried around keeps its
    // models with it.
    defaults = with(R"({"models_dir": "models"})");
    CHECK(defaults.problem.empty());
    CHECK(defaults.models_dir == program / "models");
    defaults = with(R"({"models_dir": "data/../models/"})");
    CHECK(defaults.models_dir == program / "models");

    // Nothing chosen, in the ways an installer may write that.
    CHECK(with(R"({})").models_dir.empty());
    CHECK(with(R"({"models_dir": ""})").models_dir.empty());
    CHECK(with(R"({"models_dir": null, "other": 1})").models_dir.empty());
    CHECK(with(R"({"models_dir": null})").problem.empty());

    // A file that cannot be used is said to be so, and the service starts all the same.
    for (const char * broken : {"{ not json", "[1, 2]", R"({"models_dir": 7})"}) {
        CAPTURE(broken);
        defaults = with(broken);
        CHECK(defaults.models_dir.empty());
        CHECK_FALSE(defaults.problem.empty());
    }
#ifdef _WIN32
    // On Windows a path with a root and no drive is neither full nor inside the program's folder.
    defaults = with(R"({"models_dir": "/models"})");
    CHECK(defaults.models_dir.empty());
    CHECK_FALSE(defaults.problem.empty());
#endif
    std::error_code ec;
    std::filesystem::remove_all(program, ec);
}

TEST_CASE("UTTS_DATA_DIR takes the place of the per-user folders, when it is a full path") {
    const std::filesystem::path usual_config = default_config_path();
    const std::filesystem::path usual_models = default_models_dir();
    const std::filesystem::path carried = std::filesystem::temp_directory_path() / "utts carried";
    platform::set_environment_for_libraries("UTTS_DATA_DIR", platform::utf8_from_path(carried));
    CHECK(default_config_path() == carried / "config.json");
    CHECK(default_token_path() == carried / "api-token");
    CHECK(default_models_dir() == carried / "models");
    // A folder named from wherever the program happened to be started is not one.
    platform::set_environment_for_libraries("UTTS_DATA_DIR", "somewhere");
    CHECK(default_config_path() == usual_config);
    platform::set_environment_for_libraries("UTTS_DATA_DIR", "");
    CHECK(default_config_path() == usual_config);
    CHECK(default_models_dir() == usual_models);
}

TEST_CASE("a path handed to a library that reads narrow text names the same file, whatever letters it has") {
    const std::filesystem::path plain = std::filesystem::temp_directory_path() / ("utts-plain-" + platform::random_hex(6));
    std::ofstream(plain) << "x";
    CHECK(platform::path_for_narrow_api(plain) == platform::utf8_from_path(plain));

    // "utts-niño-日本": the folder of a user whose name is not written in plain letters.
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() /
        platform::path_from_utf8("utts-ni\xC3\xB1o-\xE6\x97\xA5\xE6\x9C\xAC-" + platform::random_hex(6));
    std::filesystem::create_directories(folder);
    const std::filesystem::path file = folder / "model.gguf";
    std::ofstream(file) << "x";
    try {
        const std::string narrow = platform::path_for_narrow_api(file);
        // What such a library makes of the text: a path, read in the code page of the process.
        std::error_code ec;
        CHECK(std::filesystem::equivalent(std::filesystem::path(narrow), file, ec));
        CHECK_FALSE(ec);
    } catch (const Error & e) {
        // Only a Windows where the code page is not UTF-8 and the drive keeps no short names.
        CHECK(e.code() == ErrorCode::IoError);
        MESSAGE("this machine cannot hand that path to a library that reads narrow text: " << std::string(e.what()));
    }
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
    std::filesystem::remove(plain, ec);
}
