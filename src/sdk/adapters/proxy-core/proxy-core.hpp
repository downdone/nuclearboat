// M20 · sdk/adapters/proxy-core · 校验本代回环控制端归属，缺少证据时拒绝发送请求。
// 验证　tests/sdk/adapters/proxy-core/proxy-core.unit-tests.cpp
#pragma once

#include "error-codes.hpp"
#include "ports/proxy-core-port.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace nuclearboat::sdk::adapters {

struct ControlEndpoint {
    std::string host;
    std::uint16_t port = 0;
    std::optional<std::uint64_t> runtimeGeneration;
    std::optional<std::uint64_t> listenerGeneration;
    bool managedOwnerVerified = false;
};

// 仅限已按进程句柄核验归属的地址。只做准入校验，不接触内核和凭据。
[[nodiscard]] std::optional<foundation::ErrorCode>
validateControlEndpoint(const ControlEndpoint& endpoint) noexcept;

struct CoreObservation {
    bool processAbsent = false;
    bool writesSettled = false;
    bool inspectionComplete = false;
};

// 按次消费决策队列提供的最新观察值，不能据此启动或回收进程。
class ProxyCoreInspection final : public application::ProxyCorePort {
public:
    explicit ProxyCoreInspection(CoreObservation& observation) noexcept;
    [[nodiscard]] application::CoreState inspectCore() const noexcept override;

private:
    const CoreObservation& observation_;
};

} // namespace nuclearboat::sdk::adapters
