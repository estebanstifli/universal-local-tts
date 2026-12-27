// The HTTP client that downloads models, as it is built for this system (WinHTTP, or the
// system's libcurl), against a real HTTP server on this machine. Nothing leaves the computer.

#include <doctest/doctest.h>

#include <httplib.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>

#include "utts/core/error.h"
#include "utts/core/models/catalog.h"
#include "utts/core/models/downloader.h"
#include "utts/core/models/sha256.h"
#include "utts/core/platform/http.h"
#include "utts/core/platform/platform.h"

using namespace utts;

namespace {

std::string noise(size_t size) {
    std::string bytes(size, '\0');
    uint32_t value = 12345;
    for (char & byte : bytes) {
        value = value * 1664525u + 1013904223u;
        byte = static_cast<char>(value >> 24);
    }
    return bytes;
}

// A server with one file, a redirect to it, and a memory of what it was asked.
struct Origin {
    httplib::Server server;
    std::thread thread;
    int port = 0;
    std::string body = noise(700'000);  // several reads long
    std::mutex mutex;
    std::vector<std::string> ranges;  // the Range header of each request for the file, "" without
    std::atomic<bool> released{false};

    Origin() {
        // A thousand bytes, and then nothing more comes.
        server.Get("/stalled", [this](const httplib::Request &, httplib::Response & response) {
            response.set_content_provider(body.size(), "application/octet-stream",
                                          [this](size_t offset, size_t, httplib::DataSink & sink) {
                                              if (offset < 1000) return sink.write(body.data() + offset, 1000 - offset);
                                              while (!released.load() && sink.is_writable()) {
                                                  std::this_thread::sleep_for(std::chrono::milliseconds(10));
                                              }
                                              return false;
                                          });
        });
        server.Get("/org/tiny/resolve/r1/tiny.bin", [this](const httplib::Request & request, httplib::Response & response) {
            {
                std::lock_guard lock(mutex);
                ranges.push_back(request.get_header_value("Range"));
            }
            response.set_content(body, "application/octet-stream");
        });
        server.Get("/moved", [](const httplib::Request &, httplib::Response & response) {
            response.set_redirect("/org/tiny/resolve/r1/tiny.bin");
        });
        port = server.bind_to_any_port("127.0.0.1");
        thread = std::thread([this] { server.listen_after_bind(); });
        server.wait_until_ready();
    }
    ~Origin() {
        released = true;
        server.stop();
        thread.join();
    }
    std::string base() const { return "http://127.0.0.1:" + std::to_string(port); }
    std::string file() const { return base() + "/org/tiny/resolve/r1/tiny.bin"; }
    std::vector<std::string> seen() {
        std::lock_guard lock(mutex);
        return ranges;
    }
};

struct Received {
    std::vector<platform::HttpResponse> responses;
    std::string body;
    size_t stop_after = SIZE_MAX;  // bytes after which the receiver wants no more
    bool accept = true;            // what on_response answers

