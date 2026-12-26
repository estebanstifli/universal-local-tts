#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "utts/ipc/transport.h"

namespace utts::ipc {

// Wire protocol, version 1. All integers are little-endian.
//
//   frame   := header payload
//   header  := u32 payload_length | u8 type | u8 flags | u16 reserved | u32 request_id   (12 bytes)
//
// Control payloads are UTF-8 JSON. Audio payloads are raw signed 16-bit mono PCM.
//
//   client                         service
//   HELLO {protocol, client}  -->
//                             <--  HELLO {protocol, service, version, pid}
//   REQUEST {method, params}  -->
//                             <--  RESPONSE {...}                      any method but "synthesize"
//                             <--  EVENT {event:"start", sample_rate, channels}
//                             <--  EVENT {event:"segment", ...} then AUDIO ..., per segment
//                             <--  END {stats}
//                             <--  ERROR {code, name, message}         instead of RESPONSE or END
//   CANCEL                    -->                                      request_id names the synthesis
//
// request_id is chosen by the client and echoed on every frame of the reply.

constexpr uint32_t kProtocolVersion = 1;
constexpr size_t kHeaderSize = 12;
constexpr uint32_t kMaxControlPayload = 16u * 1024u * 1024u;
constexpr uint32_t kMaxAudioPayload = 1u * 1024u * 1024u;
// Audio is sent in pieces this size so a client notices a cancel or an abort promptly.
constexpr size_t kAudioChunkSamples = 4096;

enum class FrameType : uint8_t {
    Hello = 1,
    Request = 2,
    Response = 3,
    Audio = 4,
    Event = 5,
    End = 6,
    Error = 7,
    Cancel = 8,
};

struct Frame {
    FrameType type = FrameType::Error;
    uint8_t flags = 0;
    uint32_t request_id = 0;
    std::vector<uint8_t> payload;

    std::string_view text() const {
        return {reinterpret_cast<const char *>(payload.data()), payload.size()};
    }
};

// Throws Error(IoError) when the connection is gone.
void write_frame(Stream & stream, FrameType type, uint32_t request_id, const void * data, size_t size);
void write_frame(Stream & stream, FrameType type, uint32_t request_id, std::string_view json_text);

// Returns false when the peer closed the connection between frames. Throws Error(Protocol) for a
// malformed or oversized frame, Error(Timeout) and Error(IoError) as Stream::read_exact does.
bool read_frame(Stream & stream, Frame & out, int timeout_ms = -1);

}  // namespace utts::ipc
