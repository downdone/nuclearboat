// B06-1 至 B06-3 · 对照删除与刷新、授权与停止后失效、预测与已确认的运行计划。
// CTest 使用受控观察值，不启动外部进程或访问系统设置。
#include "catalog-changes.hpp"
#include "connection-session.hpp"
#include "fallback-selection.hpp"
#include "offline-catalog.hpp"

#include <QtTest/QTest>

#include <chrono>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

using namespace nuclearboat::sdk::application;
using namespace nuclearboat::sdk::domain;

class ApplicationDomainTests : public QObject {
    Q_OBJECT
    struct Store final : LocalCatalogStore {
        LocalCatalog data;
        int writes{};
        std::optional<LocalCatalog> readCatalog() override { return data; }
        CommitState saveCatalog(const CatalogWrite&, const LocalCatalog&) override {
            ++writes;
            return CommitState::NotCommitted;
        }
        std::optional<CommitReceipt> inspectCommit(std::string_view) const override { return {}; }
    };

private slots:
    void predictionAndPreparedRulesUseTheSameConfirmedVersion() {
        auto store = std::make_unique<Store>();
        auto& memory = *store;
        memory.data = {
            {3, 2},
            {{2, "one.invalid", 80, "A"}},
            2,
            {{3, "Work.conf", "DOMAIN,blocked.office.example,REJECT\nMATCH,PROXY", 123}}};
        memory.data.activeProfileId = 3;
        memory.data.routeMode = ControlMode::Direct;
        OfflineCatalog catalog(std::move(store));
        QVERIFY(std::holds_alternative<OfflineSnapshot>(catalog.load()));
        const auto plan = std::get<ManagedRoutePlan>(catalog.prepareRouting({3, 2}, 1));
        const CatalogVersions bound{plan.catalogRevision, plan.runtimeRevision};
        constexpr auto target = "https://blocked.office.example:443/path";
        // 存储替身交付新版本前，已加载计划及其预测保持一致。
        memory.data.activeProfileId = 1;
        memory.data.versions.runtimeRevision = 3;
        const auto hit = std::get<LocalRoutePrediction>(
            catalog.predictDomainRoute(plan.activeProfileId, bound, target));
        const auto rule = evaluateProfile(plan.routingRules, hit.host);
        QVERIFY(rule && rule->line == hit.ruleLine && rule->action == RuleAction::reject);
        QVERIFY(hit.mode == plan.routeMode && hit.matched == LocalRouteAction::reject &&
                hit.effective == LocalRouteAction::direct);
        QVERIFY(std::holds_alternative<OfflineSnapshot>(catalog.load()));
        using nuclearboat::foundation::ErrorCode;
        QCOMPARE(std::get<ErrorCode>(catalog.predictDomainRoute(3, bound, target)),
                 ErrorCode::StaleRuntime);
        const auto current =
            std::get<LocalRoutePrediction>(catalog.predictDomainRoute(1, {3, 3}, target));
        QVERIFY(current.matched == LocalRouteAction::proxy &&
                current.effective == LocalRouteAction::direct);
        const auto unknown = std::get<LocalRoutePrediction>(
            catalog.predictDomainRoute(1, {3, 3}, "http://127.0.0.1"));
        QVERIFY(!unknown.ruleLine && unknown.host.empty() &&
                unknown.matched == LocalRouteAction::unknown &&
                unknown.effective == LocalRouteAction::unknown);
        QCOMPARE(memory.writes, 0);
    }

    void ruleVersionIsPinnedToThePreparedResult() {
        auto store = std::make_unique<Store>();
        store->data = {{7, 9}, {{5, "::1", 80, "local"}}, 5};
        OfflineCatalog catalog(std::move(store));
        QVERIFY(std::holds_alternative<OfflineSnapshot>(catalog.load()));
        auto loaded = catalog.routing();
        auto current = catalog.prepareRouting({7, 9}, loaded.revision);
        ++loaded.revision;
        QVERIFY(!builtinFinalRoute(loaded, loaded.revision));
        auto stale = catalog.prepareRouting({7, 9}, loaded.revision);
        QVERIFY(std::holds_alternative<nuclearboat::foundation::ErrorCode>(stale));
        auto* plan = std::get_if<ManagedRoutePlan>(&current);
        QVERIFY(plan && plan->builtinRevision == 1 && plan->selectedId == 5 &&
                plan->members.front().host == "::1");
    }

