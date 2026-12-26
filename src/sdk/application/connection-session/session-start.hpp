// M15、M26 · 开启输入归请求持有，回执携带已核实的服务代次。验证 U15、I6-5。
#pragma once

#include "ports/control-mode.hpp"

#include <cstdint>
#include <stop_token>

namespace nuclearboat::sdk::application {
enum class SessionExecution { immediate, worker };
enum class SessionExit { core, guard };

struct SessionStartRequest {
    std::uint64_t requestId;
    std::uint64_t ingressSequence;
    std::uint64_t nodeId;
    std::uint64_t catalogRevision;
    std::uint64_t runtimeRevision;
    std::stop_token stop{};
    ControlMode routeMode{ControlMode::Rule};
};

// 旧布尔替身由受理方分配成功序号。有实际绑定时必须回传核实过的服务代次。
class SessionStartReceipt final {
public:
    constexpr SessionStartReceipt(bool started) noexcept : started_(started) {}
    [[nodiscard]] static constexpr SessionStartReceipt
    verified(std::uint64_t generation, std::uint16_t localHttpPort = 0) noexcept {
        SessionStartReceipt result(generation != 0);
        result.generation_ = generation;
        result.localHttpPort_ = localHttpPort;
        return result;
    }
    [[nodiscard]] constexpr operator bool() const noexcept { return started_; }
    [[nodiscard]] constexpr std::uint64_t generation() const noexcept { return generation_; }

    [[nodiscard]] constexpr std::uint16_t localHttpPort() const noexcept { return localHttpPort_; }

private:
    std::uint16_t localHttpPort_{};
    bool started_;
    std::uint64_t generation_{};
};
} // namespace nuclearboat::sdk::application
