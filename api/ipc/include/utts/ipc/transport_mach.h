#pragma once

// macOS only: the same byte streams as the socket transport, carried by XPC messages to a Mach
// service of the user's session.
//
// This exists for one client: the extension that gives the voices to macOS runs in a sandbox,
// which lets it reach no socket of the user and no port of the machine, but does let it look up
// a Mach service whose name begins with the identifier of its application group. A small relay
// program, which launchd starts on demand as the owner of that name, carries what arrives to
// the service's socket and back (apps/voices-relay).
//
// An endpoint of this kind is written "mach:<service name>"; connect() in transport.h takes it.
#include <functional>
#include <memory>
#include <string>

#include "utts/ipc/transport.h"

namespace utts::ipc {

constexpr const char * kMachEndpointPrefix = "mach:";

// Listens as the Mach service `name`. Only the launchd job that declares the name in its
// MachServices is given it; accept() of anything else returns nullptr at once. Connections of
// other users are refused.
std::unique_ptr<Listener> listen_mach(const std::string & name);

// Connects to the Mach service `name` and waits up to `timeout_ms` for the other side to answer,
// which includes the time launchd takes to start it. Throws Error(NotConnected).
std::unique_ptr<Stream> connect_mach(const std::string & name, int timeout_ms);

// Whether anybody serves the Mach service `name` in this session: false when launchd knows no
// job that declares it, true when one answers and also when that cannot be told within
// `timeout_ms`. Asking starts the job, as connecting does.
bool mach_service_is_served(const std::string & name, int timeout_ms);

// A listener that has no name, and a way to connect to it from this process: what the tests of
// this transport use, since a name needs launchd.
struct MachLoopback {
    std::unique_ptr<Listener> listener;
    std::function<std::unique_ptr<Stream>(int timeout_ms)> connect;
};
MachLoopback mach_loopback();

}  // namespace utts::ipc
