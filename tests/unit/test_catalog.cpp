#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <functional>
#include <map>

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

// catalog/models.json itself: the service downloads what it says and installs it on its word.
TEST_CASE("the catalog that ships pins every download, and no voice id means two voices") {
    const auto catalog = Catalog::from_file(platform::path_from_utf8(UTTS_SOURCE_CATALOG));
    REQUIRE_FALSE(catalog->models().empty());
    CHECK(catalog->find_model(catalog->default_model()) != nullptr);

    std::map<std::string, std::string> owners;  // voice id or alias -> model
    const auto claim = [&](const std::string & name, const std::string & model) {
        const auto [entry, fresh] = owners.emplace(name, model);
        INFO("voice ", name, " is in both ", entry->second, " and ", model);
        CHECK(fresh);
    };
    for (const auto & model : catalog->models()) {
        CAPTURE(model->id);
        CHECK_FALSE(model->name.empty());
        CHECK_FALSE(model->license.spdx.empty());
        CHECK(model->license.url.rfind("https://", 0) == 0);
        CHECK_FALSE(model->repo.empty());
        CHECK(model->revision.size() == 40);  // a commit, never a branch that can move
        REQUIRE_FALSE(model->files.empty());
        for (const ModelFile & file : model->files) {
            CAPTURE(file.path);
            CHECK(file.size > 0);
            CHECK(file.sha256.size() == 64);
            CHECK(file.sha256.find_first_not_of("0123456789abcdef") == std::string::npos);
            CHECK(file.path.find("..") == std::string::npos);
        }
        CHECK(model->entry.size() > 5);
        CHECK(std::any_of(model->files.begin(), model->files.end(), [&](const ModelFile & file) { return file.path == model->entry; }));
        if (model->derived_voices) {
            // An entry taken from audio.cpp's specs: nobody of this project tried the model, the
            // entry says so, and its voices are found out when the model is installed.
            CHECK_FALSE(model->verified);
            CHECK(model->voice_aliases.empty());
            for (const std::string & language : model->languages) {
                CAPTURE(language);
                CHECK(model->language_codes.count(language) == 1);
            }
            continue;
        }
        CHECK(model->verified);
        REQUIRE_FALSE(model->voices.empty());
        CHECK(model->find_voice(model->default_voice) != nullptr);
        CHECK(model->sample_rate >= 8000);
        for (const VoiceInfo & voice : model->voices) {
            CAPTURE(voice.id);
            claim(voice.id, model->id);
            CHECK_FALSE(voice.language.empty());
            CHECK_FALSE(voice.name.empty());
        }
        for (const auto & [alias, target] : model->voice_aliases) {
            CAPTURE(alias);
            claim(alias, model->id);
            CHECK(model->find_voice(target) != nullptr);
        }
    }
}
