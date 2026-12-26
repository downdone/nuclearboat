// D02.1 · 启动锁定的本地副本。独立临时目录与空租约，不创建系统代理或流量监听。
// 验证　CTest managed_core_inspection。只报告资源计数和耗时，不暴露子进程输出。
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "core-inspection.hpp"
#include "isolated-core.hpp"
#include "startup-lease-inspection.hpp"

#include <QTemporaryDir>
#include <QtTest/QTest>

#include <filesystem>

using namespace nuclearboat::sdk::application;
using namespace nuclearboat::sdk::adapters;

class ManagedInspectionTests final : public QObject {
    Q_OBJECT
private slots:
    void pinnedVersionAndRestrictedCandidateShareNoParentOverrides() {
        QTemporaryDir state, work;
        QVERIFY(state.isValid() && work.isValid());
        const auto root = std::filesystem::path(state.path().toStdWString());
        const auto run = std::filesystem::path(work.path().toStdWString()) / L"核查 01";
        QVERIFY(std::filesystem::create_directory(run));
        // 这些环境项仅设置在本测试进程中，子进程没有继承它们的权限。
        qputenv("CLASH_CONFIG_FILE", "must-not-load.yaml");
        qputenv("CLASH_CONFIG_STRING", "not-a-config");
        qputenv("CLASH_HOME_DIR", "untrusted");
        qputenv("HTTP_PROXY", "http://127.0.0.1:1");
        qputenv("HTTPS_PROXY", "http://127.0.0.1:1");
        qputenv("ALL_PROXY", "http://127.0.0.1:1");
        qputenv("NODE_OPTIONS", "--not-allowed");
        DWORD before{}, after{};
        int checks = 0;
        StartupLeaseInspection lease(root);
        QVERIFY(lease);
        for (int round = 0; round < 2; ++round) {
            const auto home = run / std::to_wstring(round);
            QVERIFY(std::filesystem::create_directory(home));
            if (round)
                QVERIFY(GetProcessHandleCount(GetCurrentProcess(), &before));
            {
                IsolatedCore core(home);
                CoreInspection inspection(core, lease);
                auto result = inspection.run();
                const auto metrics = core.metrics();
                qInfo() << "create" << metrics.created << "in-job" << metrics.inJob << "collected"
                        << metrics.reclaimed << "ms version/preflight/start/reclaim"
                        << metrics.versionMs << metrics.preflightMs << metrics.startupMs
                        << metrics.reclaimMs << "result" << static_cast<int>(result) << "table"
                        << metrics.endpointTable << "error" << metrics.queryError << "owned"
                        << metrics.ownEndpoint << "parsed" << metrics.parsedConfiguration;
                QVERIFY(result == InspectionResult::Passed);
                QVERIFY(!core.active() && inspection.release());
                QCOMPARE(metrics.created, 3u);
                QCOMPARE(metrics.inJob, 3u);
                QCOMPARE(metrics.reclaimed, 3u);
                QCOMPARE(metrics.inheritedHandles, 3u);
                QVERIFY(metrics.standardInputClosed && metrics.environmentRestricted);
                QVERIFY(!std::filesystem::exists(home / L"config.yaml"));
                ++checks;
            }
            if (round) {
                QVERIFY(GetProcessHandleCount(GetCurrentProcess(), &after));
                qInfo() << "process handles before/after" << before << after;
                QVERIFY(after <= before);
            }
        }
        QCOMPARE(checks, 2);
        QVERIFY(!std::filesystem::exists(root / L"catalog.sqlite3"));
        QVERIFY(!std::filesystem::exists(root / L"proxy-lease.record"));
    }
    void unresolvedReleaseHoldsJobAcrossRequestDestruction() {
        QTemporaryDir work, state;
        QVERIFY(work.isValid() && state.isValid());
        IsolatedCore core(std::filesystem::path(work.path().toStdWString()));
        StartupLeaseInspection lease(std::filesystem::path(state.path().toStdWString()));
        QVERIFY(lease);
        struct Gate final : SystemProxyLease {
            explicit Gate(const SystemProxyLease& source) : owner(source) {}
            const SystemProxyLease& owner;
            mutable unsigned reads{};
            LeaseFacts inspectLease() const noexcept override {
                // 第三次创建后的第二次复核收到未决状态，不能转交停机许可。
                return ++reads >= 5 ? LeaseFacts{} : owner.inspectLease();
            }
        } gate(lease);
        {
            CoreInspection request(core, gate);
            QCOMPARE(request.run(), InspectionResult::PendingRecovery);
            QVERIFY(!request.release());
        }
        const auto held = core.active();
        QVERIFY(held && held->purpose == InspectionPurpose::IsolatedStartup);
        QCOMPARE(core.metrics().created, 3u);
        QCOMPARE(core.metrics().reclaimed, 2u);
        CoreInspection retry(core, lease);
        QCOMPARE(retry.run(), InspectionResult::PendingRecovery);
        QVERIFY(core.active() == held);
        QVERIFY(retry.release());
        QVERIFY(!core.active() && retry.release());
        QCOMPARE(core.metrics().reclaimed, 3u);
    }

    // 最后一项只约束本测试进程。外层 Job 不设置关闭即终止，关闭不会影响测试宿主或用户进程。
    void restrictiveOuterJobCannotCauseAnUnmanagedRetry() {
        QTemporaryDir work;
        QVERIFY(work.isValid());
        IsolatedCore core(std::filesystem::path(work.path().toStdWString()));
        const auto outer = CreateJobObjectW(nullptr, nullptr);
        QVERIFY(outer);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
        limits.BasicLimitInformation.ActiveProcessLimit = 1;
        const auto assigned = SetInformationJobObject(outer, JobObjectExtendedLimitInformation,
                                                      &limits, sizeof(limits)) &&
                              AssignProcessToJobObject(outer, GetCurrentProcess());
        CloseHandle(outer);
        QVERIFY(assigned);
        QCOMPARE(core.inspect(InspectionPurpose::Version), InspectionResult::CreationFailed);
        QVERIFY(!core.active());
        QCOMPARE(core.metrics().created, 0u);
        QCOMPARE(core.inspect(InspectionPurpose::Version), InspectionResult::WrongOrder);
    }
};
QTEST_APPLESS_MAIN(ManagedInspectionTests)
#include "managed-core-inspection.e2e-tests.moc"
