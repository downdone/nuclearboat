// U25 · 固定首开、构造失败和退出合并。无窗口、无实际 SDK 或适配器。
// 验证　CTest · desktop-lifecycle.unit-tests
#include "desktop-lifecycle.hpp"
#include "../../support/desktop-protocol-double.hpp"
#include "desktop-ports.hpp"
#include "desktop-startup.hpp"
#include "portable-maintenance.hpp"

#include <QTemporaryDir>
#include <QtTest/QTest>

#include <cstdlib>
#include <fstream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>
#include <variant>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using Task = DesktopLifecycle::Task;

class LifecycleTests final : public QObject {
    Q_OBJECT

    using Path = PortableMaintenance::Path;
    static bool writeText(const Path& path, const std::string& value) {
        std::ofstream out(path, std::ios::binary);
        out << value;
        out.close();
        return bool(out);
    }
    static std::string readText(const Path& path) {
        std::string value;
        std::ifstream in(path, std::ios::binary);
        std::getline(in, value);
        return value;
    }
    static bool preview(const Path& root, const std::string& version, bool data) {
        namespace fs = std::filesystem;
        return fs::create_directories(root / "runtime") &&
               writeText(root / "nuclearboat.exe", "launcher") &&
               writeText(root / "runtime/nuclearboat-preview.exe", version) &&
               writeText(root / "runtime/nuclearboat-proxy-guard.exe", "guard") &&
               writeText(root / "SHA256SUMS", version) &&
               (!data ||
                (fs::create_directory(root / "Data") && writeText(root / "Data/db", version)));
    }
    static bool verifyPreview(const Path& root) {
        return readText(root / "runtime/nuclearboat-preview.exe") == readText(root / "SHA256SUMS");
    }

private slots:
    void portableUpgradeAndRollbackKeepProgramAndDataTogether() {
        namespace fs = std::filesystem;
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const Path parent(temp.path().toStdWString());
        const auto installed = parent / L"便携 预览";
        const auto candidate = parent / "candidate";
        const auto backup = parent / L"便携 预览.rollback";
        QVERIFY(preview(installed, "old", true) && preview(candidate, "new", false));
        int inspections{}, migrations{};
        PortableMaintenance maintenance(
            installed,
            [&] {
                ++inspections;
                return LeaseProof::Safe;
            },
            verifyPreview);
        auto migrate = [&](const Path& data) {
            ++migrations;
            return data.filename() == "Data" && data != installed / "Data" &&
                   readText(data / "db") == "old" && writeText(data / "db", "new");
        };
        QVERIFY(maintenance.upgrade(candidate, migrate));
        QVERIFY(inspections == 2 && migrations == 1 && verifyPreview(installed) &&
                verifyPreview(backup));
        QVERIFY(readText(installed / "SHA256SUMS") == "new" &&
                readText(installed / "Data/db") == "new");
        QVERIFY(readText(backup / "SHA256SUMS") == "old" && readText(backup / "Data/db") == "old");
        QVERIFY(!fs::exists(candidate / "Data") && verifyPreview(candidate));
        QVERIFY(!maintenance.upgrade(candidate, migrate) && migrations == 1);
        QVERIFY(writeText(backup / "Data/preview.lock", "active"));
        QVERIFY(!maintenance.rollback() && !maintenance.uninstall());
        QVERIFY(fs::remove(backup / "Data/preview.lock"));
        // 包根未变但 Data 被替换时，不能恢复错误的数据，也不能误删替换进来的目录。
        fs::rename(backup / "Data", parent / "original");
        QVERIFY(fs::create_directory(backup / "Data"));
        QVERIFY(writeText(backup / "Data/db", "unrelated"));
        QVERIFY(!maintenance.rollback() && !maintenance.uninstall());
        QCOMPARE(readText(backup / "Data/db"), "unrelated");
        fs::rename(backup / "Data", parent / "unrelated");
        fs::rename(parent / "original", backup / "Data");
        inspections = 0;
        QVERIFY(maintenance.rollback() && inspections == 2);
        QVERIFY(!fs::exists(backup) && verifyPreview(installed) &&
                readText(installed / "SHA256SUMS") == "old" &&
                readText(installed / "Data/db") == "old");
        QVERIFY(!maintenance.rollback());
        QVERIFY(maintenance.upgrade(candidate, migrate));
        inspections = 0;
        QVERIFY(maintenance.uninstall() && inspections == 2);
        QVERIFY(!fs::exists(installed) && !fs::exists(backup) && verifyPreview(candidate));
    }

