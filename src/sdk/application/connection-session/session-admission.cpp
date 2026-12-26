// M15 · 开启前复核停止顺序，只有执行者确认成功才推进代次。验证见 U15、I6-5。
#include "session-admission.hpp"

#include "proxy-catalog.hpp"

#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace nuclearboat::sdk::application {
namespace {
// Start 只有两个确定结果。由 SessionAdmission 统一转换未明结果。
struct SessionUnconfirmed {};

bool verified(const SessionRouteFacts& facts, const SessionStartRequest& request,
              LeaseBinding binding, bool held) noexcept {
    const bool direct = request.routeMode == ControlMode::Direct;
    return facts.binding == binding && facts.nodeId == request.nodeId &&
           facts.activeNodeId == (direct ? 0 : request.nodeId) &&
           (!direct || facts.proxyHits == 0) && facts.catalogRevision == request.catalogRevision &&
           facts.runtimeRevision == request.runtimeRevision && facts.loopbackOwned &&
           facts.requestSucceeded && facts.held == held && facts.routeMode == request.routeMode;
}
} // namespace

std::optional<bool> removalRequiresStop(std::optional<std::uint64_t> subscriptionId,
                                        std::span<const std::uint64_t> affected,
                                        std::optional<std::uint64_t> selected,
                                        std::optional<std::uint64_t> active, bool online) noexcept {
    if ((subscriptionId && (*subscriptionId <= 1 || affected.empty())) || selected == 0 ||
        active == 0 || (online && !selected) || (!online && active))
        return {};

    try {
        // 只比较本次确认范围，范围外的选择与出口不算被移除。M18 同时拒绝重复身份。
        std::vector<domain::NodeId> previous;
        previous.reserve(affected.size());
        for (const auto id : affected) {
            if (!id)
                return {};
            previous.push_back({std::to_string(id)});
        }
        const auto identity = [](std::optional<std::uint64_t> id) -> std::optional<domain::NodeId> {
            if (!id)
                return {};
            return domain::NodeId{std::to_string(*id)};
        };
        const auto action =
            subscriptionId ? domain::CatalogAction::Delete : domain::CatalogAction::Clear;
        const auto impact = domain::compareCatalog(
            {action, true, previous, {}, identity(selected), identity(active)});
        switch (impact.requirement) {
        case domain::ChangeRequirement::DisconnectFirst:
            return online;
        case domain::ChangeRequirement::Ready:
            // 全量清空的归还要求独立于实际出口，直连时也必须先归还。
            return online && !subscriptionId;
        default:
            return {};
        }
    } catch (...) {
        // 无法完整构造差异时不能把失败解释为无需归还。
        return {};
    }
}

SessionStartReceipt VerifiedSession::start(const SessionStartRequest& request) {
    if (release_)
        throw SessionUnconfirmed{};
    if (request.stop.stop_requested() || !request.requestId || !request.ingressSequence ||
        !request.nodeId || !request.catalogRevision || !request.runtimeRevision ||
        !validControlMode(request.routeMode))
        return false;
    const auto binding = runtime_.plan(request);
    if (!binding.valid() || binding.controlPort < 1024 || binding.httpPort < 1024 ||
        binding.generation <= lastGeneration_)
        return false;

    // 首次核实可能已占用入口。先记住收尾责任，不能让异常漏掉本代服务。
    lastGeneration_ = binding.generation;
    release_.emplace(binding, runtime_, runtime_);
    try {
        if (verified(runtime_.inspectRoute(request, binding), request, binding, false) &&
            !request.stop.stop_requested() &&
            runtime_.acquire(binding, request.stop) == Acquisition::Held &&
            !request.stop.stop_requested() &&
            verified(runtime_.inspectRoute(request, binding), request, binding, true) &&
            !request.stop.stop_requested())
            return SessionStartReceipt::verified(binding.generation);
    } catch (...) {
        // 即使接管操作没有回执，仍按原绑定归还并复核。
    }
    if (!stop())
        throw SessionUnconfirmed{};
    return false;
}

bool VerifiedSession::stop() noexcept {
    if (!release_)
        return true;
    try {
        // 许可交付前若引用重现，重试须从归还核实开始。服务已停则只等守护。
        auto stopped = release_->confirmation();
        if (!stopped) {
            if (!release_->release())
                return false;
            stopped = release_->confirmation();
        }
        if (!stopped || !runtime_.guardStopped(*stopped))
            return false;
        release_.reset();
        return true;
    } catch (...) {
        return false;
    }
}

SessionAdmission::SessionAdmission(Start start) : start_(std::move(start)) {
}

void SessionAdmission::recordStop(std::uint64_t ingressSequence) noexcept {
    auto previous = stoppedThrough_.load();
    while (previous < ingressSequence &&
           !stoppedThrough_.compare_exchange_weak(previous, ingressSequence)) {
    }
}

bool SessionAdmission::superseded(std::uint64_t ingressSequence) const noexcept {
    return ingressSequence <= stoppedThrough_.load();
}

bool SessionAdmission::available() const noexcept {
    return static_cast<bool>(start_);
}

SessionAdmission::Result SessionAdmission::start(const SessionStartRequest& request) noexcept {
    using foundation::ErrorCode;
    if (request.stop.stop_requested() || superseded(request.ingressSequence)) {
        return ErrorCode::Cancelled;
    }
    if (!available() || generation_ == std::numeric_limits<std::uint64_t>::max()) {
        return ErrorCode::Unavailable;
    }
    try {
        const auto receipt = start_(request);
        if (!receipt) {
            return request.stop.stop_requested() ? ErrorCode::Cancelled : ErrorCode::Unavailable;
        }
        if (const auto generation = receipt.generation()) {
            if (generation <= generation_)
                return ErrorCode::Unconfirmed;
            localHttpPort_ = receipt.localHttpPort();
            generation_ = generation;
            return generation_;
        }
        localHttpPort_ = 0;
        return ++generation_;
    } catch (...) {
        // 未取得明确回执。拒绝后续接管，直到停止操作核实归还。
        return ErrorCode::Unconfirmed;
    }
}
} // namespace nuclearboat::sdk::application
