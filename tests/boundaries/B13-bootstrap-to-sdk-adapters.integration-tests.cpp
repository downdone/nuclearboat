// B13 · 宿主装配独立守护、探测和限用途文件授权。未确认的归还不能因窗口关闭放行。
// 验证　CTest · B13-bootstrap-to-sdk-adapters.integration-tests
#include "https-import-reader.hpp"
#include "../support/lease-environment.hpp"
#include "desktop-lifecycle.hpp"
#include "desktop-network.hpp"
#include "desktop-startup.hpp"
#include "endpoint-probe.hpp"
#include "guard-watch.hpp"
#include "import-file-grants.hpp"
#include "isolated-core.hpp"
#include "network-observation.hpp"
#include "ports/import-source-port.hpp"
#include "proxy-guard.hpp"

#include <QProcess>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <filesystem>
#include <fstream>
#include <memory>
#include <stop_token>
#include <string>
#include <utility>
#include <variant>
#include <vector>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using Task = DesktopLifecycle::Task;

class HostRecoveryTests final : public QObject {
    Q_OBJECT

private slots:
    void desktopForwardsOneObservationToTheCurrentBindingOnly() {
        using namespace sdk::application;
        using sdk::adapters::NetworkObservation;
        NetworkObservation::Receive sample;
        std::vector<NetworkSample> first, second;
        int attached{}, detached{};
        {
            DesktopNetwork network([&](NetworkObservation::Receive publish) {
                ++attached;
                sample = std::move(publish);
                sample({NetworkState::Unknown, 1});
                return [&] { ++detached; };
            });
            sample({NetworkState::Offline, 2});
            auto prior = network.bind([&](NetworkSample value) { first.push_back(value); });
            QVERIFY(first.size() == 1 && first.front().state == NetworkState::Offline &&
                    first.front().observedAtMs == 2);
            sample({NetworkState::Offline, 4});
            sample({NetworkState::Online, 3});
            QVERIFY(first.size() == 1 && network.monitor().latest()->observedAtMs == 4);
            auto current = network.bind([&](NetworkSample value) { second.push_back(value); });
            prior.release();
            sample({NetworkState::Online, 5});
            QVERIFY(attached == 1 && !detached && first.size() == 1 && second.size() == 2 &&
                    second.front().observedAtMs == 4 &&
                    second.back().state == NetworkState::Online);
            current.release();
            sample({NetworkState::Offline, 6});
            QVERIFY(second.size() == 2 &&
                    network.monitor().latest()->state == NetworkState::Offline);
        }
        sample({NetworkState::Online, 7});
        QVERIFY(detached == 1 && first.size() == 1 && second.size() == 2);
    }

    void remoteImportOwnsNoCoreSessionOrFileGrant() {
        using namespace sdk::application;
        const std::shared_ptr<RemoteSourceReader> source =
            std::make_shared<sdk::adapters::HttpsImportReader>();
        std::stop_source cancelled;
        cancelled.request_stop();
        QCOMPARE(source->readRemote({"https://source.invalid/"}, cancelled.get_token()),
                 RemoteReadResult(RemoteReadFailure::Cancelled));
        QCOMPARE(source->readRemote({"http://source.invalid/"}, {}),
                 RemoteReadResult(RemoteReadFailure::InvalidInput));
    }

    void profileReadReturnsOnlyTheSelectedFilenameAndRulesOnce() {
        using namespace sdk::application;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const std::filesystem::path path = dir.filePath(QStringLiteral("出差.conf")).toStdWString();
        const std::string text = "DOMAIN,private.invalid,DIRECT\nMATCH,PROXY\n";
        QVERIFY(std::ofstream(path, std::ios::binary) << text);
        auto files = std::make_shared<sdk::adapters::SelectedImportFiles>();
        ImportFileGrants grants(files);
        const contract::SdkInstanceId instance{41};
        const auto grant = grants.grant(path, instance, true);
        QVERIFY(grant);
        const AuthorizedFileRead request{{grant->value}, instance.value,
                                         ImportFilePurpose::RoutingProfile};
        const ProfileFileResult denied = ReadFailure::Unauthorized;
        QVERIFY(readImportProfileFile(*files, {request.token, 42, request.purpose}, {}) == denied);
        QVERIFY(readImportFile(*files, {request.token, instance.value, ImportFilePurpose::NodeList},
                               {}) == SourceContent{ReadFailure::Unauthorized});
        const ProfileFileResult expected = ProfileFileContent{"出差.conf", text};
        QVERIFY(readImportProfileFile(*files, request, {}) == expected);
        QVERIFY(readImportProfileFile(*files, request, {}) == denied);
        QVERIFY(readImportFile(*files, request, {}) == SourceContent{ReadFailure::Unauthorized});

        const auto cancelled = grants.grant(path, instance, true);
        QVERIFY(cancelled);
        const AuthorizedFileRead second{{cancelled->value}, instance.value, request.purpose};
        std::stop_source stop;
        stop.request_stop();
        QVERIFY(readImportProfileFile(*files, second, stop.get_token()) ==
                ProfileFileResult{ReadFailure::Cancelled});
        QVERIFY(readImportProfileFile(*files, second, {}) == denied);
        QVERIFY(std::filesystem::remove(path));
    }

