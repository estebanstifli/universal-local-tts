#pragma once

// Fixtures for the transport tests: the real IPC and REST servers in front of a service that runs
// the test-only engine, so the whole request path is exercised without model weights.

#include <atomic>
#include <memory>
#include <string>

#include "../unit/service_fixture.h"
#include "utts/api/api.h"
#include "utts/core/audio/pcm.h"
#include "utts/core/inference/system_voices.h"
#include "utts/ipc/client.h"
#include "utts/ipc/server.h"
#include "utts/rest/server.h"

namespace utts::test {

// An endpoint no other test or service instance uses.
inline std::string unique_endpoint() {
#ifdef _WIN32
    return "utts-test-" + platform::random_hex(8);
#else
    return (std::filesystem::temp_directory_path() / ("utts-test-" + platform::random_hex(8)) / "service.sock").string();
#endif
}

// A voice folder as a user's would be, with one recording in it: "maria", in Spanish, with what
// is said in it written down. It is deleted with the object.
struct VoiceFolder {
    std::filesystem::path path = std::filesystem::temp_directory_path() / ("utts-test-voices-" + platform::random_hex(6));

    VoiceFolder() {
        std::filesystem::create_directories(path);
        AudioFormat format;
        format.sample_rate = 16000;
        std::vector<int16_t> samples(8000);
        for (size_t i = 0; i < samples.size(); ++i) samples[i] = static_cast<int16_t>((i % 80) * 100);
        audio::write_wav_file(path / "maria.wav", format, samples);
        std::ofstream(path / "prompt_text", std::ios::binary) << "maria|Hola a todos.\n";
        std::ofstream(path / "maria.json", std::ios::binary) << R"({"name": "María", "language": "es-ES", "gender": "female"})";
    }
    ~VoiceFolder() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

// What the engine finds on a laptop with two graphics: the one of the processor, which the engine
// counts first, and a card with memory of its own.
inline std::vector<EngineDevice> laptop_devices() {
    EngineDevice integrated;
    integrated.backend = "vulkan";
    integrated.index = 0;
    integrated.name = "Intel(R) UHD Graphics";
    integrated.kind = "igpu";
    EngineDevice card;
    card.backend = "vulkan";
    card.index = 1;
    card.name = "NVIDIA GeForce RTX 3050 Laptop GPU";
    card.memory_bytes = 4096ull << 20;
    return {integrated, card};
}

// A check of that laptop, with the other process played by a function: the processor takes half
// the time its audio lasts, the graphics of the processor five times it, and the card a tenth.
inline ServiceConfig laptop_config() {
    ServiceConfig config;
    config.backend = "vulkan";
    config.threads = 8;
    config.measure_elsewhere = [](const MeasureJob & job) {
        MeasureOutcome outcome;
        outcome.ended = true;
        outcome.found.backend = job.target.backend;
        outcome.found.audio_ms = 10000;
        outcome.found.synth_ms = job.target.on_processor() ? (job.target.threads == 8 ? 5000 : 6000) : job.target.device == 0 ? 50000 : 1000;
        return outcome;
    };
    return config;
}

struct IpcFixture {
    Fixture f;
    api::Api api;
    std::string endpoint = unique_endpoint();
    std::atomic<int> shutdown_requests{0};
    std::unique_ptr<ipc::Server> server;  // declared last: it stops before the service goes away

    explicit IpcFixture(ipc::ServerOptions options = {}, ServiceConfig config = {}, std::vector<EngineDevice> devices = {})
        : f(config, {}, {}, false, std::move(devices)), api(*f.service) {
        options.endpoint = endpoint;
        options.on_shutdown_request = [this] { shutdown_requests.fetch_add(1); };
        server = std::make_unique<ipc::Server>(api, std::move(options));
        server->start();
    }
    ~IpcFixture() {
        f.state->open_gate();
        server.reset();
#ifndef _WIN32
        std::error_code ec;
        std::filesystem::remove_all(std::filesystem::path(endpoint).parent_path(), ec);
#endif
    }

    std::unique_ptr<ipc::Client> connect(const std::string & name = "test") const {
        ipc::ConnectOptions options;
        options.endpoint = endpoint;
        options.client_name = name;
        return ipc::Client::connect(options);
    }
};

struct RestFixture {
    static constexpr const char * kToken = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

    Fixture f;
    api::Api api;
    std::atomic<int> shutdown_requests{0};
    std::unique_ptr<rest::Server> server;

    explicit RestFixture(rest::ServerOptions options = {}, ServiceConfig config = {}, std::vector<EngineDevice> devices = {})
        : f(config, {}, {}, false, std::move(devices)), api(*f.service) {
        options.port = 0;
        if (options.token.empty()) options.token = kToken;
        options.on_shutdown_request = [this] { shutdown_requests.fetch_add(1); };
        server = std::make_unique<rest::Server>(api, std::move(options));
        server->start();
    }
    ~RestFixture() {
        f.state->open_gate();
        server.reset();
    }

    int port() const { return server->port(); }
};

}  // namespace utts::test
