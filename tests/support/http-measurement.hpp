// B07-7 · 在核实监听归属后的受控窗口内，由 SDK 的测量工作者访问已载入成员。
// 验证　managed-forwarding.e2e-tests。SDK 读取实际回环计划的受保护成员，测试线程等待。
#pragma once

#include "session-commands.hpp"
#include "ports/managed-route-plan.hpp"
#include <memory>
#include <thread>

namespace nuclearboat::tests {
inline bool runHttpBatch(const sdk::application::ProbeService::Executor& probe,
                         const sdk::application::ManagedRoutePlan& plan) {
    using namespace sdk::application;
    using namespace contract;
    using namespace std::chrono_literals;
    if (plan.members.size() != 1 || plan.members.front().id != plan.selectedId ||
        plan.members.front().vless)
        return false;
    // 复用本代计划自身的地址、端口和密文，避免恰好同 ID 的另一份目录让断言通过。
    struct LoadedMemberStore final : LocalCatalogStore {
        LocalCatalog directory;
        std::optional<LocalCatalog> readCatalog() override { return directory; }
        CommitState saveCatalog(const CatalogWrite&, const LocalCatalog&) override {
            return CommitState::NotCommitted;
        }
        std::optional<CommitReceipt> inspectCommit(std::string_view) const override { return {}; }
    };
    const auto& member = plan.members.front();
    auto store = std::make_unique<LoadedMemberStore>();
    store->directory = {
        {plan.catalogRevision, plan.runtimeRevision},
        {{member.id, member.host, member.port, "fixture", false, member.authentication}},
        plan.selectedId};
    auto catalog = std::make_unique<OfflineCatalog>(std::move(store));
    DesktopRequests requests([] { return true; }, std::move(catalog), {}, {},
                             {ProbeMethod::Http, ProbeExecutors{.http = probe}, 3s});
    const auto before = session::snapshot(requests);
    const auto instance = before.sdkInstanceId;
    const TestNodeLatency test{
        {NodeId{member.id}}, BatchId{7}, CatalogRevision{plan.catalogRevision}};
    if (!before.measurementAvailable || before.catalogRevision != test.catalogRevision ||
        before.selectedNodeId != NodeId{plan.selectedId} ||
        !session::submit(requests, {instance, RequestId{7}, test}).accepted())
        return false;
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (std::chrono::steady_clock::now() < deadline) {
        const auto result = session::result(requests, instance, 7);
        if (result.status == RequestStatus::pending) {
            std::this_thread::sleep_for(10ms);
            continue;
        }
        if (result.status != RequestStatus::succeeded || result.batchId != test.batchId ||
            result.targetNodeIds != test.nodeIds || !result.validTerminal())
            return false;
        const auto after = session::snapshot(requests);
        if (after.nodeGroups.size() != 1 || after.nodeGroups[0].nodes.size() != 1)
            return false;
        const auto& node = after.nodeGroups[0].nodes[0];
        return node.nodeId == NodeId{member.id} && node.latencyMilliseconds.value_or(0) > 0 &&
               !node.measurementFailure && result.eventSequence == after.eventSequence &&
               after.pendingRequestIds.empty() && before.catalogRevision == after.catalogRevision &&
               before.runtimeRevision == after.runtimeRevision &&
               before.selectedNodeId == after.selectedNodeId && !after.activeNodeId &&
               !after.connectionEnabled && after.proxyLeaseState == before.proxyLeaseState;
    }
    return false;
}
} // namespace nuclearboat::tests
