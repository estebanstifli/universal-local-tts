// Installing and removing models: the checksum, and the downloader against a server that
// behaves and against one that does not.

#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

#include "fake_fetcher.h"
#include "service_fixture.h"
#include "utts/core/models/downloader.h"
#include "utts/core/models/sha256.h"
#include "utts/core/platform/platform.h"

using namespace utts;
using namespace utts::test;
using State = DownloadStatus::State;

namespace {

std::string sha256(const std::string & text) {
    Sha256 hash;
    hash.update(text.data(), text.size());
    return hash.hex();
}

std::string contents(const std::filesystem::path & path) {
    std::ifstream file(path, std::ios::binary);
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

// Something that does not compress into a pattern a broken resume could reproduce by accident.
std::string noise(size_t size, unsigned seed) {
    std::string bytes(size, '\0');
    uint32_t value = seed * 2654435761u + 1;
    for (char & byte : bytes) {
        value = value * 1664525u + 1013904223u;
        byte = static_cast<char>(value >> 24);
    }
    return bytes;
}

const char * const kBase = "https://models.example";

// One model of two files, which is not installed, in an empty models folder.
struct Downloads {
    std::filesystem::path root = std::filesystem::temp_directory_path() / ("utts-dl-" + platform::random_hex(6));
    std::string weights = noise(1000, 1);
    std::string voices = noise(300, 2);
    std::shared_ptr<FakeServer> server = std::make_shared<FakeServer>();
    std::shared_ptr<Catalog> catalog;
    std::unique_ptr<ModelDownloader> downloader;

    explicit Downloads(const std::string & weights_digest = {}, ModelDownloader::Options options = {}) {
        std::filesystem::create_directories(root);
        const std::string catalog_text =
            R"({"default_model": "delta", "model_aliases": {"d": "delta"}, "models": [
              {"id": "delta", "family": "fake", "entry": "Delta/delta.bin", "default_voice": "v",
               "voices": [{"id": "v", "language": "en-US", "engine_language": "en"}],
               "download": {"repo": "org/some repo", "revision": "rev1", "files": [
                 {"repo_path": "Delta/delta.bin", "path": "Delta/delta.bin", "size": 1000, "sha256": ")" +
            (weights_digest.empty() ? sha256(weights) : weights_digest == "none" ? std::string() : weights_digest) + R"("},
                 {"repo_path": "Delta/voices/all.bin", "path": "Delta/voices/all.bin", "size": 300, "sha256": ")" +
            sha256(voices) + R"("}]}},
              {"id": "nowhere", "family": "fake", "entry": "nowhere.bin", "default_voice": "v",
               "voices": [{"id": "v", "language": "en-US", "engine_language": "en"}]}
            ]})";
        catalog = Catalog::from_text(catalog_text);
        catalog->set_model_roots({root});
        server->files[weights_url()] = weights;
        server->files[voices_url()] = voices;
        options.base_url = options.base_url.empty() || options.base_url == "https://huggingface.co" ? kBase : options.base_url;
        options.retry_wait_ms = 1;
        downloader = std::make_unique<ModelDownloader>(catalog, std::make_unique<FakeFetcher>(server), options);
    }
    ~Downloads() {
        server->open_gate();
        downloader.reset();
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }

    static std::string weights_url() { return std::string(kBase) + "/org/some%20repo/resolve/rev1/Delta/delta.bin"; }
    static std::string voices_url() { return std::string(kBase) + "/org/some%20repo/resolve/rev1/Delta/voices/all.bin"; }
    std::filesystem::path weights_path() const { return root / "Delta" / "delta.bin"; }
    std::filesystem::path voices_path() const { return root / "Delta" / "voices" / "all.bin"; }

    DownloadStatus status() const {
        for (const DownloadStatus & status : downloader->list()) {
            if (status.model == "delta") return status;
        }
        return {};
    }
    // Waits for the download to end, one way or another.
    DownloadStatus finished(int timeout_ms = 10000) const {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        while (status().active() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return status();
    }
    bool installed() const { return catalog->find_model("delta")->installed; }
};

}  // namespace

