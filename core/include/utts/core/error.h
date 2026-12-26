#pragma once

#include <stdexcept>
#include <string>

namespace utts {

// Stable numeric values: they cross the IPC protocol and the C SDK.
enum class ErrorCode : int {
    Ok = 0,
    InvalidArgument = 1,
    NotFound = 2,
    ModelNotInstalled = 3,
    ModelLoadFailed = 4,
    EngineError = 5,
    Cancelled = 6,
    Busy = 7,
    OutOfMemory = 8,
    Unsupported = 9,
    Unauthorized = 10,
    IoError = 11,
    Timeout = 12,
    NotConnected = 13,
    Protocol = 14,
    Internal = 15,
};

const char * to_string(ErrorCode code) noexcept;

class Error : public std::runtime_error {
public:
    Error(ErrorCode code, const std::string & message) : std::runtime_error(message), code_(code) {}
    ErrorCode code() const noexcept { return code_; }

private:
    ErrorCode code_;
};

}  // namespace utts
