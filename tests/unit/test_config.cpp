#include <cstdlib>
#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>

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