TEST_CASE("sha256: the digests of the standard's own examples") {
    CHECK(sha256("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(sha256("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(sha256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    CHECK(sha256(std::string(1000000, 'a')) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

TEST_CASE("sha256: the digest does not depend on how the data is cut") {
    const std::string data = noise(5000, 7);
    const std::string whole = sha256(data);
    for (const size_t step : {size_t{1}, size_t{3}, size_t{55}, size_t{56}, size_t{63}, size_t{64}, size_t{65}, size_t{1000}}) {
        Sha256 hash;
        for (size_t at = 0; at < data.size(); at += step) hash.update(data.data() + at, std::min(step, data.size() - at));
        CHECK_MESSAGE(hash.hex() == whole, "in pieces of " << step);
    }
}

TEST_CASE("downloads: a model is fetched, checked and put in place") {
    Downloads t;
    CHECK_FALSE(t.installed());
    const DownloadStatus queued = t.downloader->start("delta");
    CHECK(queued.model == "delta");
    CHECK(queued.bytes_total == 1300);
    CHECK(queued.active());

    const DownloadStatus done = t.finished();
    CHECK(done.state == State::Done);
    CHECK(done.bytes_done == 1300);
    CHECK(done.error.empty());
    CHECK(t.installed());
    CHECK(contents(t.weights_path()) == t.weights);
    CHECK(contents(t.voices_path()) == t.voices);
    CHECK_FALSE(std::filesystem::exists(t.weights_path().string() + ".part"));
    CHECK_FALSE(std::filesystem::exists(t.voices_path().string() + ".part"));

    // The address is built from the catalog alone, with the repository's revision pinned.
    const auto requests = t.server->seen();
    REQUIRE(requests.size() == 2);
    CHECK(requests[0].url == Downloads::weights_url());
    CHECK(requests[0].offset == 0);
    CHECK(requests[1].url == Downloads::voices_url());

    // Asked again, there is nothing to do and nothing is fetched.
    CHECK(t.downloader->start("d").state == State::Done);
    CHECK(t.server->seen().size() == 2);
}

TEST_CASE("downloads: the default model is the one an empty name asks for, and unknown ones are refused") {
    Downloads t;
    CHECK(t.downloader->start("").model == "delta");
    CHECK(t.finished().state == State::Done);
    CHECK_THROWS_AS(t.downloader->start("no-such-model"), Error);
    // A model the catalog has no source for.
    try {
        t.downloader->start("nowhere");
        FAIL("a model without a source was accepted");
    } catch (const Error & e) {
        CHECK(e.code() == ErrorCode::InvalidArgument);
    }
}

TEST_CASE("downloads: a transfer that breaks is continued from where it stopped") {
    Downloads t;
    t.server->break_after = 400;
    t.server->breaks_left = 1;
    t.downloader->start("delta");
    const DownloadStatus done = t.finished();
    REQUIRE(done.state == State::Done);
    CHECK(contents(t.weights_path()) == t.weights);
    const auto requests = t.server->seen();
    REQUIRE(requests.size() == 3);
    CHECK(requests[0].offset == 0);
    CHECK(requests[1].url == Downloads::weights_url());
    CHECK(requests[1].offset == 400);  // not from the start
}

TEST_CASE("downloads: a server that does not continue files is asked for the whole file") {
    Downloads t;
    t.server->ranges = false;
    t.server->break_after = 250;
    t.server->breaks_left = 1;
    t.downloader->start("delta");
    REQUIRE(t.finished().state == State::Done);
    CHECK(contents(t.weights_path()) == t.weights);  // not 250 bytes followed by all of it again
}

TEST_CASE("downloads: a server that keeps failing ends the download with what it said") {
    ModelDownloader::Options options;
    options.retries = 2;
    Downloads t({}, options);
    t.server->break_after = 0;
    t.server->breaks_left = 100;
    t.downloader->start("delta");
    const DownloadStatus failed = t.finished();
    CHECK(failed.state == State::Failed);
    CHECK(failed.code == ErrorCode::IoError);
    CHECK(failed.error.find("connection was lost") != std::string::npos);
    CHECK(t.server->seen().size() == 3);  // the first attempt and two more
    CHECK_FALSE(t.installed());
}

TEST_CASE("downloads: an answer that trying again will not change is not tried again") {
    Downloads t;
    t.server->status = 404;
    t.downloader->start("delta");
    const DownloadStatus failed = t.finished();
    CHECK(failed.state == State::Failed);
    CHECK(failed.error.find("404") != std::string::npos);
    CHECK(failed.error.find(Downloads::weights_url()) != std::string::npos);
    CHECK(t.server->seen().size() == 1);

    // Once the server is well again, the same request works.
    t.server->status = 0;
    t.downloader->start("delta");
    CHECK(t.finished().state == State::Done);
}

TEST_CASE("downloads: a file that does not match the catalog's checksum is never installed") {
    Downloads t(std::string(64, '0'));
    t.downloader->start("delta");
    const DownloadStatus failed = t.finished();
    CHECK(failed.state == State::Failed);
    CHECK(failed.error.find("checksum") != std::string::npos);
    CHECK_FALSE(t.installed());
    CHECK_FALSE(std::filesystem::exists(t.weights_path()));
    CHECK_FALSE(std::filesystem::exists(t.weights_path().string() + ".part"));  // nothing to continue from
}

TEST_CASE("downloads: a file the catalog has no checksum for is not downloaded at all") {
    Downloads t("none");
    try {
        t.downloader->start("delta");
        FAIL("a file without a checksum was accepted");
    } catch (const Error & e) {
        CHECK(e.code() == ErrorCode::InvalidArgument);
        CHECK(std::string(e.what()).find("no checksum") != std::string::npos);
    }
    CHECK(t.server->seen().empty());  // the server was not even asked
    CHECK_FALSE(std::filesystem::exists(t.weights_path().string() + ".part"));
}

TEST_CASE("downloads: what the server sends beyond the catalog's size is not installed") {
    Downloads t;
    t.server->files[Downloads::weights_url()] = t.weights + "more";
    t.downloader->start("delta");
    const DownloadStatus failed = t.finished();
    CHECK(failed.state == State::Failed);
    CHECK(failed.error.find("larger") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(t.weights_path()));
}

TEST_CASE("downloads: cancelling keeps what was received, and the next attempt goes on from there") {
    Downloads t;
    t.server->gate_closed = true;
    t.downloader->start("delta");
    REQUIRE(t.server->wait_until_waiting());
    CHECK(t.status().state == State::Downloading);
    CHECK(t.status().bytes_done == 64);
    // Asking again while it runs neither restarts it nor queues it twice.
    CHECK(t.downloader->start("delta").state == State::Downloading);

    // The transfer is stalled, as on a connection that went quiet: cancelling does not wait
    // for it to move again.
    CHECK(t.downloader->cancel("delta") == 1);
    const DownloadStatus cancelled = t.finished(3000);
    CHECK(cancelled.state == State::Cancelled);
    t.server->open_gate();
    CHECK(cancelled.error.empty());
    CHECK_FALSE(t.installed());
    const uint64_t kept = std::filesystem::file_size(t.weights_path().string() + ".part");
    CHECK(kept >= 64);
    CHECK(kept < 1000);
    CHECK(t.downloader->cancel("delta") == 0);  // nothing left to cancel

    t.downloader->start("delta");
    REQUIRE(t.finished().state == State::Done);
    CHECK(contents(t.weights_path()) == t.weights);
    const auto requests = t.server->seen();
    REQUIRE(requests.size() >= 2);
    CHECK(requests[1].offset == kept);
}

TEST_CASE("downloads: leftovers that cannot belong to the file are thrown away") {
    Downloads t;
    std::filesystem::create_directories(t.weights_path().parent_path());
    std::ofstream(t.weights_path().string() + ".part", std::ios::binary) << std::string(5000, 'x');
    t.downloader->start("delta");
    REQUIRE(t.finished().state == State::Done);
    CHECK(contents(t.weights_path()) == t.weights);
    CHECK(t.server->seen().at(0).offset == 0);
}

TEST_CASE("downloads: a disk without room is found out before anything is fetched") {
    ModelDownloader::Options options;
    options.reserve_bytes = ~uint64_t{0} / 4;
    Downloads t({}, options);
    t.downloader->start("delta");
    const DownloadStatus failed = t.finished();
    CHECK(failed.state == State::Failed);
    CHECK(failed.error.find("not enough free space") != std::string::npos);
    CHECK(t.server->seen().empty());
}

TEST_CASE("downloads: only https, or this machine, is downloaded from") {
    for (const char * const base : {"http://models.example", "ftp://models.example", "http://127.0.0.1.example", "models.example", ""}) {
        ModelDownloader::Options options;
        options.base_url = base;
        std::shared_ptr<Catalog> catalog = Catalog::from_text(R"({"default_model": "m", "models": [
            {"id": "m", "family": "fake", "entry": "m.bin", "default_voice": "v",
             "voices": [{"id": "v", "language": "en-US", "engine_language": "en"}],
             "download": {"repo": "o/r", "revision": "r", "files": [{"repo_path": "m.bin", "size": 1}]}}]})");
        const std::filesystem::path root = std::filesystem::temp_directory_path() / ("utts-dl-" + platform::random_hex(6));
        catalog->set_model_roots({root});
        const auto server = std::make_shared<FakeServer>();
        ModelDownloader downloader(catalog, std::make_unique<FakeFetcher>(server), options);
        try {
            downloader.start("m");
            FAIL("accepted " << base);
        } catch (const Error & e) {
            CHECK_MESSAGE(e.code() == ErrorCode::InvalidArgument, base);
        }
        CHECK(server->seen().empty());
    }
}

TEST_CASE("downloads: a catalog cannot make the service write outside its models folder") {
    for (const char * const path : {"../escape.bin", "/abs/escape.bin", "C:/escape.bin", "a/../../escape.bin", "a\\\\..\\\\escape.bin"}) {
        const std::shared_ptr<Catalog> catalog = Catalog::from_text(std::string(R"({"default_model": "m", "models": [
            {"id": "m", "family": "fake", "entry": "m.bin", "default_voice": "v",
             "voices": [{"id": "v", "language": "en-US", "engine_language": "en"}],
             "download": {"repo": "o/r", "revision": "r", "files": [{"repo_path": "m.bin", "path": ")") +
                                                                    path + R"(", "size": 1}]}}]})");
        const std::filesystem::path root = std::filesystem::temp_directory_path() / ("utts-dl-" + platform::random_hex(6));
        catalog->set_model_roots({root});
        const auto server = std::make_shared<FakeServer>();
        ModelDownloader downloader(catalog, std::make_unique<FakeFetcher>(server), {});
        CHECK_THROWS_AS_MESSAGE(downloader.start("m"), Error, path);
        CHECK(server->seen().empty());
    }
}

TEST_CASE("downloads: removing a model deletes its files and the folders it brought") {
    Downloads t;
    t.downloader->start("delta");
    REQUIRE(t.finished().state == State::Done);
    std::ofstream(t.root / "keep.txt") << "somebody else's";

    CHECK(t.downloader->remove("d") == 1300);
    CHECK_FALSE(t.installed());
    CHECK_FALSE(std::filesystem::exists(t.root / "Delta"));
    CHECK(std::filesystem::exists(t.root / "keep.txt"));
    CHECK(t.downloader->list().empty());
    // Nothing to remove is not an error; an unknown model is.
    CHECK(t.downloader->remove("delta") == 0);
    CHECK_THROWS_AS(t.downloader->remove("no-such-model"), Error);
}

TEST_CASE("downloads: removing also clears what an interrupted download left, but not while it runs") {
    Downloads t;
    t.server->gate_closed = true;
    t.downloader->start("delta");
    REQUIRE(t.server->wait_until_waiting());
    try {
        t.downloader->remove("delta");
        FAIL("removed a model that was being downloaded");
    } catch (const Error & e) {
        CHECK(e.code() == ErrorCode::Busy);
    }
    t.downloader->cancel("");
    t.server->open_gate();
    REQUIRE(t.finished().state == State::Cancelled);
    CHECK(t.downloader->remove("delta") > 0);
    CHECK_FALSE(std::filesystem::exists(t.root / "Delta"));
}

TEST_CASE("downloads: a model that lives in another folder is not deleted from there") {
    Downloads t;
    const std::filesystem::path other = std::filesystem::temp_directory_path() / ("utts-dl-" + platform::random_hex(6));
    std::filesystem::create_directories(other / "Delta" / "voices");
    std::ofstream(other / "Delta" / "delta.bin", std::ios::binary) << t.weights;
    std::ofstream(other / "Delta" / "voices" / "all.bin", std::ios::binary) << t.voices;
    t.catalog->set_model_roots({t.root, other});
    REQUIRE(t.installed());
    try {
        t.downloader->remove("delta");
        FAIL("deleted a model from a folder that is not the service's");
    } catch (const Error & e) {
        CHECK(e.code() == ErrorCode::Unsupported);
    }
    CHECK(std::filesystem::exists(other / "Delta" / "delta.bin"));
    std::error_code ec;
    std::filesystem::remove_all(other, ec);
}

TEST_CASE("downloads: the service unloads a model before deleting it, and refuses while it is being used") {
    Fixture f;
    f.service->load_model("alpha");
    REQUIRE(f.service->loaded_models().size() == 1);
    CHECK(f.service->remove_model("alpha") == 7);
    CHECK(f.service->loaded_models().empty());
    CHECK_FALSE(f.catalog->find_model("alpha")->installed);
    CHECK_FALSE(std::filesystem::exists(f.root / "alpha.bin"));

    f.state->close_gate();
    SynthesisRequest request;
    request.text = "Something long enough to keep the engine busy for a while.";
    request.model = "beta";
    const auto job = f.service->submit(request);
    REQUIRE(f.state->wait_until_blocked());
    try {
        f.service->remove_model("beta");
        FAIL("removed a model that was reading");
    } catch (const Error & e) {
        CHECK(e.code() == ErrorCode::Busy);
    }
    CHECK(std::filesystem::exists(f.root / "beta.bin"));
    job->cancel();
    f.state->open_gate();
}
