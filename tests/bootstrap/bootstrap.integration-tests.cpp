// I10 · 替身装配沿用离线入口顺序。中断只释放已取得的依赖，旧通知不释放新宿主。
// 验证　CTest · bootstrap.integration-tests
#include "../support/desktop-protocol-double.hpp"
#include "desktop-lifecycle.hpp"
#include "desktop-ports.hpp"
#include "desktop-startup.hpp"

#include <QStringList>
#include <QtTest/QTest>

#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <utility>
#include <variant>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using Task = DesktopLifecycle::Task;

class HostRecreationTests final : public QObject {
    Q_OBJECT

private slots:
    void acquisitionAndInspectionPrecedeStorageEvenIfCreationThrows() {
        QStringList trace;
        struct Lock {
            QStringList& trace;
            explicit operator bool() const { return true; }
            bool busy() const { return false; }
            ~Lock() { trace << "unlock"; }
        };
        struct Storage {
            QStringList& trace;
            ~Storage() { trace << "release storage"; }
        };
        bool failed = false;
        try {
            (void)runAfterLeaseInspection(
                [&] {
                    trace << "lock";
                    return Lock{trace};
                },
                [&](const Lock&) {
                    trace << "inspect";
                    return true;
                },
                [&]() -> int {
                    trace << "open";
                    Storage storage{trace};
                    trace << "migrate";
                    throw std::runtime_error("migration");
                },
                [&](StartupBlock) {
                    trace << "blocked";
                    return EXIT_FAILURE;
                });
        } catch (const std::runtime_error&) {
            failed = true;
        }
        QVERIFY(failed);
        QCOMPARE(trace,
                 (QStringList{"lock", "inspect", "open", "migrate", "release storage", "unlock"}));
    }

    void bindWindow_failureReleasesCallbacksBeforeTheControlProvider() {
        foundation::DiagnosticBuffer log(1);
        DesktopInitialization startup(log);
        QStringList trace;
        struct Window {
            void show() { QFAIL("failed window must not be shown"); }
        };
        auto result = runDesktopHost(
            startup, {},
            [&] {
                tests::DesktopProtocolDouble control;
                control.useFirstLaunchSnapshot();
                trace.append("control");
                // 只有端口提供者持有该登记。销毁时记录窗口借用回调已先释放。
                auto registration =
                    std::make_shared<contract::Subscription>([&] { trace.append("-control"); });
                control.beginDesktopShutdown = [registration](Task) {
                    QFAIL("unexpected shutdown");
                };
                return control;
            },
            [&](DesktopPorts ports, DesktopLifecycle::Dispatch) -> Window {
                trace.append("window");
                contract::Subscription window([&] { trace.append("-window"); });
                trace.append("callback");
                auto callback =
                    std::make_shared<contract::Subscription>([&] { trace.append("-callback"); });
                auto query = ports.queries.runQuery(
                    contract::GetDesktopSnapshot{contract::QueryId{1}},
                    [callback](contract::SnapshotReply) { QFAIL("unexpected reply"); });
                callback.reset();
                // 模拟后续窗口依赖构造失败。撤销未交付查询必须先释放捕获的回调。
                throw std::runtime_error("fixture interrupted");
            },
            [&] {
                trace.append("loop");
                return EXIT_SUCCESS;
            });
        QCOMPARE(result, EXIT_FAILURE);
        QCOMPARE(trace, QStringList(
                            {"control", "window", "callback", "-callback", "-window", "-control"}));
        const auto error = log.take();
        QVERIFY(error && error->failure.stage == foundation::FailureStage::Startup);
        QVERIFY(!log.take());
    }

    void firstLaunch_usesOnlyNarrowPortsAndClosesAfterDelivery() {
        foundation::DiagnosticBuffer log(1);
        DesktopInitialization startup(log);
        int opened = 0, snapshots = 0, shutdowns = 0, released = 0;
        Task delivery;
        struct Window {
            DesktopLifecycle lifecycle;
            contract::QueryHandle request;
            void show() {
                lifecycle.requestShutdown();
                lifecycle.requestShutdown();
            }
        };
        // 队列只在首开替身作用域内使用。窗口仅得到公开端口和合并关闭所需的回调。
        auto result = runDesktopHost(
            startup, {},
            [&] {
                ++opened;
                tests::DesktopProtocolDouble control;
                control.useFirstLaunchSnapshot();
                control.beginDesktopShutdown = [&](Task ready) {
                    ++shutdowns;
                    ready();
                };
                return control;
            },
            [&](DesktopPorts ports, DesktopLifecycle::Dispatch begin) {
                return Window{
                    DesktopLifecycle(
                        log, std::move(begin), [&](Task value) { delivery = std::move(value); },
                        [&] { ++released; }),
                    ports.queries.runQuery(
                        contract::GetDesktopSnapshot{contract::QueryId{1}},
                        [&](contract::SnapshotReply value) {
                            if (std::holds_alternative<contract::DesktopSnapshot>(value.result))
                                ++snapshots;
                        })};
            },
            [&] {
                if (!delivery || released != 0) {
                    return EXIT_FAILURE;
                }
                delivery();
                return EXIT_SUCCESS;
            });
        QCOMPARE(result, EXIT_SUCCESS);
        QCOMPARE(opened, 1);
        QCOMPARE(snapshots, 0);
        QCOMPARE(shutdowns, 1);
        QCOMPARE(released, 1);
        QVERIFY(!log.take());
    }

    void staleRound() {
        foundation::DiagnosticBuffer log(1);
        Task delayed;
        int released = 0;
        auto begin = [](Task ready) { ready(); };
        auto post = [&](Task task) { delayed = task; };
        auto release = [&] { ++released; };
        {
            DesktopLifecycle first(log, begin, post, release);
            first.requestShutdown();
        }
        DesktopLifecycle second(log, begin, post, release);
        delayed();
        QCOMPARE(released, 0);
        second.requestShutdown();
        delayed();
        QCOMPARE(released, 1);
    }
};

QTEST_APPLESS_MAIN(HostRecreationTests)
#include "bootstrap.integration-tests.moc"