    platform::HttpSink sink() {
        platform::HttpSink sink;
        sink.on_response = [this](const platform::HttpResponse & response) {
            responses.push_back(response);
            return accept;
        };
        sink.on_data = [this](const uint8_t * data, size_t size) {
            body.append(reinterpret_cast<const char *>(data), size);
            return body.size() < stop_after;
        };
        return sink;
    }
};

// The client of this system, or nothing where the system has no libcurl to load: downloads do
// not work there, and the service says so when asked for one.
std::unique_ptr<platform::HttpFetcher> client(Origin & origin) {
    auto fetcher = platform::make_http_fetcher();
    try {
        Received probe;
        probe.accept = false;
        fetcher->get(origin.file(), 0, probe.sink());
    } catch (const Error & e) {
        if (e.code() == ErrorCode::Unsupported) {
            MESSAGE("skipped: " << e.what());
            return nullptr;
        }
        throw;
    }
    std::lock_guard lock(origin.mutex);
    origin.ranges.clear();
    return fetcher;
}

std::string contents(const std::filesystem::path & path) {
    std::ifstream file(path, std::ios::binary);
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

}  // namespace

TEST_CASE("http: the system's client fetches a whole file, and the rest of one") {
    Origin origin;
    const auto fetcher = client(origin);
    if (!fetcher) return;

    Received whole;
    fetcher->get(origin.file(), 0, whole.sink());
    REQUIRE(whole.responses.size() == 1);
    CHECK(whole.responses[0].status == 200);
    CHECK(whole.responses[0].content_length == origin.body.size());
    CHECK(whole.body == origin.body);

    Received rest;
    fetcher->get(origin.file(), 500'000, rest.sink());
    REQUIRE(rest.responses.size() == 1);
    CHECK(rest.responses[0].status == 206);
    CHECK(rest.responses[0].content_length == origin.body.size() - 500'000);
    CHECK(rest.body == origin.body.substr(500'000));
    CHECK(origin.seen() == std::vector<std::string>{"", "bytes=500000-"});
    MESSAGE("fetched " << whole.body.size() << " + " << rest.body.size() << " bytes through this system's HTTP client");
}

TEST_CASE("http: a redirect is followed, and what was asked for is still asked after it") {
    Origin origin;
    const auto fetcher = client(origin);
    if (!fetcher) return;
    Received rest;
    fetcher->get(origin.base() + "/moved", 690'000, rest.sink());
    REQUIRE(rest.responses.size() == 1);  // only the final answer is reported
    CHECK(rest.responses[0].status == 206);
    CHECK(rest.body == origin.body.substr(690'000));
    CHECK(origin.seen() == std::vector<std::string>{"bytes=690000-"});
}

TEST_CASE("http: an answer that is not the file is reported with its status, and can be refused") {
    Origin origin;
    const auto fetcher = client(origin);
    if (!fetcher) return;
    Received missing;
    missing.accept = false;
    fetcher->get(origin.base() + "/org/tiny/resolve/r1/other.bin", 0, missing.sink());
    REQUIRE(missing.responses.size() == 1);
    CHECK(missing.responses[0].status == 404);
    CHECK(missing.body.empty());
}

TEST_CASE("http: the receiver can stop a transfer, and nobody listening is an error") {
    Origin origin;
    const auto fetcher = client(origin);
    if (!fetcher) return;
    Received some;
    some.stop_after = 1;
    fetcher->get(origin.file(), 0, some.sink());
    CHECK_FALSE(some.body.empty());
    CHECK(some.body.size() < origin.body.size());
    CHECK(origin.body.compare(0, some.body.size(), some.body) == 0);

    // A port that was just given back: nothing answers there.
    int closed = 0;
    {
        httplib::Server other;
        closed = other.bind_to_any_port("127.0.0.1");
    }
    Received nothing;
    try {
        fetcher->get("http://127.0.0.1:" + std::to_string(closed) + "/x", 0, nothing.sink());
        FAIL("a request to a closed port did not fail");
    } catch (const Error & e) {
        CHECK(e.code() == ErrorCode::IoError);
        CHECK(std::string(e.what()).size() > 10);
    }
    CHECK(nothing.responses.empty());
    CHECK_THROWS_AS(fetcher->get("ftp://127.0.0.1/x", 0, nothing.sink()), Error);
    CHECK_THROWS_AS(fetcher->get("file:///etc/hostname", 0, nothing.sink()), Error);
    CHECK(nothing.body.empty());
}

TEST_CASE("http: a transfer that went quiet ends when it is no longer wanted") {
    Origin origin;
    const auto fetcher = client(origin);
    if (!fetcher) return;
    std::atomic<size_t> received{0};
    std::atomic<bool> wanted{true};
    platform::HttpSink sink;
    sink.on_response = [](const platform::HttpResponse &) { return true; };
    sink.on_data = [&](const uint8_t *, size_t size) {
        received += size;
        return true;
    };
    sink.alive = [&] { return wanted.load(); };
    // What cancelling a download does, from the thread that was asked to.
    std::thread canceller([&] {
        while (received.load() < 1000) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        wanted = false;
    });
    const auto started = std::chrono::steady_clock::now();
    std::string thrown;
    try {
        fetcher->get(origin.base() + "/stalled", 0, sink);
    } catch (const std::exception & e) {
        thrown = e.what();
    }
    canceller.join();
    CHECK(thrown == "");  // it ends quietly: that was the receiver's wish
    // Not the half minute after which a quiet connection is given up by itself.
    CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(10));
    CHECK(received.load() == 1000);
}

TEST_CASE("downloads: a model is installed over real HTTP, continuing what an earlier attempt left") {
    Origin origin;
    auto fetcher = client(origin);
    if (!fetcher) return;

    const std::filesystem::path root = std::filesystem::temp_directory_path() / ("utts-http-" + platform::random_hex(6));
    std::filesystem::create_directories(root);
    Sha256 digest;
    digest.update(origin.body.data(), origin.body.size());
    const auto catalog = Catalog::from_text(
        R"({"default_model": "tiny", "models": [
          {"id": "tiny", "family": "fake", "entry": "tiny.bin", "default_voice": "v",
           "voices": [{"id": "v", "language": "en-US", "engine_language": "en"}],
           "download": {"repo": "org/tiny", "revision": "r1", "files": [
             {"repo_path": "tiny.bin", "path": "tiny.bin", "size": )" +
        std::to_string(origin.body.size()) + R"(, "sha256": ")" + digest.hex() + R"("}]}}]})");
    catalog->set_model_roots({root});
    // The first 100 000 bytes are there already, as an interrupted download leaves them.
    std::ofstream(root / "tiny.bin.part", std::ios::binary).write(origin.body.data(), 100'000);
    {
        ModelDownloader::Options options;
        options.base_url = origin.base();
        options.reserve_bytes = 0;
        ModelDownloader downloader(catalog, std::move(fetcher), options);
        downloader.start("tiny");
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        DownloadStatus status;
        do {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            status = downloader.list().at(0);
        } while (status.active() && std::chrono::steady_clock::now() < deadline);
        CAPTURE(status.error);
        CHECK(status.state == DownloadStatus::State::Done);
        CHECK(status.bytes_done == origin.body.size());
    }
    CHECK(catalog->find_model("tiny")->installed);
    CHECK(contents(root / "tiny.bin") == origin.body);
    CHECK_FALSE(std::filesystem::exists(root / "tiny.bin.part"));
    CHECK(origin.seen() == std::vector<std::string>{"bytes=100000-"});
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}
