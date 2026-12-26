// M23 · 稳定错误码与阶段名称独立于枚举序号和系统语言。验证见 U23。
#include "error-codes.hpp"

namespace nuclearboat::foundation {

std::string_view stableCode(ErrorCode code) noexcept {
    switch (code) {
    case ErrorCode::InvalidInput:
        return "INPUT.INVALID";
    case ErrorCode::Unsupported:
        return "FEATURE.UNSUPPORTED";
    case ErrorCode::Unavailable:
        return "SERVICE.UNAVAILABLE";
    case ErrorCode::StaleCatalog:
        return "CATALOG.STALE";
    case ErrorCode::StaleRuntime:
        return "RUNTIME.STALE";
    case ErrorCode::Unconfirmed:
        return "RUNTIME.UNCONFIRMED";
    case ErrorCode::Conflict:
        return "STATE.CONFLICT";
    case ErrorCode::Cancelled:
        return "REQUEST.CANCELLED";
    case ErrorCode::Busy:
        return "REQUEST.BUSY";
    case ErrorCode::CoreNotReady:
        return "CORE.NOT_READY";
    case ErrorCode::LeaseConflict:
        return "LEASE.CONFLICT";
    case ErrorCode::LeaseStillOwned:
        return "LEASE.STILL_OWNED";
    case ErrorCode::LeaseUnknown:
        return "LEASE.UNKNOWN";
    case ErrorCode::RequestConflict:
        return "REQUEST.CONFLICT";
    case ErrorCode::RequestExpired:
        return "REQUEST.EXPIRED";
    case ErrorCode::RequestClosing:
        return "REQUEST.CLOSING";
    case ErrorCode::InstanceChanged:
        return "REQUEST.INSTANCE_CHANGED";
    case ErrorCode::Internal:
        break;
    }
    return "INTERNAL.UNEXPECTED";
}

std::string_view stableStage(FailureStage stage) noexcept {
    switch (stage) {
    case FailureStage::Startup:
        return "startup";
    case FailureStage::Dispatch:
        return "dispatch";
    case FailureStage::Readback:
        return "readback";
    case FailureStage::Commit:
        return "commit";
    case FailureStage::Recovery:
        return "recovery";
    case FailureStage::Shutdown:
        return "shutdown";
    case FailureStage::Accept:
        return "accept";
    case FailureStage::Validate:
        return "validate";
    case FailureStage::Write:
        return "write";
    case FailureStage::Persist:
        return "persist";
    case FailureStage::Compensate:
        return "compensate";
    case FailureStage::Complete:
        return "complete";
    }
    return {};
}

} // namespace nuclearboat::foundation