    void portableFailuresNeverMigrateLiveDataOrConsumeRecovery() {
        namespace fs = std::filesystem;
        for (int fault = 0; fault < 8; ++fault) {
            QTemporaryDir temp;
            QVERIFY(temp.isValid());
            const Path parent(temp.path().toStdWString());
            const auto installed = parent / "installed";
            const auto candidate = parent / "candidate";
            QVERIFY(preview(installed, "old", true) && preview(candidate, "new", false));
            int inspected{}, migrated{};
            auto inspect = [&] {
                ++inspected;
                if (fault == 0 || (fault == 1 && inspected == 2))
                    return LeaseProof::Unconfirmed;
                if (fault == 2 && inspected == 2)
                    return LeaseProof::Referenced;
                if (fault == 3 && inspected == 2)
                    writeText(installed / "Data/preview.lock", "busy");
                return LeaseProof::Safe;
            };
            PortableMaintenance maintenance(installed, inspect, verifyPreview);
            if (fault == 4)
                QVERIFY(writeText(installed / "Data/preview.lock", "busy"));
            QVERIFY(!maintenance.upgrade(candidate, [&](const Path& data) {
                ++migrated;
                writeText(data / "db", "changed");
                if (fault == 5)
                    throw std::runtime_error("Migration failed");
                if (fault == 6)
                    writeText(data.parent_path() / "SHA256SUMS", "corrupted");
                return fault != 7;
            }));
            QCOMPARE(migrated, fault == 0 || fault == 4 ? 0 : 1);
            QVERIFY(verifyPreview(installed) && readText(installed / "Data/db") == "old");
            QVERIFY(!fs::exists(parent / "installed.rollback") &&
                    !fs::exists(parent / "installed.upgrading"));
            QVERIFY(verifyPreview(candidate) && !fs::exists(candidate / "Data"));
            PortableMaintenance blocked(
                installed, [] { return LeaseProof::Referenced; }, verifyPreview);
            QVERIFY(!blocked.uninstall() && fs::exists(installed / "Data/db"));
        }
    }

