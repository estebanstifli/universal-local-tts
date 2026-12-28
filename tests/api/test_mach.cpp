// The byte streams over XPC that the macOS voice extension talks through. A Mach service needs
// launchd to have a name, so these use a listener without one, which is the same code from
// the first message on.
#include <doctest/doctest.h>

#include <unistd.h>

#include <chrono>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "utts/core/error.h"
#include "utts/ipc/protocol.h"
#include "utts/ipc/transport_mach.h"

using namespace utts;

namespace {

ErrorCode code_of_read(ipc::Stream & stream, size_t size, int timeout_ms) {
    std::vector<uint8_t> buffer(size);
    try {
        return stream.read_exact(buffer.data(), size, timeout_ms) ? ErrorCode::Ok : ErrorCode::NotConnected;
    } catch (const Error & e) {
        return e.code();
    }
}

}  // namespace

TEST_CASE("mach: bytes go both ways, in order, whatever the sizes written and read") {
    ipc::MachLoopback loopback = ipc::mach_loopback();
    const std::unique_ptr<ipc::Stream> client = loopback.connect(5000);
    const std::unique_ptr<ipc::Stream> served = loopback.listener->accept();
    REQUIRE(client);
    REQUIRE(served);
    CHECK(served->peer_pid() == static_cast<uint32_t>(getpid()));

    client->write_all("hello, ", 7);
    client->write_all("service", 7);
    char text[15] = {};
    REQUIRE(served->read_exact(text, 5, 5000));
    REQUIRE(served->read_exact(text + 5, 9, 5000));
    CHECK(std::string(text) == "hello, service");

    // More than one message carries, written from one thread while another reads.
    std::vector<uint8_t> sent(3 * 1024 * 1024 + 17);
    for (size_t i = 0; i < sent.size(); ++i) sent[i] = static_cast<uint8_t>((i * 31 + (i >> 8)) & 0xFF);
    std::thread writer([&] { served->write_all(sent.data(), sent.size()); });
    std::vector<uint8_t> received(sent.size());
    size_t done = 0;
    for (const size_t piece : {size_t{1}, size_t{4095}, size_t{700000}}) {
        REQUIRE(client->read_exact(received.data() + done, piece, 10000));
        done += piece;
    }
    REQUIRE(client->read_exact(received.data() + done, received.size() - done, 10000));
    writer.join();
    CHECK(received == sent);
}

TEST_CASE("mach: the frames of the protocol travel as over a socket") {
    ipc::MachLoopback loopback = ipc::mach_loopback();
    const std::unique_ptr<ipc::Stream> client = loopback.connect(5000);
    const std::unique_ptr<ipc::Stream> served = loopback.listener->accept();
    REQUIRE(served);
    ipc::write_frame(*client, ipc::FrameType::Request, 7, R"({"method":"status"})");
    const std::vector<int16_t> samples(4096, 1234);
    ipc::write_frame(*served, ipc::FrameType::Audio, 7, samples.data(), samples.size() * sizeof(int16_t));
    ipc::Frame frame;
    REQUIRE(ipc::read_frame(*served, frame, 5000));
    CHECK(frame.type == ipc::FrameType::Request);
    CHECK(frame.request_id == 7);
    CHECK(frame.text() == R"({"method":"status"})");
    REQUIRE(ipc::read_frame(*client, frame, 5000));
    CHECK(frame.type == ipc::FrameType::Audio);
    CHECK(frame.payload.size() == samples.size() * sizeof(int16_t));
    CHECK(std::memcmp(frame.payload.data(), samples.data(), frame.payload.size()) == 0);
}

TEST_CASE("mach: a side that closes is read to its end, and then the other knows") {
    ipc::MachLoopback loopback = ipc::mach_loopback();
    std::unique_ptr<ipc::Stream> client = loopback.connect(5000);
    const std::unique_ptr<ipc::Stream> served = loopback.listener->accept();
    REQUIRE(served);
    client->write_all("last words", 10);
    client->close();
    client->close();  // twice is once
    char text[11] = {};
    // What was written before the close arrives, and after it the end, between messages.
    REQUIRE(served->read_exact(text, 10, 5000));
    CHECK(std::string(text) == "last words");
    CHECK(code_of_read(*served, 1, 5000) == ErrorCode::NotConnected);
    // The side that closed neither reads nor writes any more.
    CHECK(code_of_read(*client, 1, 1000) == ErrorCode::IoError);
    CHECK_THROWS_AS(client->write_all("x", 1), Error);
    // Writing to a peer that is gone fails, once the news of it has arrived.
    bool failed = false;
    for (int i = 0; i < 200 && !failed; ++i) {
        try {
            served->write_all("x", 1);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        } catch (const Error &) {
            failed = true;
        }
    }
    CHECK(failed);
}

TEST_CASE("mach: an end in the middle of what was asked for is an error, and a wait has its limit") {
    ipc::MachLoopback loopback = ipc::mach_loopback();
    std::unique_ptr<ipc::Stream> client = loopback.connect(5000);
    const std::unique_ptr<ipc::Stream> served = loopback.listener->accept();
    REQUIRE(served);
    const auto before = std::chrono::steady_clock::now();
    CHECK(code_of_read(*served, 4, 200) == ErrorCode::Timeout);
    CHECK(std::chrono::steady_clock::now() - before >= std::chrono::milliseconds(190));
    client->write_all("ab", 2);
    client.reset();  // destroying a stream closes it
    CHECK(code_of_read(*served, 4, 5000) == ErrorCode::IoError);
}

TEST_CASE("mach: a close from another thread ends a read that waits") {
    ipc::MachLoopback loopback = ipc::mach_loopback();
    const std::unique_ptr<ipc::Stream> client = loopback.connect(5000);
    const std::unique_ptr<ipc::Stream> served = loopback.listener->accept();
    REQUIRE(served);
    std::thread closer([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        served->close();
    });
    CHECK(code_of_read(*served, 1, -1) == ErrorCode::IoError);
    closer.join();
    CHECK(code_of_read(*client, 1, 5000) == ErrorCode::NotConnected);
}

TEST_CASE("mach: a name nobody serves is reported, and a listener that is closed accepts no more") {
    const auto before = std::chrono::steady_clock::now();
    try {
        ipc::connect_mach("utts.test.nobody-serves-this-name", 3000);
        FAIL("connected to a Mach service that does not exist");
    } catch (const Error & e) {
        CHECK(e.code() == ErrorCode::NotConnected);
        MESSAGE("a name nobody serves: ", e.what());
    }
    CHECK(std::chrono::steady_clock::now() - before < std::chrono::milliseconds(3500));
    CHECK_FALSE(ipc::mach_service_is_served("utts.test.nobody-serves-this-name", 3000));
    // The same through the name of an endpoint, which is how the clients say it.
    CHECK_THROWS_AS(ipc::connect("mach:utts.test.nobody-serves-this-name", 1000), Error);

    // A name is given by launchd to the job that declares it: this process is not one.
    const std::unique_ptr<ipc::Listener> named = ipc::listen_mach("utts.test.not-a-launchd-job");
    CHECK(named->accept() == nullptr);

    ipc::MachLoopback loopback = ipc::mach_loopback();
    std::thread closer([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        loopback.listener->close();
    });
    CHECK(loopback.listener->accept() == nullptr);
    closer.join();
    CHECK(loopback.listener->accept() == nullptr);
}