    void hostBindsEachSelectionToOnePurposeAndRevokesOnlyItsOwnGrant() {
        using namespace sdk::application;
        using Purpose = ImportFilePurpose;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const std::filesystem::path path = dir.filePath("selected.bin").toStdWString();
        QVERIFY(std::ofstream(path, std::ios::binary) << "fixture");
        const contract::SdkInstanceId instance{41};
        auto files = std::make_shared<sdk::adapters::SelectedImportFiles>();
        ImportFileGrants grants(files);
        LocalFileReader& reader = *files;
        QVERIFY(!grants.grant({}, instance, false));
        QVERIFY(!grants.grant(path, {}, true));
        QVERIFY(!ImportFileGrants(nullptr).grant(path, instance, false));
        const auto list = grants.grant(path, instance, false);
        const auto profile = grants.grant(path, instance, true);
        QVERIFY(list && list->valid() && profile && profile->valid() && list != profile);
        const AuthorizedFileRead nodes{{list->value}, instance.value, Purpose::NodeList};
        const AuthorizedFileRead rules{{profile->value}, instance.value, Purpose::RoutingProfile};
        const SourceContent denied = ReadFailure::Unauthorized;
        const SourceContent bytes = std::string{"fixture"};
        QVERIFY(readImportFile(reader, {nodes.token, 42, nodes.purpose}, {}) == denied);
        QVERIFY(readImportFile(reader, {rules.token, instance.value, nodes.purpose}, {}) == denied);
        QVERIFY(readImportFile(reader, nodes, {}) == bytes);
        QVERIFY(readImportFile(reader, nodes, {}) == denied);
        const auto cancelled = grants.grant(path, instance, false);
        QVERIFY(cancelled && cancelled->valid());
        grants.revoke(*cancelled);
        grants.revoke(*cancelled);
        const AuthorizedFileRead revoked{{cancelled->value}, instance.value, Purpose::NodeList};
        QVERIFY(readImportFile(reader, revoked, {}) == denied);
        QVERIFY(readImportFile(reader, rules, {}) == bytes);
        QVERIFY(readImportFile(reader, rules, {}) == denied);
        // 原始字节读端口仍兼容 D10.4。配置读取必须另验扩展名，失败也不能重用授权。
        const auto invalid = grants.grant(path, instance, true);
        QVERIFY(invalid);
        const AuthorizedFileRead wrongType{{invalid->value}, instance.value, rules.purpose};
        QVERIFY(readImportProfileFile(reader, wrongType, {}) ==
                ProfileFileResult{ReadFailure::InvalidInput});
        QVERIFY(readImportFile(reader, wrongType, {}) == denied);
        QVERIFY(std::filesystem::remove(path));
    }

    void cancellationBeforeOrAfterReadingConsumesTheHostGrant() {
        using namespace sdk::application;
        // 在真实 M32 返回后、M16 交付前确定性地取消，无需依赖文件读取的耗时。
        struct CancelOnReturn final : LocalFileReader {
            explicit CancelOnReturn(LocalFileReader& source) : reader(source) {}
            LocalFileReader& reader;
            std::stop_source stop;
            bool receivedBytes{};
            SourceContent readFile(AuthorizedFileRead request, std::stop_token token) override {
                auto result = reader.readFile(request, token);
                receivedBytes = std::holds_alternative<std::string>(result);
                stop.request_stop();
                return result;
            }
        };
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const std::filesystem::path path = dir.filePath("nodes.json").toStdWString();
        QVERIFY(std::ofstream(path, std::ios::binary) << "[]");
        auto files = std::make_shared<sdk::adapters::SelectedImportFiles>();
        ImportFileGrants grants(files);
        for (bool cancelFirst : {true, false}) {
            const auto token = grants.grant(path, contract::SdkInstanceId{41}, false);
            QVERIFY(token);
            const AuthorizedFileRead request{{token->value}, 41, ImportFilePurpose::NodeList};
            CancelOnReturn reader(*files);
            if (cancelFirst)
                reader.stop.request_stop();
            const auto result = readImportFile(reader, request, reader.stop.get_token());
            QVERIFY(result == SourceContent{ReadFailure::Cancelled});
            QCOMPARE(reader.receivedBytes, !cancelFirst);
            QVERIFY(readImportFile(*files, request, {}) ==
                    SourceContent{ReadFailure::Unauthorized});
        }
        QVERIFY(std::filesystem::remove(path));
    }

