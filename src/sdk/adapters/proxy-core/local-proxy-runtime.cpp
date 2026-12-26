// M20 · 真实控制面服务，持有工作目录与已回读的计划。验证 local_proxy、U20。
// M15 控制发布及撤销时序。采集线程仅持有本代进程验证句柄，晚到结果不能污染下一代。
#include "local-proxy-runtime.hpp"
#include "controller-channel.hpp"
#include "managed-control.hpp"
#include <QTemporaryDir>
#include <algorithm>
#include <chrono>
#include <mutex>
namespace nuclearboat::sdk::adapters {
using namespace application;
namespace {
bool validIngress(const ManagedRoutePlan& plan, std::uint16_t port) {
    if (port < 1024)
        return false;
    for (auto& m : plan.members) {
        auto host = QByteArray::fromStdString(m.host).toLower();
        if (m.port == port && (host.startsWith("127.") || host == "localhost" ||
                               host == "localhost." || host == "::1" || host == "0.0.0.0"))
            return false;
    }
    return true;
}
control::ExpectedRouting expectedRouting(const ManagedRoutePlan& plan) {
    control::ExpectedRouting expected;
    expected.selected = plan.selectorId();
    expected.mode = plan.routeMode;
    expected.routingRules = plan.routingRules;
    for (auto& member : plan.members) {
        expected.members.push_back(member.id);
        if (member.id == expected.selected)
            expected.selectedTcpFastOpen =
                member.vless ? member.vless->tcpFastOpen : member.passwordTcpFastOpen;
    }
    return expected;
}
bool contains(const ManagedRoutePlan& plan, std::uint64_t id) {
    return std::ranges::find(plan.members, id, &ManagedProxyMember::id) != plan.members.end();
}
struct Reader {
    ControlIdentity id;
    QByteArray secret;
    std::function<bool()> owned;
    std::stop_token closing;
    control::Channel channel() const { return {id.controlPort, secret, owned, id.httpPort}; }
};
} // namespace
struct LocalProxyRuntime::State {
    State(ReadMemberCredentials callback, CheckEndpoint verify, std::uint16_t port)
        : read(std::move(callback)), check(std::move(verify)), httpPort(port) {}
    bool reachable(const ManagedRoutePlan& target, std::stop_token stop) const {
        if (stop.stop_requested())
            return false;
        if (target.routeMode == ControlMode::Direct)
            return true;
        const auto it =
            std::ranges::find(target.members, target.selectorId(), &ManagedProxyMember::id);
        return it != target.members.end() && it->port > 0 && it->port <= 65535 && check &&
               check(it->host, static_cast<std::uint16_t>(it->port), stop);
    }
    std::mutex mutex;
    ReadMemberCredentials read;
    const CheckEndpoint check;
    const std::uint16_t httpPort;
    std::unique_ptr<QTemporaryDir> directory;
    std::unique_ptr<ManagedControl> service;
    std::shared_ptr<ManagedTrafficSource> source = std::make_shared<ManagedTrafficSource>();
    std::optional<ManagedRoutePlan> plan;
    std::optional<Reader> reader;
    std::stop_source closing;
    std::uint64_t sampleId{};
    bool verified() const {
        return reader && plan && control::verifyRouting(reader->channel(), expectedRouting(*plan));
    }
    LeaseBinding identity() const {
        if (!reader)
            return {};
        const auto id = reader->id;
        // 显式代理无系统租约或守护进程。仅用这一代服务的身份关联 M15 操作。
        return {0, id.generation, 0, id.controlPort, id.httpPort};
    }
    bool matches(const OnlineSelection& change) const {
        return reader && reader->id.generation == change.generation && plan &&
               plan->routeMode != ControlMode::Direct &&
               change.catalogRevision >= plan->catalogRevision &&
               change.fromNodeId == plan->selectorId() &&
               change.selectedBefore() == plan->selectedId && contains(*plan, change.toNodeId) &&
               contains(*plan, change.selectedAfter());
    }
};
LocalProxyRuntime::LocalProxyRuntime(ReadMemberCredentials read, CheckEndpoint check,
                                     std::uint16_t port)
    : state_(std::make_unique<State>(std::move(read), std::move(check), port)) {
}
LocalProxyRuntime::~LocalProxyRuntime() = default;
ControlServicePort* LocalProxyRuntime::prepare(ManagedRoutePlan plan, std::stop_token stop) {
    auto& s = *state_;
    if (!validIngress(plan, s.httpPort) || !s.reachable(plan, stop))
        return nullptr;
    std::lock_guard lock(s.mutex);
    if (s.service || stop.stop_requested())
        return nullptr;
    s.directory = std::make_unique<QTemporaryDir>();
    if (!s.directory->isValid())
        return nullptr;
    s.service =
        ManagedControl::createService(s.directory->path().toStdWString(), plan, s.read, s.httpPort);
    if (s.service)
        s.plan.emplace(std::move(plan));
    return s.service.get();
}
bool LocalProxyRuntime::publish(std::uint64_t generation) {
    auto& s = *state_;
    std::lock_guard lock(s.mutex);
    if (!s.service || s.reader || !s.source->begin(*s.service, generation))
        return false;
    const auto channel = s.service->desktopChannel();
    s.closing = std::stop_source{};
    s.reader.emplace(Reader{*s.service->activeService(), channel.secret, channel.verified,
                            s.closing.get_token()});
    return s.verified();
}
void LocalProxyRuntime::withdraw() noexcept {
    auto& s = *state_;
    std::lock_guard lock(s.mutex);
    s.closing.request_stop();
    if (s.reader)
        s.source->end(s.reader->id.generation);
    s.reader.reset();
}
void LocalProxyRuntime::discard() noexcept {
    auto& s = *state_;
    std::lock_guard lock(s.mutex);
    if (s.reader || (s.service && (s.service->activeService() || s.service->preflight().active())))
        return;
    s.plan.reset();
    s.service.reset();
    s.directory.reset();
}
OnlineRouteFacts LocalProxyRuntime::inspectSelection(std::stop_token stop) {
    auto& s = *state_;
    std::lock_guard lock(s.mutex);
    if (stop.stop_requested() || !s.verified())
        return {};
    return {s.reader->id.generation,
            s.plan->routeMode == ControlMode::Direct ? 0 : s.plan->selectorId(),
            true,
            false,
            false,
            s.plan->selectedId,
            true,
            true};
}
bool LocalProxyRuntime::preflightSelection(const OnlineSelection& change, std::stop_token stop) {
    auto& s = *state_;
    std::unique_lock lock(s.mutex);
    if (stop.stop_requested() || !s.matches(change) || !s.verified())
        return false;
    const auto it = std::ranges::find(s.plan->members, change.toNodeId, &ManagedProxyMember::id);
    const auto host = it->host;
    const auto port = static_cast<std::uint16_t>(it->port);
    lock.unlock();
    // 换线准备可并发。写入时在锁内重新核对代次、旧出口及实际选择组。
    return s.check && s.check(host, port, stop);
}
bool LocalProxyRuntime::writeSelection(const OnlineSelection& change, std::stop_token stop) {
    auto& s = *state_;
    std::lock_guard lock(s.mutex);
    if (stop.stop_requested() || !s.matches(change) || !s.verified())
        return false;
    auto next = *s.plan;
    if (next.selectedId != change.selectedAfter()) {
        if (next.runtimeRevision == change.runtimeRevision)
            ++next.runtimeRevision;
        else if (next.runtimeRevision == change.runtimeRevision + 1)
            next.runtimeRevision = change.runtimeRevision;
        else
            return false;
    }
    next.selectedId = change.selectedAfter();
    next.fallbackNodeId =
        change.toNodeId == next.selectedId ? std::nullopt : std::optional{change.toNodeId};
    if (stop.stop_requested())
        return false;
    const auto channel = s.reader->channel();
    (void)control::select(channel, next.selectorId());
    if (!control::verifyRouting(channel, expectedRouting(next))) {
        if (!s.verified())
            s.plan.reset();
        return false;
    }
    s.plan = std::move(next);
    return true;
}
OnlineReloadFacts LocalProxyRuntime::inspectReload(std::stop_token stop) {
    auto& s = *state_;
    std::lock_guard lock(s.mutex);
    if (stop.stop_requested() || !s.verified())
        return {};
    const auto& plan = *s.plan;
    OnlineReloadFacts facts;
    facts.binding = s.identity();
    facts.catalogRevision = plan.catalogRevision;
    facts.runtimeRevision = plan.runtimeRevision;
    facts.builtinRevision = plan.builtinRevision;
    facts.selectedId = plan.selectedId;
    facts.activeNodeId = plan.routeMode == ControlMode::Direct ? 0 : plan.selectorId();
    facts.memberIds = expectedRouting(plan).members;
    facts.loopbackOwned = facts.held = facts.rejectFirst = facts.globalSelectsGroup =
        facts.localControlVerified = true;
    facts.ruleMode = plan.routeMode == ControlMode::Rule;
    facts.routeMode = plan.routeMode;
    facts.activeProfileId = plan.activeProfileId;
    facts.routingRules = plan.routingRules;
    auto rules = std::string_view(plan.routingRules);
    if (rules.ends_with('\n'))
        rules.remove_suffix(1);
    if (rules.ends_with('\r'))
        rules.remove_suffix(1);
    facts.finalMatchSelectsGroup = rules.ends_with("MATCH,PROXY");
    return facts;
}
bool LocalProxyRuntime::preflightReload(LeaseBinding binding, const ManagedRoutePlan& plan,
                                        std::stop_token stop) {
    auto& s = *state_;
    std::unique_lock lock(s.mutex);
    if (stop.stop_requested() || !s.reader || binding != s.identity() ||
        !validIngress(plan, s.httpPort))
        return false;
    auto encoded = control::compilePlan(s.reader->secret, plan, s.read, s.httpPort);
    const bool ready = !encoded.isEmpty();
    encoded.fill(0);
    lock.unlock();
    return ready && s.reachable(plan, stop);
}
bool LocalProxyRuntime::writeReload(LeaseBinding binding, const ManagedRoutePlan& expected,
                                    const ManagedRoutePlan& replacement, std::stop_token stop) {
    auto& s = *state_;
    std::lock_guard lock(s.mutex);
    if (stop.stop_requested() || !s.reader || binding != s.identity() || s.plan != expected ||
        !validIngress(replacement, s.httpPort) || !s.verified())
        return false;
    auto payload = control::compilePlan(s.reader->secret, replacement, s.read, s.httpPort);
    if (payload.isEmpty() || stop.stop_requested())
        return false;
    const auto channel = s.reader->channel();
    // 端点改变且显示 ID 相同的订阅必须有确切成功回执，不能仅依赖名称回读。
    if (!control::install(channel, std::move(payload))) {
        auto original = control::compilePlan(s.reader->secret, expected, s.read, s.httpPort);
        if (!control::install(channel, std::move(original)))
            s.plan.reset();
        return false;
    }
    if (!control::verifyRouting(channel, expectedRouting(replacement))) {
        auto original = control::compilePlan(s.reader->secret, expected, s.read, s.httpPort);
        if (!control::install(channel, std::move(original)) || !s.verified())
            s.plan.reset();
        return false;
    }
    s.plan = replacement;
    return true;
}
std::shared_ptr<ManagedTrafficSource> LocalProxyRuntime::traffic() const {
    return state_->source;
}
std::uint64_t LocalProxyRuntime::poll(std::stop_token stop) {
    auto& s = *state_;
    std::unique_lock lock(s.mutex);
    if (!s.reader || stop.stop_requested())
        return 0;
    const auto reader = *s.reader;
    const auto generation = reader.id.generation;
    if (!s.plan || !reader.owned())
        return generation;
    if (!s.source->requested(generation))
        return 0;
    lock.unlock();
    std::stop_source cancel;
    const auto interrupt = [&] { cancel.request_stop(); };
    std::stop_callback shutdown(stop, interrupt), disconnect(reader.closing, interrupt);
    const auto totals = control::traffic(reader.channel(), cancel.get_token());
    lock.lock();
    if (cancel.stop_requested() || !s.reader || s.reader->id != reader.id)
        return 0;
    if (!s.plan || !reader.owned())
        return generation;
    using namespace std::chrono;
    const auto ms = duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    const auto [up, down] = totals.value_or(control::Totals{});
    (void)s.source->record(
        *s.service, {generation, ++s.sampleId, up, down, static_cast<std::uint64_t>(ms), !totals});
    return 0;
}
LatencyResult LocalProxyRuntime::measure(const ProbeTask& task, std::stop_token stop) {
    auto& s = *state_;
    std::unique_lock lock(s.mutex);
    const auto& id = task.identity;
    if (!s.reader || !s.plan || id.method != ProbeMethod::Http ||
        id.purpose != ProbePurpose::Manual || id.catalogRevision < s.plan->catalogRevision ||
        !contains(*s.plan, task.target.nodeId) || id.nodeId != std::to_string(task.target.nodeId) ||
        !id.batchId || !id.sampleId)
        return {id, LatencyStatus::Unavailable, {}};
    const auto reader = *s.reader;
    lock.unlock();
    std::stop_source cancel;
    const auto interrupt = [&] { cancel.request_stop(); };
    std::stop_callback shutdown(stop, interrupt), disconnect(reader.closing, interrupt);
    return control::desktopDelay(reader.channel(), task, cancel.get_token());
}
} // namespace nuclearboat::sdk::adapters
