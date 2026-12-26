#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <functional>

#include "utts/core/error.h"
#include "utts/core/models/catalog.h"
#include "utts/core/platform/platform.h"

using namespace utts;

namespace {

const char * kCatalog = R"({
  "schema_version": 1,
  "default_model": "small",
  "model_aliases": {"tts-1": "", "big-alias": "big"},
  "models": [
    {"id": "small", "name": "Small", "family": "fam_small", "tier": "light", "precision": "q8_0",
     "verified": true, "sample_rate": 24000,
     "license": {"spdx": "Apache-2.0", "url": "https://example.org", "commercial_use": "yes"},
     "languages": ["en-US", "es-ES"], "backends": ["cpu"],
     "capabilities": {"streaming": true, "voice_cloning": false},
     "max_chunk_chars": 240, "max_chunk_chars_by_language": {"zh": 100},
     "download": {"repo": "org/repo", "revision": "abc", "files": [
        {"repo_path": "Small/small.gguf", "path": "Small/small.gguf", "size": 7, "sha256": "00"}]},
     "entry": "Small/small.gguf", "memory": {"ram_mb": 300, "vram_mb": 0},
     "default_voice": "ann",
     "voices": [
        {"id": "ann", "name": "Ann", "language": "en-US", "engine_language": "en-us", "gender": "female"},
        {"id": "eva", "name": "Eva", "language": "es-ES", "engine_language": "es", "gender": "female"}],
     "voice_aliases": {"alloy": "ann"},
     "request_options": {"steps": 8}},
    {"id": "big", "family": "fam_big", "entry": "Big/big.gguf",
     "download": {"files": [{"repo_path": "Big/big.gguf", "path": "Big/big.gguf", "size": 3},
                            {"repo_path": "Big/extra.bin", "path": "Big/extra.bin", "size": 2}]},
     "voices": [{"id": "max", "language": "en-GB", "engine_language": "en-gb"}]}
  ]})";

struct TempRoot {
    std::filesystem::path path = std::filesystem::temp_directory_path() / ("utts-test-" + platform::random_hex(6));
    TempRoot() { std::filesystem::create_directories(path); }
    ~TempRoot() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    void write(const std::string & relative, const std::string & contents) const {
        const auto file = path / relative;
        std::filesystem::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary) << contents;
    }
};

ErrorCode code_of(const std::function<void()> & action) {
    try {
        action();
    } catch (const Error & e) {
        return e.code();
    }
    return ErrorCode::Ok;
}

}  // namespace

TEST_CASE("catalog parsing") {
    const auto catalog = Catalog::from_text(kCatalog);
    REQUIRE(catalog->models().size() == 2);
    CHECK(catalog->default_model() == "small");

    const auto small = catalog->find_model("small");
    REQUIRE(small);
    CHECK(small->name == "Small");
    CHECK(small->family == "fam_small");
    CHECK(small->verified);
    CHECK(small->license.spdx == "Apache-2.0");
    CHECK(small->license.commercial_use == "yes");
    CHECK(small->sample_rate == 24000);
    CHECK(small->streaming);
    CHECK_FALSE(small->voice_cloning);
    CHECK(small->max_chunk_chars_by_language.at("zh") == 100);
    CHECK(small->repo == "org/repo");
    CHECK(small->revision == "abc");
    CHECK(small->download_bytes == 7);
    CHECK(small->ram_mb == 300);
    CHECK(small->voices.size() == 2);
    CHECK(small->request_options.at("steps") == "8");  // non-string option values are stringified
    CHECK_FALSE(small->installed);

    const auto big = catalog->find_model("big");
    REQUIRE(big);
    CHECK(big->name == "big");            // defaults to the id
    CHECK(big->default_voice == "max");   // defaults to the first voice
    CHECK(big->download_bytes == 5);
    CHECK(big->license.commercial_use == "unclear");
    CHECK_FALSE(catalog->find_model("nope"));
}

TEST_CASE("malformed catalogs are rejected with a clear error") {
    CHECK(code_of([] { Catalog::from_text("{not json"); }) == ErrorCode::InvalidArgument);
    CHECK(code_of([] { Catalog::from_text(R"({"models": []})"); }) == ErrorCode::InvalidArgument);
    CHECK(code_of([] { Catalog::from_text(R"({"models": [{"id": "x"}]})"); }) == ErrorCode::InvalidArgument);
    CHECK(code_of([] { Catalog::from_text(R"({"nothing": 1})"); }) == ErrorCode::InvalidArgument);
    CHECK(code_of([] { Catalog::from_file("this-file-does-not-exist.json"); }) == ErrorCode::IoError);
}

