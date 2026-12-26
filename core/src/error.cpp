#include "utts/core/error.h"

namespace utts {

const char * to_string(ErrorCode code) noexcept {
    switch (code) {
        case ErrorCode::Ok: return "ok";
        case ErrorCode::InvalidArgument: return "invalid_argument";
        case ErrorCode::NotFound: return "not_found";
        case ErrorCode::ModelNotInstalled: return "model_not_installed";
        case ErrorCode::ModelLoadFailed: return "model_load_failed";
        case ErrorCode::EngineError: return "engine_error";
        case ErrorCode::Cancelled: return "cancelled";
        case ErrorCode::Busy: return "busy";
        case ErrorCode::OutOfMemory: return "out_of_memory";
        case ErrorCode::Unsupported: return "unsupported";
        case ErrorCode::Unauthorized: return "unauthorized";
        case ErrorCode::IoError: return "io_error";
        case ErrorCode::Timeout: return "timeout";
        case ErrorCode::NotConnected: return "not_connected";
        case ErrorCode::Protocol: return "protocol_error";
        case ErrorCode::Internal: return "internal_error";
    }
    return "unknown_error";
}

}  // namespace utts
