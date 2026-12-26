// M15 · 一次联网恢复。以原意图核对停止顺序，以新的操作标识建立新绑定。
// 验证 U15-10、I6-7。只保留身份与版本，不保存原租约或实际出口。
#pragma once
#include "ports/session-start.hpp"
#include <optional>
#include <utility>
namespace nuclearboat::sdk::application {
class NetworkResume final {
public:
    void connected(std::uint64_t ingress) noexcept { origin_ = ingress; }
    void cancel() noexcept {
        origin_ = 0;
        plan_.reset();
    }
    bool arm(std::uint64_t node, std::uint64_t catalog, std::uint64_t runtime,
             ControlMode mode) noexcept {
        if (!origin_ || !node || !catalog || !runtime || plan_)
            return false;
        plan_ = SessionStartRequest{0, origin_, node, catalog, runtime, {}, mode};
        origin_ = 0;
        return true;
    }
    [[nodiscard]] bool pending() const noexcept { return plan_.has_value(); }
    [[nodiscard]] std::optional<SessionStartRequest> take(std::uint64_t attempt) noexcept {
        auto plan = std::exchange(plan_, {});
        if (!plan || attempt <= plan->ingressSequence)
            return {};
        // 原意图由 cancel() 随停止撤销，下一代的操作标识不得复用旧租约身份。
        plan->requestId = plan->ingressSequence = attempt;
        return plan;
    }

private:
    std::uint64_t origin_{};
    std::optional<SessionStartRequest> plan_;
};
} // namespace nuclearboat::sdk::application