    void refreshAndDeletionHaveDifferentPreconditions() {
        const std::vector<NodeId> original{{"chosen"}, {"active"}};
        const std::vector<NodeId> candidate{{"chosen"}};
        CatalogChange change{
            CatalogAction::Refresh, true, original, candidate, original[0], original[1]};
        auto requirement = [&] {
            const auto result = prepareCatalogChange({1, 2}, {1, 2}, change);
            return std::get<CatalogDifference>(result).requirement;
        };
        QCOMPARE(requirement(), ChangeRequirement::Conflict);
        change.action = CatalogAction::Delete;
        QCOMPARE(requirement(), ChangeRequirement::DisconnectFirst);
        change.action = CatalogAction::Clear;
        change.candidate = {};
        QCOMPARE(requirement(), ChangeRequirement::DisconnectFirst);
        QCOMPARE(original.size(), 2u);
    }

    void fallbackValidityFollowsTheWinningSampleThroughTheInclusiveDeadline() {
        using namespace std::chrono;
        using Time = steady_clock::time_point;
        struct Monitor final : NetworkStatusMonitor {
            std::optional<NetworkSample> latest() const noexcept override {
                return NetworkSample{NetworkState::Online, 1};
            }
        };
        const FallbackScope scope{12, 5, 2, 2, true, {}, {{1, 2}, {1, 3}, {1, 4}}};
        const auto base = Time{} + 1s + 250us;
        auto now = base;
        auto gap = duration_cast<steady_clock::duration>(10ms);
        int measurements{};
        ActiveExitCheck check;
        check.monitor = std::make_shared<Monitor>();
        check.inspect = [] { return ActiveExitFacts{12, 2, true, true}; };
        check.now = [&] { return now; };
        check.fallbackTargetId = 8;
        check.fallbackMaxAge = 10ms;
        check.fallbackProbe.execute = [&](const ProbeTask& task, std::stop_token) {
            ++measurements;
            if (task.target.nodeId == 4)
                now += gap;
            if (measurements == 3)
                return LatencyResult{task.identity, LatencyStatus::Failed, {}};
            return LatencyResult{task.identity, LatencyStatus::Success,
                                 task.target.nodeId == 3 ? 1u : 2u};
        };
        Time validThrough;
        QVERIFY(verifiedFallbackCandidate(scope, check, {}, &validThrough) == 3);
        QCOMPARE(measurements, 2);
        QVERIFY(validThrough == base + 10ms && validThrough == now);

        // 刚过一个时钟刻度即需补测，首选补测失败时只能交付另一份证据的截止时间。
        gap += steady_clock::duration{1};
        measurements = 0;
        QVERIFY(verifiedFallbackCandidate(scope, check, {}, &validThrough) == 4);
        QCOMPARE(measurements, 3);
        QVERIFY(validThrough == now + 10ms);

        check.fallbackMaxAge = milliseconds::max();
        measurements = 0;
        QVERIFY(verifiedFallbackCandidate(scope, check, {}, &validThrough) == 3);
        QVERIFY(validThrough == Time::max());
        std::stop_source cancelled;
        cancelled.request_stop();
        QVERIFY(!verifiedFallbackCandidate(scope, check, cancelled.get_token(), &validThrough));
        QVERIFY(validThrough == Time::min());
    }

    void manualTestAndStopCannotAuthorizeFallback() {
        ConnectionSession session;
        const std::vector<NodeId> candidates{{"a"}};
        FallbackPolicy policy{true, "home", 1, 4, 100, 20};
        std::vector<FallbackSample> samples{
            {candidates[0], "home", 1, 4, 95, SamplePurpose::Manual, 20}};
        const auto assess = [&](NetworkState state) {
            return session.assessFallback(state, policy, candidates, samples);
        };
        QVERIFY(!assess(NetworkState::Online));
        samples[0].purpose = SamplePurpose::VerifiedFallback;
        QVERIFY(!assess(NetworkState::Unknown));
        QVERIFY(assess(NetworkState::Online) == candidates[0]);
        QVERIFY(session.stopSession());
        QVERIFY(!assess(NetworkState::Online));
    }
};

QTEST_APPLESS_MAIN(ApplicationDomainTests)
#include "B06-sdk-application-to-sdk-domain.integration-tests.moc"
