#include "utts/ipc/protocol.h"

#include <cstring>

#include "utts/core/error.h"

namespace utts::ipc {

namespace {

void put_u32(uint8_t * out, uint32_t value) {
    out[0] = static_cast<uint8_t>(value);
    out[1] = static_cast<uint8_t>(value >> 8);
    out[2] = static_cast<uint8_t>(value >> 16);
    out[3] = static_cast<uint8_t>(value >> 24);
}

uint32_t get_u32(const uint8_t * in) {
    return static_cast<uint32_t>(in[0]) | (static_cast<uint32_t>(in[1]) << 8) | (static_cast<uint32_t>(in[2]) << 16) |
           (static_cast<uint32_t>(in[3]) << 24);
}

bool known_type(uint8_t type) { return type >= 1 && type <= 8; }

}  // namespace

void write_frame(Stream & stream, FrameType type, uint32_t request_id, const void * data, size_t size) {
    const uint32_t limit = type == FrameType::Audio ? kMaxAudioPayload : kMaxControlPayload;
    if (size > limit) throw Error(ErrorCode::Protocol, "frame payload too large");
    // Header and payload go out in one write so frames from different writers cannot interleave
    // even if a caller forgets the write lock for a moment, and to save a system call.
    std::vector<uint8_t> buffer(kHeaderSize + size);
    put_u32(buffer.data(), static_cast<uint32_t>(size));
    buffer[4] = static_cast<uint8_t>(type);
    buffer[5] = 0;
    buffer[6] = 0;
    buffer[7] = 0;
    put_u32(buffer.data() + 8, request_id);
    if (size > 0) std::memcpy(buffer.data() + kHeaderSize, data, size);
    stream.write_all(buffer.data(), buffer.size());
}

void write_frame(Stream & stream, FrameType type, uint32_t request_id, std::string_view json_text) {
    write_frame(stream, type, request_id, json_text.data(), json_text.size());
}

bool read_frame(Stream & stream, Frame & out, int timeout_ms) {
    uint8_t header[kHeaderSize];
    if (!stream.read_exact(header, sizeof(header), timeout_ms)) return false;
    const uint32_t length = get_u32(header);
    if (!known_type(header[4])) throw Error(ErrorCode::Protocol, "unknown frame type " + std::to_string(header[4]));
    out.type = static_cast<FrameType>(header[4]);
    out.flags = header[5];
    out.request_id = get_u32(header + 8);
    const uint32_t limit = out.type == FrameType::Audio ? kMaxAudioPayload : kMaxControlPayload;
    if (length > limit) throw Error(ErrorCode::Protocol, "frame of " + std::to_string(length) + " bytes exceeds the limit");
    if (out.type == FrameType::Audio && (length % 2) != 0) throw Error(ErrorCode::Protocol, "odd audio frame length");
    out.payload.resize(length);
    if (length > 0 && !stream.read_exact(out.payload.data(), length, timeout_ms)) {
        throw Error(ErrorCode::IoError, "connection closed in the middle of a frame");
    }
    return true;
}

}  // namespace utts::ipc
