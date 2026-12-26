#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace utts::ipc {

// A connected, bidirectional byte stream between one client and the service.
//
// Threading: one thread may read while another writes. Writes must be serialized by the caller.
// close() may be called from any thread and unblocks both directions.
class Stream {
public:
    virtual ~Stream() = default;

    // Reads exactly `size` bytes. Returns false when the peer closed the connection before the
    // first byte. Throws Error(IoError) if the connection drops part-way, Error(Timeout) when
    // `timeout_ms` (>= 0) elapses. After a timeout the stream is out of sync and must be closed.
    virtual bool read_exact(void * data, size_t size, int timeout_ms = -1) = 0;

    // Writes all bytes, blocking while the peer is not reading. Throws Error(IoError).
    virtual void write_all(const void * data, size_t size) = 0;

    // Fails pending and future I/O on this side and ends the stream for the peer, which can still
    // read what was written before the call. Idempotent.
    virtual void close() = 0;

    // Process id of the peer, or 0 when the platform cannot tell.
    virtual uint32_t peer_pid() const = 0;
};

class Listener {
public:
    virtual ~Listener() = default;
    // Blocks until a client connects. Returns nullptr once close() was called.
    virtual std::unique_ptr<Stream> accept() = 0;
    virtual void close() = 0;
};

// The endpoint of the current user's service:
//   Windows  \\.\pipe\utts-<user SID>          (named pipe, ACL: this user only, no remote clients)
//   Linux    $XDG_RUNTIME_DIR/universal-tts/service.sock   (directory 0700, socket 0600)
//   macOS    $TMPDIR/universal-tts-<uid>/service.sock
// The UTTS_ENDPOINT environment variable overrides it, which tests use to run isolated instances.
std::string default_endpoint();

// Starts listening. Throws Error(Busy) when another process already serves the endpoint.
std::unique_ptr<Listener> listen(const std::string & endpoint);

// Connects, retrying until `timeout_ms` elapses so a service that is still starting can be
// reached. Verifies that the endpoint belongs to the current user. Throws Error(NotConnected)
// or Error(Unauthorized).
std::unique_ptr<Stream> connect(const std::string & endpoint, int timeout_ms);

}  // namespace utts::ipc