TEST_CASE("a model is installed only when every file is present with its expected size") {
    TempRoot root;
    const auto catalog = Catalog::from_text(kCatalog);
    catalog->set_model_roots({root.path});
    CHECK_FALSE(catalog->find_model("small")->installed);

    root.write("Small/small.gguf", "1234");  // partial download: 4 of 7 bytes
    catalog->refresh();
    CHECK_FALSE(catalog->find_model("small")->installed);

    root.write("Small/small.gguf", "1234567");
    catalog->refresh();
    const auto small = catalog->find_model("small");
    CHECK(small->installed);
    CHECK(small->entry_path == root.path / "Small" / "small.gguf");

    root.write("Big/big.gguf", "123");  // the second file of the package is still missing
    catalog->refresh();
    CHECK_FALSE(catalog->find_model("big")->installed);
    root.write("Big/extra.bin", "12");
    catalog->refresh();
    CHECK(catalog->find_model("big")->installed);

    std::filesystem::remove(root.path / "Small" / "small.gguf");
    catalog->refresh();
    CHECK_FALSE(catalog->find_model("small")->installed);
}

TEST_CASE("models are found in any configured root") {
    TempRoot first;
    TempRoot second;
    second.write("Small/small.gguf", "1234567");
    const auto catalog = Catalog::from_text(kCatalog);
    catalog->set_model_roots({first.path, second.path});
    const auto small = catalog->find_model("small");
    REQUIRE(small->installed);
    CHECK(small->entry_path == second.path / "Small" / "small.gguf");
    CHECK(catalog->model_roots().size() == 2);
}

TEST_CASE("voice and model resolution") {
    TempRoot root;
    root.write("Small/small.gguf", "1234567");
    root.write("Big/big.gguf", "123");
    root.write("Big/extra.bin", "12");
    const auto catalog = Catalog::from_text(kCatalog);
    catalog->set_model_roots({root.path});

    SUBCASE("defaults") {
        const ResolvedVoice resolved = catalog->resolve("", "");
        CHECK(resolved.model->id == "small");
        CHECK(resolved.voice.id == "ann");
        CHECK(resolved.voice.engine_language == "en-us");
    }
    SUBCASE("explicit voice and alias") {
        CHECK(catalog->resolve("small", "eva").voice.id == "eva");
        CHECK(catalog->resolve("small", "alloy").voice.id == "ann");
    }
    SUBCASE("model aliases") {
        CHECK(catalog->resolve("tts-1", "").model->id == "small");  // empty target: the default model
        CHECK(catalog->resolve("big-alias", "").model->id == "big");
    }
    SUBCASE("model/voice") {
        const ResolvedVoice resolved = catalog->resolve("", "big/max");
        CHECK(resolved.model->id == "big");
        CHECK(resolved.voice.id == "max");
    }
    SUBCASE("a voice of another installed model is found when no model is named") {
        CHECK(catalog->resolve("", "max").model->id == "big");
        // An OpenAI-style placeholder model name does not pin the model either.
        CHECK(catalog->resolve("tts-1", "max").model->id == "big");
        // Naming the model does.
        CHECK(code_of([&] { catalog->resolve("small", "max"); }) == ErrorCode::NotFound);
    }
    SUBCASE("blend expressions keep the expression and take metadata from the first voice") {
        const ResolvedVoice resolved = catalog->resolve("small", "eva(1)+ann(0.5)");
        CHECK(resolved.voice.id == "eva(1)+ann(0.5)");
        CHECK(resolved.voice.engine_language == "es");
        CHECK(code_of([&] { catalog->resolve("small", "nobody+ann"); }) == ErrorCode::NotFound);
    }
    SUBCASE("errors") {
        CHECK(code_of([&] { catalog->resolve("nope", ""); }) == ErrorCode::NotFound);
        CHECK(code_of([&] { catalog->resolve("", "nobody"); }) == ErrorCode::NotFound);
        std::filesystem::remove(root.path / "Big" / "extra.bin");
        catalog->refresh();
        CHECK(code_of([&] { catalog->resolve("big", ""); }) == ErrorCode::ModelNotInstalled);
    }
    SUBCASE("changing the default model") {
        catalog->set_default_model("big");
        CHECK(catalog->resolve("", "").model->id == "big");
        CHECK(code_of([&] { catalog->set_default_model("nope"); }) == ErrorCode::NotFound);
    }
}
