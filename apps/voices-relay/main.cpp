// utts-voices-relay: carries the conversations of the macOS voice extension to the service.
//
//   utts-voices-relay <Mach service name> [<Mach service name for a service that already runs>]
//
// The extension that gives the voices to macOS runs in a sandbox: it reaches no socket of the
// user and no port of the machine, and it cannot start a program. What it can do is talk to a
// Mach service whose name begins with the identifier of its application group. This program is
// that service: launchd starts it, as the owner of the name, when the extension first asks,
// and for each connection it opens one to utts-service (starting the service, which is next to
// this program, when it is not running) and passes the frames along in both directions,
// unread. It keeps nothing and decides nothing; when nobody has been connected for a minute
// it ends, and launchd starts it again the next time.
//
// Through the second name, when one is given, the service is not started: a connection made
// there while the service does not run is closed at once. The extension uses it to look at the
// service's voices when the system asks for them, which must not start anything.
#include <mach-o/dyld.h>
#include <os/log.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>

#include "utts/core/error.h"
#include "utts/ipc/client.h"
#include "utts/ipc/protocol.h"
#include "utts/ipc/transport.h"
#include "utts/ipc/transport_mach.h"

namespace {

using namespace utts;
using Clock = std::chrono::steady_clock;

constexpr auto kIdleBeforeExit = std::chrono::seconds(60);

std::atomic<int> g_connections{0};
std::atomic<Clock::rep> g_last_change{0};

void note(const std::string & line) {
    static const os_log_t log = os_log_create("utts.voices-relay", "relay");
    os_log(log, "%{public}s", line.c_str());
}

void touch() { g_last_change.store(Clock::now().time_since_epoch().count()); }

// The service of this copy of the program: the file next to this one.
std::filesystem::path service_path() {
    char buffer[PATH_MAX];
    uint32_t size = sizeof(buffer);
    if (_NSGetExecutablePath(buffer, &size) != 0) return {};
    std::error_code ec;
    const std::filesystem::path self = std::filesystem::canonical(buffer, ec);
    return ec ? std::filesystem::path() : self.parent_path() / ipc::service_executable_name();
}

std::unique_ptr<ipc::Stream> connect_to_service(bool start_it) {
    const std::string endpoint = ipc::default_endpoint();
    try {
        return ipc::connect(endpoint, 300);
    } catch (const Error & e) {
        if (e.code() != ErrorCode::NotConnected || !start_it) throw;
    }
    const std::filesystem::path service = service_path();
    note("starting " + service.string());
    ipc::start_service(service);
    return ipc::connect(endpoint, 20000);
}

// Passes frames along until one side ends.
void pump(ipc::Stream & from, ipc::Stream & to) {
    try {
        ipc::Frame frame;
        while (ipc::read_frame(from, frame)) {
            ipc::write_frame(to, frame.type, frame.request_id, frame.payload.data(), frame.payload.size());
        }
    } catch (const Error &) {
        // A side that is gone, or one that sent what is not a frame: either way this ends.
    }
}

void serve(std::unique_ptr<ipc::Stream> client, bool start_service) {
    std::unique_ptr<ipc::Stream> service;
    try {
        service = connect_to_service(start_service);
    } catch (const Error & e) {
        // Not running, for somebody who only asked whether it was, is no news.
        if (start_service) note(std::string("the service cannot be reached: ") + e.what());
        client->close();
        return;
    }
    // When the client goes, the service is told at once, which is how it learns to stop
    // synthesizing for it; when the service goes, so is the client.
    std::thread up([&] {
        pump(*client, *service);
        service->close();
        client->close();
    });
    pump(*service, *client);
    client->close();
    service->close();
    up.join();
}

// Serves one of the names until the listener ends, which it does at once when the name was
// not given to this process.
void listen_on(const std::string & name, bool start_service) {
    std::unique_ptr<ipc::Listener> listener;
    try {
        listener = ipc::listen_mach(name);
    } catch (const Error & e) {
        note("cannot listen on " + name + ": " + e.what());
        return;
    }
    while (std::unique_ptr<ipc::Stream> client = listener->accept()) {
        g_connections.fetch_add(1);
        touch();
        std::thread([stream = std::move(client), start_service]() mutable {
            serve(std::move(stream), start_service);
            touch();
            g_connections.fetch_sub(1);
        }).detach();
    }
}

}  // namespace

int main(int argc, char ** argv) {
    if (argc < 2 || argc > 3 || argv[1][0] == '-') {
        std::fprintf(stderr, "usage: utts-voices-relay <Mach service name> [<name for a service that already runs>]\n"
                             "Started by launchd, for the macOS voice extension. See the comment in its source.\n");
        return 2;
    }
    touch();
    std::thread([] {
        for (;;) {
            std::this_thread::sleep_for(std::chrono::seconds(5));
            const auto idle = Clock::now().time_since_epoch() - Clock::duration(g_last_change.load());
            if (g_connections.load() == 0 && idle > kIdleBeforeExit) {
                note("nobody for a minute: ending");
                std::_Exit(0);
            }
        }
    }).detach();
    if (argc == 3) {
        const std::string second = argv[2];
        std::thread([second] { listen_on(second, false); }).detach();
    }
    const std::string name = argv[1];
    listen_on(name, true);
    // The name was not given to this process: it was not started by launchd as its owner.
    note("the Mach service " + name + " is not this process's to serve");
    std::fprintf(stderr, "utts-voices-relay: the Mach service %s is not this process's to serve; launchd starts this program.\n", name.c_str());
    return 1;
}
