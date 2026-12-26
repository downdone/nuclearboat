// U15、I6、D06、D07 · 内存入口和租约。无套接字、系统写入或真实守护。
// 预检线程可并行等待；写入和回读只由目录线程执行。测试驱动按阶段放行。
#pragma once

#include "ports/online-reload-port.hpp"
#include "ports/online-selection-port.hpp"
#include "session-admission.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <sstream>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nuclearboat::tests {
enum class SessionPause { none, beforeWrite, afterWrite, beforeReadback, beforeReceipt };

class ControlledSessionRuntime : public sdk::application::SessionRuntimePort,
                                 public sdk::application::OnlineSelectionPort,
                                 public sdk::application::OnlineReloadPort {
    using Binding = sdk::application::LeaseBinding;
    using Start = sdk::application::SessionStartRequest;
    using Facts = sdk::application::SessionRouteFacts;
    using Return = sdk::application::ReturnFacts;
    using Mode = sdk::application::ControlMode;

public:
    mutable std::atomic_uint32_t plans{};
    std::atomic_uint32_t acquisitions{}, restores{}, stops{}, requests{}, writes{}, guardChecks{};
    std::atomic_uint32_t directRequests{};
    std::atomic_uint32_t returnChecks{}, permitDeliveries{}, liveServices{}, liveGuards{};
    std::atomic_uint64_t rejectedNode{}, selectedNode{}, activeNode{}, generation{};
    std::atomic_bool held{}, externalSetting{}, uncertainReturn{}, guardAlive{};
    std::atomic_bool reappearAtInspection{}, endpointReferenced{};
    std::atomic<SessionPause> pauseAt{SessionPause::none};
    std::atomic_bool waiting{}, sawCancellation{};
    std::atomic_uint64_t timeoutNode{};
    std::atomic_uint32_t preflights{}, selectionWrites{}, selectionReads{};
    std::atomic_bool pauseSelectionReadback{}, selectionWaiting{};
    std::atomic_uint64_t pausePreflightNode{}, pauseWriteNode{}, lastPreparedNode{};
    std::atomic_uint32_t preflightWaiting{}, writeWaiting{}, finishedPreflights{};
    std::atomic_uint32_t activePreflights{}, peakPreflights{};
    std::atomic_uint16_t controlPort{}, httpPort{};
    std::atomic_uint32_t reloadPreflights{}, reloadWrites{}, reloadReads{};
    std::atomic_uint64_t loadedMembers{}, loadedRevision{};
    std::atomic_bool reloadTimeout{}, failReloadReadback{}, pauseReloadReadback{}, reloadWaiting{};
    std::atomic_bool failRoutingReadback{}, failRouteProbe{};
    std::atomic_bool failModeReadback{}, failGlobalBinding{}, failProbeNode{};
    std::atomic<Mode> routeMode{Mode::Rule};
    std::atomic_uint64_t activeProfileId{};
    std::uint64_t initialProfileId{1};
    std::string initialRoutingRules{"MATCH,PROXY\n"};
    // 首次启动默认只载入在用节点。多成员测试在启动前独立提供初始集合。
    std::vector<std::uint64_t> initialMembers;

    [[nodiscard]] std::string routeFor(std::string_view host) const {
        std::lock_guard lock(routingMutex_);
        if (!held.load() || externalSetting.load() || !activeProfileId.load())
            return {};
        if (routeMode.load() == Mode::Direct)
            return "DIRECT";
        return routeMode.load() == Mode::Global ? "PROXY" : observedRoute(rules_, host).second;
    }

    [[nodiscard]] std::uint64_t requestFor(std::string_view host) {
        const auto action = routeFor(host);
        if (action == "DIRECT")
            ++directRequests;
        if (action != "PROXY")
            return 0;
        return request();
    }

    void resumeReload() {
        {
            std::lock_guard lock(selectionMutex_);
            pauseReloadReadback = false;
        }
        selectionReady_.notify_all();
    }

    [[nodiscard]] sdk::application::OnlineReloadFacts inspectReload(std::stop_token stop) override {
        ++reloadReads;
        const bool afterWrite = std::exchange(reloadPending_, false);
        if (afterWrite && pauseReloadReadback.load()) {
            std::unique_lock lock(selectionMutex_);
            reloadWaiting = true;
            const bool ready = selectionReady_.wait_for(
                lock, stop, std::chrono::seconds(8), [&] { return !pauseReloadReadback.load(); });
            // 暂停只消费首次回读，取消触发的原计划恢复仍需立即完成核对。
            pauseReloadReadback = false;
            reloadWaiting = false;
            if (!ready)
                return {};
        }
        const auto active = activeNode.load();
        sdk::application::OnlineReloadFacts facts{
            binding_, loadedRevision.load(), loadedRuntime_, 1, selectedNode.load(), active, members_,
            liveServices.load() == 1, held.load() && !externalSetting.load(), true, true,
            true, true, active && active != rejectedNode.load(), !liveServices.load()};
        {
            std::lock_guard lock(routingMutex_);
            facts.activeProfileId = activeProfileId.load();
            facts.routingRules = rules_;
            facts.routeMode = routeMode.load();
            facts.ruleMode = facts.routeMode == Mode::Rule;
            if (facts.routeMode == Mode::Global) {
                facts.probeAction = "PROXY";
            } else if (facts.routeMode == Mode::Direct) {
                facts.probeAction = "DIRECT";
                facts.requestSucceeded = facts.loopbackOwned && facts.held && !active;
                if (facts.requestSucceeded)
                    ++directRequests;
            } else {
                const auto probe = observedRoute(rules_, sdk::application::routingProbeDomain);
                facts.probeRuleLine = probe.first;
                facts.probeAction = probe.second;
            }
            if (facts.probeAction == "PROXY" && facts.requestSucceeded)
                facts.probeNodeId = active;
            facts.proxyHits = facts.probeNodeId ? 1u : 0u;
            facts.finalMatchSelectsGroup = rules_.ends_with("MATCH,PROXY\n") ||
                                           rules_.ends_with("MATCH,PROXY\r\n") ||
                                           rules_.ends_with("MATCH,PROXY");
        }
        if (afterWrite && failReloadReadback.exchange(false))
            facts.finalMatchSelectsGroup = !facts.finalMatchSelectsGroup;
        if (afterWrite && failRoutingReadback.exchange(false))
            facts.routingRules.insert(0, "DOMAIN,unexpected.invalid,DIRECT\n");
        if (afterWrite && failRouteProbe.exchange(false))
            facts.probeAction = facts.probeAction == "PROXY" ? "DIRECT" : "PROXY";
        if (afterWrite && failModeReadback.exchange(false))
            facts.routeMode = facts.ruleMode ? Mode::Global : Mode::Rule;
        if (afterWrite && failGlobalBinding.exchange(false))
            facts.globalSelectsGroup = false;
        if (afterWrite && failProbeNode.exchange(false))
            ++facts.probeNodeId;
        return facts;
    }

    [[nodiscard]] bool preflightReload(Binding binding,
                                       const sdk::application::ManagedRoutePlan& plan,
                                       std::stop_token stop) override {
        ++reloadPreflights;
        if (binding != binding_ || !held.load() || stop.stop_requested() ||
            plan.members.empty() || plan.members.size() > 500 ||
            !plan.activeProfileId || reloadTimeout.load())
            return false;
        const bool direct = routeMode.load() == Mode::Direct;
        const bool switching = plan.routeMode != routeMode.load();
        if ((plan.fallbackNodeId && (plan.routeMode == Mode::Direct || switching ||
                                     *plan.fallbackNodeId == plan.selectedId)) ||
            (!direct && (plan.selectedId != selectedNode.load() ||
                         (!switching && plan.selectorId() != activeNode.load()))))
            return false;
        if (plan.routeMode != Mode::Direct && (direct || plan.selectorId() != activeNode.load())) {
            lastPreparedNode = plan.selectorId();
            if (plan.selectorId() == timeoutNode.load() || plan.selectorId() == rejectedNode.load())
                return false;
        }
        const bool activating = plan.activeProfileId != activeProfileId.load();
        const bool runtimeChange = activating || switching;
        if (!sdk::application::validControlMode(plan.routeMode) || (activating && switching) ||
            plan.runtimeRevision < loadedRuntime_ + runtimeChange ||
            plan.catalogRevision < loadedRevision.load() + !runtimeChange ||
            observedRoute(plan.routingRules, sdk::application::routingProbeDomain).second.empty())
            return false;
        if (runtimeChange && plan.members.size() != members_.size())
            return false;
        bool selected{}, selector{};
        std::uint64_t previous{};
        for (const auto& member : plan.members) {
            if (member.id <= previous)
                return false;
            previous = member.id;
            selected |= member.id == plan.selectedId;
            selector |= member.id == plan.selectorId();
        }
        return selected && selector;
    }

    [[nodiscard]] bool writeReload(Binding binding,
                                   const sdk::application::ManagedRoutePlan& expected,
                                   const sdk::application::ManagedRoutePlan& replacement,
                                   std::stop_token stop) override {
        if (binding != binding_ || !held.load() || externalSetting.load() ||
            expected.catalogRevision != loadedRevision.load() ||
            expected.runtimeRevision != loadedRuntime_ || expected.builtinRevision != 1 ||
            expected.selectedId != selectedNode.load() ||
            expected.members.size() != members_.size() ||
            expected.activeProfileId != activeProfileId.load() ||
            replacement.builtinRevision != 1 ||
            (expected.routeMode == Mode::Direct ? 0 : expected.selectorId()) != activeNode.load() ||
            expected.routeMode != routeMode.load() || stop.stop_requested())
            return false;
        // 直连期间可以连续改选。切回或撤回时须按已确认的原计划整体替换。
        const bool direct =
            expected.routeMode == Mode::Direct || replacement.routeMode == Mode::Direct;
        if (!direct && expected.selectedId != replacement.selectedId)
            return false;
        const bool activating = expected.activeProfileId != replacement.activeProfileId;
        const bool switching = expected.routeMode != replacement.routeMode;
        if ((!switching && expected.fallbackNodeId != replacement.fallbackNodeId) ||
            (replacement.routeMode == Mode::Direct && replacement.fallbackNodeId))
            return false;
        if (switching && (activating || expected.routingRules != replacement.routingRules ||
                          !sdk::application::validControlMode(replacement.routeMode)))
            return false;
        if (activating || switching) {
            // 默认配置、直连改选与非当前场景映射不重载。实际旧计划已逐项核实，版本可跨越。
            const bool forward = expected.runtimeRevision < replacement.runtimeRevision &&
                                 expected.catalogRevision <= replacement.catalogRevision;
            const bool rollback = replacement.runtimeRevision < expected.runtimeRevision &&
                                  replacement.catalogRevision <= expected.catalogRevision;
            if (expected.members != replacement.members || (!forward && !rollback))
                return false;
        } else {
            const bool forward = expected.catalogRevision < replacement.catalogRevision &&
                                 expected.runtimeRevision <= replacement.runtimeRevision;
            const bool rollback = replacement.catalogRevision < expected.catalogRevision &&
                                  replacement.runtimeRevision <= expected.runtimeRevision;
            if ((!forward && !rollback) || replacement.routingRules != expected.routingRules)
                return false;
        }
        for (std::size_t i = 0; i < members_.size(); ++i)
            if (expected.members[i].id != members_[i])
                return false;
        std::vector<std::uint64_t> members;
        for (const auto& member : replacement.members)
            members.push_back(member.id);
        if (std::ranges::find(members, replacement.selectedId) == members.end() ||
            std::ranges::find(members, replacement.selectorId()) == members.end())
            return false;
        std::lock_guard lock(routingMutex_);
        if (stop.stop_requested() || expected.routingRules != rules_)
            return false;
        rules_ = replacement.routingRules;
        activeProfileId = replacement.activeProfileId;
        routeMode = replacement.routeMode;
        selectedNode = replacement.selectedId;
        activeNode = replacement.routeMode == Mode::Direct ? 0 : replacement.selectorId();
        members_ = std::move(members);
        loadedMembers = members_.size();
        loadedRevision = replacement.catalogRevision;
        loadedRuntime_ = replacement.runtimeRevision;
        reloadPending_ = true;
        ++reloadWrites;
        return true;
    }

    void resumePreflight() { resumeNode(pausePreflightNode); }
    void resumeWrite() { resumeNode(pauseWriteNode); }

    // 受控流的出口在打开时固定，换线只作用于新请求。会话结束后旧流不可复用。
    struct OpenRequest {
        const ControlledSessionRuntime& runtime;
        std::uint64_t generation{}, nodeId{};
        [[nodiscard]] std::uint64_t request() const noexcept {
            return generation && runtime.generation.load() == generation && runtime.held.load()
                       ? nodeId
                       : 0;
        }
    };

    [[nodiscard]] OpenRequest openRequest() noexcept {
        return {*this, generation.load(), request()};
    }

    void resumeSelection() {
        {
            std::lock_guard lock(selectionMutex_);
            pauseSelectionReadback = false;
        }
        selectionReady_.notify_all();
    }

    [[nodiscard]] sdk::application::OnlineRouteFacts
    inspectSelection(std::stop_token stop) override {
        ++selectionReads;
        if (readbackPending_ && pauseSelectionReadback.load()) {
            std::unique_lock lock(selectionMutex_);
            selectionWaiting = true;
            const bool ready = selectionReady_.wait_for(
                lock, stop, std::chrono::seconds(8), [&] { return !pauseSelectionReadback.load(); });
            selectionWaiting = false;
            if (!ready)
                return {};
        }
        const auto current = activeNode.load();
        const bool succeeded = readbackPending_.exchange(false)
                                   ? current && request() == current
                                   : current && current != rejectedNode.load();
        return {generation.load(),
                current,
                held.load() && !externalSetting.load(),
                succeeded,
                !liveServices.load(),
                selectedNode.load(),
                liveServices.load() == 1};
    }

    [[nodiscard]] bool preflightSelection(const sdk::application::OnlineSelection& change,
                                          std::stop_token stop) override {
        ++preflights;
        const auto active = ++activePreflights;
        auto peak = peakPreflights.load();
        while (peak < active && !peakPreflights.compare_exchange_weak(peak, active)) {
        }
        // 更早的写入可能尚在回读。此处只探测目标，不要求旧出口此刻仍被选中。
        const bool prepared = waitForNode(change.toNodeId, pausePreflightNode, preflightWaiting,
                                          stop) &&
                              change.generation == generation.load() && held.load() &&
                              !externalSetting.load() && change.toNodeId &&
                              change.toNodeId != timeoutNode.load();
        lastPreparedNode = change.toNodeId;
        --activePreflights;
        ++finishedPreflights;
        return prepared;
    }

    [[nodiscard]] bool writeSelection(const sdk::application::OnlineSelection& change,
                                      std::stop_token stop) override {
        if (stop.stop_requested() || !matches(change) ||
            ((change.fromSelectedId || change.toSelectedId) &&
             (selectedNode.load() != change.selectedBefore() || liveServices.load() != 1 ||
              (change.selectedBefore() == change.selectedAfter() &&
               loadedRuntime_ != change.runtimeRevision) ||
              std::ranges::find(members_, change.toNodeId) == members_.end())))
            return false;
        ++selectionWrites;
        if (change.selectedBefore() != change.selectedAfter())
            loadedRuntime_ = loadedRuntime_ == change.runtimeRevision ? change.runtimeRevision + 1
                                                                      : change.runtimeRevision;
        activeNode = change.toNodeId;
        selectedNode = change.selectedAfter();
        readbackPending_ = true;
        // 写入已生效，回执可以晚于下一项的准备结果。
        return waitForNode(change.toNodeId, pauseWriteNode, writeWaiting, stop);
    }

    [[nodiscard]] bool idle() const noexcept {
        return !liveServices.load() && !liveGuards.load() && !generation.load() &&
               !activeNode.load() && !selectedNode.load() && !held.load() && !endpointReferenced.load() &&
               !waiting.load() && !selectionWaiting.load() && !writeWaiting.load() &&
               !activePreflights.load() && !reloadWaiting.load() && !loadedMembers.load() &&
               !controlPort.load() && !httpPort.load() && !activeProfileId.load();
    }

    void waitAt(SessionPause point, std::stop_token stop) {
        if (pauseAt.load() != point || !stop.stop_possible())
            return;
        // 即使取消先于进入等待，stop_token 也能唤醒。超时仅防止测试失败时挂起。
        std::condition_variable_any wake;
        std::mutex mutex;
        std::unique_lock lock(mutex);
        waiting = true;
        wake.wait_for(lock, stop, std::chrono::seconds(8), [] { return false; });
        sawCancellation = stop.stop_requested();
        waiting = false;
    }

    [[nodiscard]] std::uint64_t request() noexcept {
        if (!held.load() || externalSetting.load())
            return 0;
        return probe();
    }

    [[nodiscard]] Binding plan(const Start& start) const noexcept override {
        ++plans;
        return {start.requestId, start.ingressSequence, start.ingressSequence, 43001, 43002};
    }

    [[nodiscard]] Facts inspectRoute(const Start& start, Binding binding) override {
        if (!binding_.valid()) {
            binding_ = binding;
            target_ = start;
            controlPort = binding.controlPort;
            httpPort = binding.httpPort;
            members_ = initialMembers;
            if (members_.empty())
                members_.push_back(start.nodeId);
            loadedMembers = members_.size();
            loadedRevision = start.catalogRevision;
            loadedRuntime_ = start.runtimeRevision;
            {
                std::lock_guard lock(routingMutex_);
                rules_ = initialRoutingRules;
                activeProfileId = initialProfileId;
                routeMode = start.routeMode;
            }
            ++liveServices;
            ++liveGuards;
            selectedNode = start.nodeId;
            activeNode = start.routeMode == Mode::Direct ? 0 : start.nodeId;
            generation = binding.generation;
        } else {
            waitAt(SessionPause::beforeReadback, start.stop);
        }
        const auto node = probe();
        return {binding_, selectedNode.load(), activeNode.load(), target_.catalogRevision,
                target_.runtimeRevision, binding_ == binding, routeMode.load() == Mode::Direct || node != 0,
                held.load(), routeMode.load(), node ? 1u : 0u};
    }

    [[nodiscard]] sdk::application::Acquisition acquire(Binding binding,
                                                        std::stop_token stop) override {
        using sdk::application::Acquisition;
        ++acquisitions;
        waitAt(SessionPause::beforeWrite, stop);
        if (binding_ != binding || stop.stop_requested() || externalSetting.load() ||
            endpointReferenced.load())
            return Acquisition::Preserved;
        ++writes;
        held = true;
        waitAt(SessionPause::afterWrite, stop);
        if (stop.stop_requested())
            return Acquisition::RecoveryRequired;
        return Acquisition::Held;
    }

    [[nodiscard]] Return restore(Binding binding) override {
        ++restores;
        if (binding_ == binding && !uncertainReturn.load() && held.exchange(false) &&
            !externalSetting.load())
            ++writes;
        return observed(binding);
    }

    [[nodiscard]] Return inspectReturn(Binding binding) override {
        // 许可已签发但尚未移交。第三方重新引用端口，此后只能由第三方解除。
        ++returnChecks;
        if (reappearAtInspection.exchange(false))
            endpointReferenced = true;
        return observed(binding);
    }

    [[nodiscard]] bool
    stopAfterReturn(sdk::application::ReleasedLeasePermit permit) noexcept override {
        ++permitDeliveries;
        if (held.load() || endpointReferenced.load() || !permit.consume(binding_))
            return false;
        ++stops;
        --liveServices;
        controlPort = 0;
        httpPort = 0;
        members_.clear();
        loadedMembers = 0;
        loadedRevision = 0;
        loadedRuntime_ = 0;
        {
            std::lock_guard lock(routingMutex_);
            rules_.clear();
            activeProfileId = 0;
            routeMode = Mode::Rule;
        }
        reloadPending_ = false;
        readbackPending_ = false;
        activeNode = 0;
        selectedNode = 0;
        generation = 0;
        return true;
    }

    [[nodiscard]] bool guardStopped(sdk::application::ServiceStopped stopped) noexcept override {
        ++guardChecks;
        if (stopped.binding() != binding_ || activeNode.load() != 0 || guardAlive.load())
            return false;
        binding_ = {};
        target_ = {};
        --liveGuards;
        return true;
    }

private:
    // 控制对端独立逐行匹配，避免把 M19 的预测直接用作核验回执。
    static std::pair<std::uint32_t, std::string> observedRoute(const std::string& rules,
                                                               std::string_view host) {
        const auto lower = [](std::string text) {
            for (char& c : text)
                if (c >= 'A' && c <= 'Z')
                    c = static_cast<char>(c + ('a' - 'A'));
            return text;
        };
        const auto domain = lower(std::string{host});
        std::istringstream input{rules};
        std::string line;
        std::uint32_t index{};
        while (std::getline(input, line)) {
            ++index;
            if (line.ends_with('\r'))
                line.pop_back();
            std::istringstream fields{line};
            std::string kind, value, action;
            if (!std::getline(fields, kind, ',') || !std::getline(fields, value, ','))
                return {};
            if (kind == "MATCH")
                return {index, value};
            if (!std::getline(fields, action))
                return {};
            const auto target = lower(value);
            if (domain == target || (kind == "DOMAIN-SUFFIX" && domain.ends_with("." + target)))
                return {index, action};
        }
        return {};
    }

    void resumeNode(std::atomic_uint64_t& node) {
        {
            std::lock_guard lock(selectionMutex_);
            node = 0;
        }
        selectionReady_.notify_all();
    }

    bool waitForNode(std::uint64_t target, const std::atomic_uint64_t& blocked,
                     std::atomic_uint32_t& count, std::stop_token stop) {
        if (!target || target != blocked.load())
            return !stop.stop_requested();
        std::unique_lock lock(selectionMutex_);
        ++count;
        const bool ready = selectionReady_.wait_for(
            lock, stop, std::chrono::seconds(8), [&] { return blocked.load() != target; });
        --count;
        return ready && !stop.stop_requested();
    }

    [[nodiscard]] bool matches(const sdk::application::OnlineSelection& change) const noexcept {
        return change.generation && change.generation == generation.load() &&
               change.fromNodeId == activeNode.load() && change.toNodeId && held.load() &&
               !externalSetting.load();
    }

    [[nodiscard]] std::uint64_t probe() noexcept {
        if (routeMode.load() == Mode::Direct) {
            ++directRequests;
            return 0;
        }
        ++requests;
        const auto node = activeNode.load();
        return node == rejectedNode.load() ? 0 : node;
    }

    [[nodiscard]] Return observed(Binding binding) const noexcept {
        using sdk::application::EndpointReference;
        using sdk::application::ReturnState;
        if (binding_ != binding || uncertainReturn.load() || held.load())
            return {binding};
        if (endpointReferenced.load())
            return {binding, ReturnState::ExternalChange, EndpointReference::Present, true};
        return {binding, externalSetting.load() ? ReturnState::ExternalChange : ReturnState::Restored,
                EndpointReference::Absent, true};
    }

    Binding binding_{};
    mutable std::mutex routingMutex_;
    std::string rules_;
    Start target_{};
    std::vector<std::uint64_t> members_;
    std::uint64_t loadedRuntime_{};
    bool reloadPending_{};
    std::mutex selectionMutex_;
    std::condition_variable_any selectionReady_;
    std::atomic_bool readbackPending_{};
};
} // namespace nuclearboat::tests