    void unavailableIcmpDoesNotStartAnyAlternativeProbe() {
        using namespace sdk::application;
        const ProbeService service{ProbeMethod::Icmp, sdk::adapters::measureIcmpEndpoint};
        ProbeTask task{{"7", 4, 3, 2, service.method},
                       {7, "127.0.0.1", 8080},
                       std::chrono::steady_clock::now() + std::chrono::seconds(1)};
        const auto result = service.execute(task, {});
        QCOMPARE(result.latencyStatus, LatencyStatus::Unavailable);
        QVERIFY(result.identity == task.identity && !result.latencyMs);
    }

    void missingTcpRuntimeDoesNotChangeTheMethod() {
        using namespace sdk::application;
        const ProbeService probes{ProbeMethod::Tcp, sdk::adapters::measureTcpEndpoint};
        ProbeTask task{{"1", 3, 4, 5, ProbeMethod::Tcp},
                       {1, "127.0.0.1", 1},
                       std::chrono::steady_clock::now() + std::chrono::seconds(1)};
        auto result = probes.execute(task, {});
        QVERIFY(result.identity == task.identity && !result.latencyMs);
        QCOMPARE(result.latencyStatus, LatencyStatus::Unavailable);
    }

    void hostExitIsConfirmedByHandleBeforeIndependentRecovery() {
        using namespace sdk::adapters;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        auto root = std::filesystem::path(dir.path().toStdWString());
        std::ofstream(root / L"nuclearboat-test-fixture") << "B13";
        std::ofstream(root / L"catalog.sqlite3") << "broken";
        QProcess host;
        host.setWorkingDirectory(dir.path());
        host.start(qEnvironmentVariable("NB_GUARD_PROBE"), {"--abandon-fixture"});
        QVERIFY(host.waitForStarted(5000) && host.waitForFinished(9000));
        QCOMPARE(host.exitCode(), 71);
        QTRY_VERIFY_WITH_TIMEOUT(std::filesystem::exists(root / L"child-exit"), 5000);
        QVERIFY(!std::filesystem::exists(root / L"applied"));
        QVERIFY(std::filesystem::exists(root / L"undo"));
        QCOMPARE(std::filesystem::file_size(root / L"undo"), 1u);
        ProtectedJournal journal(root);
        QVERIFY(journal.lock());
        std::optional<RecoveryRecord> record;
        QVERIFY(journal.load(record) && record && record->phase == LeasePhase::Settled);
        journal.unlock();
        QVERIFY(!checkPreviousLease(root));
    }

    void watchCannotAcknowledgeDifferentIdentity() {
        using namespace sdk::adapters;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        auto root = std::filesystem::path(dir.path().toStdWString());
        std::ofstream(root / L"nuclearboat-test-fixture") << "B13";
        ProtectedJournal journal(root);
        tests::LeaseEnvironment env;
        env.ready = false;
        LeaseTransaction lease(journal, env, &env);
        QCOMPARE(lease.acquire(env.binding), sdk::application::Acquisition::RecoveryRequired);
        auto stale = env.binding;
        ++stale.watchId;
        GuardWatch watch(
            journal, std::filesystem::path(qEnvironmentVariable("NB_GUARD_PROBE").toStdWString()),
            root);
        QVERIFY(!watch.prepare(stale));
        QTRY_VERIFY_WITH_TIMEOUT(!watch.running(), 5000);
        QVERIFY(!watch.alive(env.binding) && env.writes == 0);
    }

