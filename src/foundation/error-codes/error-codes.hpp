// M23 · 内部错误值。阶段与分类分别保留，不携带原始异常和重试指令。
// 验证　tests/foundation/error-codes/error-codes.unit-tests.cpp
#pragma once

#include <string_view>

namespace nuclearboat::foundation {

enum class ErrorCode {
    InvalidInput,
    Unsupported,
    Unavailable,
    StaleCatalog,
    StaleRuntime,
    Unconfirmed,
    Conflict,
    Cancelled,
    Busy,
    Internal,
    CoreNotReady,
    LeaseConflict,
    LeaseStillOwned,
    LeaseUnknown,
    RequestConflict,
    RequestExpired,
    RequestClosing,
    InstanceChanged
};

enum class FailureStage {
    Startup,
    Dispatch,
    Readback,
    Commit,
    Recovery,
    Shutdown,
    Accept,
    Validate,
    Write,
    Persist,
    Compensate,
    Complete
};

struct Failure {
    ErrorCode code;
    FailureStage stage;
    bool operator==(const Failure&) const = default;
};

// 返回静态短名。未知代码归入内部故障，未知阶段返回空视图供诊断入口拒绝。
[[nodiscard]] std::string_view stableCode(ErrorCode code) noexcept;
[[nodiscard]] std::string_view stableStage(FailureStage stage) noexcept;

} // namespace nuclearboat::foundation
