// Universal Local TTS over REST from C++, with cpp-httplib (https://github.com/yhirose/cpp-httplib)
// and nlohmann/json, both header-only.
//
//   rest_client [text] [voice] [out.pcm] [port]
//
// A C++ application on the same machine is usually better served by the native SDK
// (sdk/c/include/utts.h, sdk/cpp/include/utts.hpp): it needs no HTTP library, starts the service
// on demand and reports segment boundaries. This example is for when REST is what you have.
#include <httplib.h>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdio>
#include <fstream>
#include <string>

int main(int argc, char ** argv) {
    const std::string text = argc > 1 ? argv[1] : "Hello from C++ over REST.";
    const std::string voice = argc > 2 ? argv[2] : "";
    const std::string out_path = argc > 3 ? argv[3] : "speech.pcm";
    const int port = argc > 4 ? std::atoi(argv[4]) : 7701;

    httplib::Client client("127.0.0.1", port);
    client.set_read_timeout(std::chrono::seconds(120));

    nlohmann::json body = {{"input", text}, {"response_format", "pcm"}};
    if (!voice.empty()) body["voice"] = voice;

    std::ofstream out(out_path, std::ios::binary);
    if (!out) {
        std::fprintf(stderr, "cannot write %s\n", out_path.c_str());
        return 1;
    }

    // With response_format "pcm" the samples arrive while the rest is still being synthesized.
    const auto started = std::chrono::steady_clock::now();
    double first_audio_ms = -1;
    size_t bytes = 0;
    int sample_rate = 0;
    std::string error_body;

    httplib::Request request;
    request.method = "POST";
    request.path = "/v1/audio/speech";
    request.set_header("Content-Type", "application/json");
    request.body = body.dump();
    int status = 0;
    request.response_handler = [&](const httplib::Response & response) {
        status = response.status;
        if (response.has_header("X-UTTS-Sample-Rate")) sample_rate = std::stoi(response.get_header_value("X-UTTS-Sample-Rate"));
        std::printf("voice %s, model %s\n", response.get_header_value("X-UTTS-Voice").c_str(),
                    response.get_header_value("X-UTTS-Model").c_str());
        return true;
    };
    request.content_receiver = [&](const char * data, size_t size, uint64_t, uint64_t) {
        if (status != 200) {
            error_body.append(data, size);
            return true;
        }
        if (first_audio_ms < 0) {
            first_audio_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        }
        out.write(data, static_cast<std::streamsize>(size));  // a player would queue these samples
        bytes += size;
        return true;  // returning false closes the connection, which cancels the synthesis
    };

    httplib::Response response;
    httplib::Error error = httplib::Error::Success;
    if (!client.send(request, response, error)) {
        std::fprintf(stderr, "cannot reach the service on port %d: %s\n", port, httplib::to_string(error).c_str());
        return 1;
    }
    if (status != 200) {
        // Errors use OpenAI's envelope.
        const nlohmann::json parsed = nlohmann::json::parse(error_body, nullptr, false);
        const std::string message = parsed.is_object() && parsed.contains("error") ? parsed["error"].value("message", "") : error_body;
        std::fprintf(stderr, "the service refused the request (%d): %s\n", status, message.c_str());
        return 1;
    }
    const double seconds = sample_rate > 0 ? static_cast<double>(bytes) / 2.0 / sample_rate : 0.0;
    std::printf("%s: %.2f s of 16-bit mono PCM at %d Hz, first audio after %.0f ms\n", out_path.c_str(), seconds, sample_rate,
                first_audio_ms);
    return 0;
}