    void portableMaintenanceRefusesAliasesUnknownFoldersAndUnrelatedBackups() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const Path parent(temp.path().toStdWString());
        const auto installed = parent / "installed";
        const auto candidate = parent / "candidate";
        auto safe = [] { return LeaseProof::Safe; };
        auto migrate = [](const Path&) { return true; };
        QVERIFY(preview(installed, "old", true) && preview(candidate, "new", false));
        PortableMaintenance maintenance(installed, safe, verifyPreview);
        QVERIFY(!PortableMaintenance(parent, safe, verifyPreview).uninstall());
        QVERIFY(
            !PortableMaintenance(candidate / ".." / "installed", safe, verifyPreview).uninstall());
        QVERIFY(!maintenance.upgrade(installed, migrate) && !maintenance.upgrade(parent, migrate));
        QVERIFY(!maintenance.upgrade(installed / "Data", migrate));
        QVERIFY(preview(parent / "installed.rollback", "unrelated", true));
        QVERIFY(!maintenance.rollback() && !maintenance.uninstall());
        QVERIFY(readText(installed / "Data/db") == "old" &&
                readText(parent / "installed.rollback/Data/db") == "unrelated");
    }

    void portableMaintenanceRejectsHardLinks() {
        namespace fs = std::filesystem;
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const Path parent(temp.path().toStdWString());
        const auto installed = parent / "installed";
        const auto candidate = parent / "candidate";
        QVERIFY(preview(installed, "old", true) && preview(candidate, "new", false));
        QVERIFY(writeText(parent / "external", "keep"));
        const auto link = installed / "Data/link";
        std::error_code error;
        fs::create_hard_link(parent / "external", link, error);
        if ((error == std::errc::permission_denied || error.value() == 5) &&
            !qEnvironmentVariableIsSet("NUCLEARBOAT_REQUIRE_HARDLINK"))
            QSKIP(
                "Hard link creation denied. Run U25 with NUCLEARBOAT_REQUIRE_HARDLINK=1 on NTFS.");
        QVERIFY(!error && fs::equivalent(parent / "external", link));
        QCOMPARE(fs::hard_link_count(link), 2u);
        PortableMaintenance maintenance(installed, [] { return LeaseProof::Safe; }, verifyPreview);
        QVERIFY(!maintenance.upgrade(candidate, [](const Path&) { return true; }));
        QVERIFY(!maintenance.uninstall());
        QVERIFY(fs::remove(link));
        QCOMPARE(readText(parent / "external"), "keep");
        QCOMPARE(readText(installed / "Data/db"), "old");
    }

    void networkBindingPrecedesTheWindowAndReleasesBeforeTheSdk() {
        for (const bool failWindow : {false, true}) {
            foundation::DiagnosticBuffer log(1);
            DesktopInitialization startup(log);
            std::weak_ptr<int> alive;
            bool attached{}, seen{}, released{}, loop{};
            struct Window {
                void show() {}
            };
            const auto status = runDesktopHost(
                startup, {}, [] { return tests::DesktopProtocolDouble{}; },
                [&](DesktopPorts, DesktopLifecycle::Dispatch) {
                    seen = attached && !alive.expired();
                    if (failWindow)
                        throw std::runtime_error("window unavailable");
                    return Window{};
                },
                [&] {
                    loop = attached && !released;
                    return EXIT_SUCCESS;
                },
                [&](tests::DesktopProtocolDouble& control) {
                    auto token = std::make_shared<int>(0);
                    alive = token;
                    control.beginDesktopShutdown = [token](Task) { ++*token; };
                    attached = true;
                    return contract::Subscription{[&] { released = !alive.expired(); }};
                });
            QVERIFY(seen && released && alive.expired() && loop != failWindow);
            QCOMPARE(status, failWindow ? EXIT_FAILURE : EXIT_SUCCESS);
        }
    }

    void noBootstrapFactoriesRunWithoutLockAndCleanInspection() {
        struct Lock {
            bool owned;
            bool occupied;
            explicit operator bool() const { return owned; }
            bool busy() const { return occupied; }
        };
        for (auto cause : {StartupBlock::AlreadyRunning, StartupBlock::LockUnavailable,
                           StartupBlock::RecoveryRequired}) {
            int inspected = 0, factories = 0;
            std::optional<StartupBlock> reason;
            auto status = runAfterLeaseInspection(
                [&] {
                    return Lock{cause == StartupBlock::RecoveryRequired,
                                cause == StartupBlock::AlreadyRunning};
                },
                [&](const Lock&) {
                    ++inspected;
                    return false;
                },
                [&] {
                    ++factories;
                    return EXIT_SUCCESS;
                },
                [&](StartupBlock blocked) {
                    reason = blocked;
                    return EXIT_FAILURE;
                });
            QCOMPARE(status, EXIT_FAILURE);
            QVERIFY(reason == cause);
            QCOMPARE(inspected, cause == StartupBlock::RecoveryRequired ? 1 : 0);
            QCOMPARE(factories, 0);
        }
    }

    void firstLaunch_readsAnEmptyDisconnectedSnapshotBeforeOneShutdown() {
        tests::DesktopProtocolDouble control;
        control.useFirstLaunchSnapshot();
        auto ports = DesktopPorts::bind({}, control, control, control);
        QVERIFY(ports);
        foundation::DiagnosticBuffer log(1);
        std::optional<contract::DesktopSnapshot> snapshot;
        int shutdowns = 0;
        int releases = 0;
        DesktopLifecycle host(
            log,
            [&](Task ready) {
                ++shutdowns;
                ready();
            },
            [&](Task callback) { control.queue.push_back(std::move(callback)); },
            [&] { ++releases; });
        auto request = ports->queries.runQuery(
            contract::GetDesktopSnapshot{contract::QueryId{1}}, [&](contract::SnapshotReply value) {
                snapshot = std::get<contract::DesktopSnapshot>(std::move(value.result));
            });
        QVERIFY(!snapshot);
        control.drain();
        QVERIFY(snapshot && snapshot->catalogAvailable && snapshot->nodeGroups.empty());
        QVERIFY(!snapshot->selectedNodeId && !snapshot->activeNodeId &&
                !snapshot->runtimeGeneration);
        QVERIFY(snapshot->connectionState == contract::ConnectionState::off);
        QVERIFY(!snapshot->connectionEnabled &&
                snapshot->proxyLeaseState == contract::ProxyLeaseState::none);
        const auto close = [&] { host.requestShutdown(); };
        close();
        close();
        QCOMPARE(shutdowns, 1);
        QCOMPARE(releases, 0);
        control.drain();
        close();
        QCOMPARE(shutdowns, 1);
        QCOMPARE(releases, 1);
        QCOMPARE(control.writes, 0);
        QVERIFY(!log.take());
    }

    void openControl_failureSkipsWindowAndLoopAndReleasesOnlyTheAcquiredHandle() {
        foundation::DiagnosticBuffer log(1);
        DesktopInitialization startup(log);
        int releases = 0, windows = 0, loops = 0;
        struct Window {
            void show() {}
        };
        auto result = runDesktopHost(
            startup, {},
            [&]() -> tests::DesktopProtocolDouble {
                contract::Subscription acquired([&] { ++releases; });
                throw std::runtime_error("private startup detail");
            },
            [&](DesktopPorts, DesktopLifecycle::Dispatch) {
                ++windows;
                return Window{};
            },
            [&] { return ++loops; });
        QCOMPARE(result, EXIT_FAILURE);
        QCOMPARE(releases, 1);
        QCOMPARE(windows, 0);
        QCOMPARE(loops, 0);
        const auto event = log.take();
        QVERIFY(event && event->failure.stage == foundation::FailureStage::Startup);
        QVERIFY(!log.take());
    }

    void waitsForDecisionAndDelivery() {
        Task notify;
        Task queued;
        int issued = 0;
        int released = 0;
        foundation::DiagnosticBuffer log(1);
        DesktopLifecycle host(
            log,
            [&](Task ready) {
                ++issued;
                notify = ready;
            },
            [&](Task task) { queued = task; }, [&] { ++released; });
        host.requestShutdown();
        host.requestShutdown();
        QCOMPARE(issued, 1);
        notify();
        QCOMPARE(released, 0);
        queued();
        queued();
        host.requestShutdown();
        QCOMPARE(released, 1);
        QCOMPARE(issued, 1);
    }
};

QTEST_APPLESS_MAIN(LifecycleTests)
#include "desktop-lifecycle.unit-tests.moc"
