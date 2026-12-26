// M20 · 预检与启动使用完全相同的内存候选。独立版本锁、创建时归组、按候选核实监听。
// 验证 managed_control。日志不能授权，只有归属、鉴权与数据入口回读都通过才报告控制就绪。
#include "managed-control.hpp"
#include "controller-channel.hpp"
#include "inspection-process.hpp"
#include "proxy-core.hpp"
#include <QRandomGenerator>
#include <algorithm>
#include <array>
#include <mutex>
#include <shared_mutex>

namespace nuclearboat::sdk::adapters {
using namespace application;
namespace {
// 与可变的控制、关闭及租约对象隔离。工作者不获取 Process、Job 或宿主回调。
struct ReadyHttpProbe {
    ControlIdentity identity;
    QByteArray secret;
    std::function<bool()> verified;
    std::uint64_t catalogRevision{};
    std::uint64_t member{};
    std::vector<std::uint64_t> members;
    std::vector<std::uint16_t> upstreamPorts;
    struct Lifetime {
        std::stop_source revoke;
        std::shared_mutex requests;
    };
    std::shared_ptr<Lifetime> lifetime = std::make_shared<Lifetime>();
};
QByteArray controllerSecret() {
    std::array<quint32, 8> words{};
    QRandomGenerator::system()->fillRange(words.data(), words.size());
    return QByteArray(reinterpret_cast<const char*>(words.data()), sizeof(words)).toHex();
}
} // namespace

struct ManagedControl::State {
    explicit State(const std::filesystem::path& directory) : root(directory), checks(root) {}
    const std::filesystem::path root;
    const QByteArray secret = controllerSecret();
    std::optional<control::ExpectedRouting> routing;
    std::uint64_t catalogRevision{};
    std::shared_ptr<const ReadyHttpProbe> probe;
    std::vector<std::uint16_t> upstreamPorts;
    QByteArray plan = control::candidatePlan(secret, {ControlMember::Drop});
    void revokeProbe() noexcept {
        auto previous = std::move(probe);
        if (!previous)
            return;
        // 先唤醒并拒绝新请求，再等待发送者退出。归属核查和异步发送之间不能回收进程。
        previous->lifetime->revoke.request_stop();
        std::unique_lock drained(previous->lifetime->requests);
    }
    bool reclaim(ControlIdentity target) noexcept {
        revokeProbe();
        return process.reclaim(target.controlPort, target.httpPort);
    }
    ~State() {
        revokeProbe();
        plan.fill(0);
    }
    IsolatedCore checks;
    inspection::Process process;
    InspectionMetrics metrics;
    std::optional<ControlIdentity> service;
    std::optional<LeaseBinding> lease;
    std::uint16_t httpPort{};
    bool attempted{}, authenticated{};
};

ManagedControl::ManagedControl(const std::filesystem::path& directory)
    : state_(std::make_unique<State>(directory)) {
    state_->checks.bindCandidate(std::string_view(state_->plan));
}
std::unique_ptr<ManagedControl> ManagedControl::forRouting(const std::filesystem::path& directory,
                                                           const ManagedRoutePlan& plan,
                                                           const ReadMemberCredentials& read,
                                                           std::uint16_t httpPort) {
    if (httpPort &&
        (httpPort < 1024 || plan.members.size() != 1 || plan.members.front().host != "127.0.0.1" ||
         plan.members.front().port == httpPort))
        return {};
    return createService(directory, plan, read, httpPort);
}
control::Channel ManagedControl::desktopChannel() const {
    const auto id = state_->service.value();
    return {id.controlPort, state_->secret,
            state_->process.controllerVerifier(id.controlPort, id.httpPort), id.httpPort};
}
std::unique_ptr<ManagedControl>
ManagedControl::createService(const std::filesystem::path& directory, const ManagedRoutePlan& plan,
                              const ReadMemberCredentials& read, std::uint16_t httpPort) {
    auto service = std::make_unique<ManagedControl>(directory);
    auto& state = *service->state_;
    state.httpPort = httpPort;

    auto encoded = control::compilePlan(state.secret, plan, read, httpPort);
    if (encoded.isEmpty())
        return {};
    state.plan = std::move(encoded);
    state.checks.bindCandidate(std::string_view(state.plan));
    state.catalogRevision = plan.catalogRevision;
    state.routing.emplace();
    state.routing->selected = plan.selectorId();
    state.routing->routingRules = plan.routingRules;
    state.routing->mode = plan.routeMode;
    for (const auto& member : plan.members) {
        state.routing->members.push_back(member.id);
        if (member.host == "127.0.0.1")
            state.upstreamPorts.push_back(static_cast<std::uint16_t>(member.port));
        if (member.id == plan.selectorId())
            state.routing->selectedTcpFastOpen =
                member.vless ? member.vless->tcpFastOpen : member.passwordTcpFastOpen;
    }
    return service;
}
ManagedControl::~ManagedControl() = default;
CoreInspectionPort& ManagedControl::preflight() noexcept {
    return state_->checks;
}
std::optional<ControlIdentity> ManagedControl::activeService() const noexcept {
    return state_->service;
}
ControlResult ManagedControl::launch(std::uint64_t generation) {
    if (!generation || state_->attempted || !state_->checks.prepared())
        return ControlResult::Rejected;
    state_->attempted = true;
    std::uint16_t port{};
    auto result =
        state_->process.run(state_->root, InspectionPurpose::IsolatedStartup, state_->metrics,
                            std::string_view(state_->plan), &port, state_->httpPort);
    // 预检和启动共享同一内容，最后一次写管道后即丢弃携带认证的缓冲。
    state_->plan.fill(0);
    if (!state_->process.active())
        return ControlResult::Rejected;
    const ControlIdentity identity{generation, port,
                                   result == InspectionResult::PortInUse ? std::uint16_t{}
                                                                         : state_->httpPort};
    state_->service = identity;
    if (result == InspectionResult::PortInUse)
        return ControlResult::PortInUse;
    if (result != InspectionResult::Passed || !port)
        return ControlResult::Unverified;
    const auto owned = [this, identity] { return ownsController(identity); };
    const control::Channel channel{port, state_->secret, owned, identity.httpPort};
    state_->authenticated = control::authenticate(channel) &&
                            (!state_->routing || control::verifyRouting(channel, *state_->routing));
    // 目标由上游解释。整个计划必须都是回环成员。纯控制夹具只可签发独立候选探针。
    if (state_->authenticated && state_->routing && state_->catalogRevision &&
        state_->upstreamPorts.size() == state_->routing->members.size() &&
        (identity.httpPort || state_->routing->members.size() > 1)) {
        auto verify = state_->process.controllerVerifier(identity.controlPort, identity.httpPort);
        if (verify)
            state_->probe = std::make_shared<const ReadyHttpProbe>(ReadyHttpProbe{
                identity, state_->secret, std::move(verify), state_->catalogRevision,
                state_->routing->selected, state_->routing->members, state_->upstreamPorts});
    }
    return state_->authenticated ? ControlResult::Ready : ControlResult::Unverified;
}
ProbeService::Executor ManagedControl::httpProbe(std::uint16_t targetPort) const {
    return bindHttpProbe(targetPort, ProbePurpose::Manual);
}
ProbeService::Executor ManagedControl::activeExitProbe(std::uint16_t targetPort) const {
    return bindHttpProbe(targetPort, ProbePurpose::ActiveExit);
}
ProbeService::Executor ManagedControl::fallbackProbe(std::uint16_t targetPort,
                                                     std::uint64_t targetId) const {
    return bindHttpProbe(targetPort, ProbePurpose::Fallback, targetId);
}
ProbeService::Executor ManagedControl::bindHttpProbe(std::uint16_t targetPort, ProbePurpose purpose,
                                                     std::uint64_t targetId) const {
    return [weak = std::weak_ptr<const ReadyHttpProbe>(state_->probe), targetPort, purpose,
            targetId](const ProbeTask& task, std::stop_token stop) {
        const auto ready = weak.lock();
        const auto& id = task.identity;
        if (!ready || targetPort < 1024 || targetPort == ready->identity.controlPort ||
            targetPort == ready->identity.httpPort || id.method != ProbeMethod::Http ||
            id.purpose != purpose || id.probeTargetId != targetId ||
            (purpose == ProbePurpose::Fallback && !targetId) ||
            id.generation != (purpose == ProbePurpose::Manual ? 0 : ready->identity.generation) ||
            id.catalogRevision != ready->catalogRevision ||
            id.nodeId != std::to_string(task.target.nodeId) ||
            (!ready->identity.httpPort && purpose != ProbePurpose::Fallback) ||
            std::ranges::find(ready->upstreamPorts, targetPort) != ready->upstreamPorts.end() ||
            (purpose == ProbePurpose::Fallback
                 ? (task.target.nodeId == ready->member ||
                    std::ranges::find(ready->members, task.target.nodeId) == ready->members.end())
                 : task.target.nodeId != ready->member))
            return LatencyResult{id, LatencyStatus::Unavailable, {}};
        auto& lifetime = *ready->lifetime;
        if (lifetime.revoke.stop_requested())
            return LatencyResult{id, LatencyStatus::Unavailable, {}};
        std::shared_lock running(lifetime.requests);
        if (lifetime.revoke.stop_requested())
            return LatencyResult{id, LatencyStatus::Unavailable, {}};
        std::stop_source combined;
        const auto interrupt = [&] { combined.request_stop(); };
        std::stop_callback cancelled(stop, interrupt);
        std::stop_callback revoked(lifetime.revoke.get_token(), interrupt);
        const auto result = control::measureHttpDelay(
            {ready->identity.controlPort, ready->secret, ready->verified, ready->identity.httpPort},
            task, targetPort, combined.get_token(),
            purpose == ProbePurpose::Manual ? 0 : ready->identity.generation, targetId);
        return lifetime.revoke.stop_requested() ? LatencyResult{id, LatencyStatus::Unavailable, {}}
                                                : result;
    };
}

bool ManagedControl::ownsController(ControlIdentity target) const noexcept {
    const auto identity = activeService();
    if (identity != target || !target.generation || identity->generation != target.generation ||
        !target.controlPort)
        return false;
    const bool owned = state_->process.ownsController(target.controlPort, target.httpPort);
    return owned && target.controlPort == identity->controlPort &&
           !validateControlEndpoint(
               {"127.0.0.1", target.controlPort, target.generation, identity->generation, owned});
}
bool ManagedControl::listenersAccountedFor(ControlIdentity target) const noexcept {
    if (!target.generation || activeService() != target)
        return false;
    // 即使控制进程已自然退出也要保留身份供回收。无监听不能单独证明就绪。
    return ownsController(target) || state_->process.noListeners();
}
bool ManagedControl::bindLease(LeaseBinding binding) noexcept {
    if (!binding.valid() || state_->lease || !state_->authenticated ||
        !ownsController({binding.generation, binding.controlPort, binding.httpPort}))
        return false;
    // 从绑定开始不能再使用从未接管的空租约许可。
    state_->lease = binding;
    return true;
}
bool ManagedControl::stopAfterReturn(ReleasedLeasePermit permit) noexcept {
    auto target = activeService();
    if (!target || !state_->lease || !permit.consume(*state_->lease) ||
        !listenersAccountedFor(*target) || !state_->reclaim(*target))
        return false;
    state_->authenticated = false;
    state_->service.reset();
    state_->lease.reset();
    return true;
}
bool ManagedControl::stopService(ControlStopPermit permit) noexcept {
    const auto target = activeService();
    if (state_->lease || !target || !permit.consume(*target) || !listenersAccountedFor(*target) ||
        !state_->reclaim(*target))
        return false;
    state_->authenticated = false;
    state_->service.reset();
    return true;
}
std::optional<ControlSelection> ManagedControl::readSelection(ControlIdentity target) {
    if (state_->routing || !state_->authenticated || activeService() != target)
        return {};
    return control::selection(
        {target.controlPort, state_->secret, [this, target] { return ownsController(target); }});
}
WriteResponse ManagedControl::changeSelection(ControlIdentity target, const ControlChange& change) {
    if (state_->routing || !state_->authenticated || activeService() != target)
        return WriteResponse::Unknown;
    return control::change(
        {target.controlPort, state_->secret, [this, target] { return ownsController(target); }},
        change);
}
} // namespace nuclearboat::sdk::adapters