    void unknownPriorLeaseOrOccupiedWorkDirectoryBlocksCoreCreation() {
        using namespace sdk::adapters;
        using namespace sdk::application;
        QTemporaryDir fixture;
        QVERIFY(fixture.isValid());
        auto root = std::filesystem::path(fixture.path().toStdWString());
        int starts{};
        auto verify = [&] {
            return runAfterLeaseInspection(
                [&] { return StartupLeaseInspection(root); },
                [](const auto& owner) {
                    const auto facts = owner.inspectLease();
                    return facts.endpointReference == EndpointReference::Absent &&
                           facts.guardStopped && facts.settled;
                },
                [&] {
                    ++starts;
                    IsolatedCore core(root);
                    return core.inspect(InspectionPurpose::Version) ==
                                       InspectionResult::InvalidDirectory &&
                                   !core.active() && core.metrics().created == 0
                               ? 0
                               : 1;
                },
                [](StartupBlock block) { return block == StartupBlock::AlreadyRunning ? 2 : 3; });
        };
        {
            StartupLeaseInspection desktop(root);
            QVERIFY(desktop);
            QCOMPARE(verify(), 2);
            QCOMPARE(starts, 0);
        }
        QCOMPARE(verify(), 0);
        QCOMPARE(starts, 1);
        std::ofstream(root / L"proxy-lease.record") << "unknown";
        QCOMPARE(verify(), 3);
        QCOMPARE(starts, 1);
    }

    void headlessRecoveryDoesNotLoadAnApplicationOrInferConnectivity() {
        using namespace sdk::adapters;
        NetworkObservation unavailable(observePlatformNetwork);
        QVERIFY(unavailable.latest() &&
                unavailable.latest()->state == sdk::application::NetworkState::Unknown);
        unavailable.cancel();
        QVERIFY(!unavailable.latest());
    }

    void secondProcessMustAcquireTheDesktopLockBeforeChecking() {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const auto root = std::filesystem::path(temporary.path().toStdWString());
        std::ofstream(root / L"nuclearboat-test-fixture") << "B13";
        const auto program = qEnvironmentVariable("NB_GUARD_PROBE");
        QVERIFY(!program.isEmpty());
        auto inspect = [&] {
            QProcess child;
            child.setWorkingDirectory(temporary.path());
            child.setProgram(program);
            child.start();
            if (!child.waitForStarted(3000) || !child.waitForFinished(3000) ||
                child.exitStatus() != QProcess::NormalExit)
                return -1;
            return child.exitCode();
        };
        QCOMPARE(inspect(), 0);
        {
            sdk::adapters::StartupLeaseInspection desktop(root);
            QVERIFY(desktop);
            QCOMPARE(inspect(), 1);
        }
        QCOMPARE(inspect(), 0);
        std::ofstream(root / L"proxy-lease.record") << "previous";
        QCOMPARE(inspect(), 1);
        QVERIFY(!std::filesystem::exists(root / L"catalog.sqlite3"));
        QVERIFY(!std::filesystem::exists(root / L"diagnostics.log"));
    }
    void isolatedGuardAndDesktopShareTheSameLockWithoutDatabaseOrQtApplication() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto root = std::filesystem::path(dir.path().toStdWString());
        QVERIFY(checkPreviousLease(root));
        {
            sdk::adapters::StartupLeaseInspection desktop(root);
            QVERIFY(desktop);
            QVERIFY(!checkPreviousLease(root));
        }
        QVERIFY(checkPreviousLease(root));
        std::ofstream(root / L"catalog.sqlite3") << "invalid";
        QVERIFY(checkPreviousLease(root));
        std::ofstream(root / L"proxy-lease.record") << "unresolved";
        QVERIFY(!checkPreviousLease(root));
        QCOMPARE(std::filesystem::file_size(root / L"proxy-lease.record"), 10u);
        QCOMPARE(std::filesystem::file_size(root / L"catalog.sqlite3"), 7u);
    }

    void missingLeaseCannotReleaseHost() {
        foundation::DiagnosticBuffer log(1);
        bool released = false;
        QVERIFY(guardSelfCheck());
        sdk::adapters::RecoveryEvidence evidence;
        sdk::adapters::SystemProxyInspection inspection(evidence);
        DesktopLifecycle host(
            log,
            [&](Task ready) {
                if (inspection.inspectLease().settled) {
                    ready();
                }
            },
            [](Task work) { work(); }, [&] { released = true; });
        host.requestShutdown();
        QVERIFY(!released);
        QVERIFY(host.phase() == DesktopLifecycle::Phase::Waiting);
    }
};

QTEST_APPLESS_MAIN(HostRecoveryTests)
#include "B13-bootstrap-to-sdk-adapters.integration-tests.moc"
