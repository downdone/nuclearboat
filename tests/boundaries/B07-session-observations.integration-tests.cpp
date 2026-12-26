// B07-4、B07-5、B07-7、B07-8 · 组合适配器和会话、目录应用逻辑及独立偏好端口。
// CTest 使用受控观察值，不启动外部进程或访问系统设置。
#include "../support/lease-environment.hpp"
#include "catalog-changes.hpp"
#include "connection-session.hpp"
#include "control-selection.hpp"
#include "core-inspection.hpp"
#include "guard-watch.hpp"
#include "isolated-core.hpp"
#include "lease-release.hpp"
#include "local-storage.hpp"
#include "managed-control.hpp"
#include "manual-catalog.hpp"
#include "network-observation.hpp"
#include "node-authentication.hpp"
#include "offline-catalog.hpp"
#include "proxy-core.hpp"
#include "sqlite-catalog-store.hpp"
#include "sqlite-preference-store.hpp"
#include "startup-lease-inspection.hpp"
#include "system-proxy-lease.hpp"
#include <barrier>
#include <fstream>
#include <future>
#include <vector>

#include <QTemporaryDir>
#include <QtTest/QTest>

#include <memory>

using namespace nuclearboat::sdk::application;
using namespace nuclearboat::sdk::adapters;
using nuclearboat::foundation::ErrorCode;

class SessionObservationTests : public QObject {
    Q_OBJECT
private slots:
    void retentionReopensIndependentlyOfTheSessionCatalog() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath("retention.sqlite3").toStdWString();
        SqliteCatalogStore catalog(path);
        const auto original = catalog.readCatalog();
        QVERIFY(original);
        auto expected = SqlitePreferenceStore(path).readPreferences();
        QVERIFY(expected);
        for (auto choice : {LogRetention::Hours24, LogRetention::Days7, LogRetention::Days30,
                            LogRetention::Off}) {
            auto old = expected->preferenceRevision++;
            expected->values.logRetention = choice;
            QVERIFY(SqlitePreferenceStore(path).savePreferences(old, *expected) == expected);
            QVERIFY(SqlitePreferenceStore(path).readPreferences() == expected);
            QVERIFY(catalog.readCatalog() == original);
        }
    }

    void reopeningSwitchesDoesNotCreateSessionChanges() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath("switches.sqlite3").toStdWString();
        SqliteCatalogStore catalog(path);
        const auto before = catalog.readCatalog();
        QVERIFY(before);
        auto expected = SqlitePreferenceStore(path).readPreferences();
        QVERIFY(expected);
        for (auto member : {&PreferenceValues::vpnReminder, &PreferenceValues::gentlePolicy,
                            &PreferenceValues::excludeRoute}) {
            auto old = expected->preferenceRevision++;
            expected->values.*member = !(expected->values.*member);
            QVERIFY(SqlitePreferenceStore(path).savePreferences(old, *expected) == expected);
            QVERIFY(SqlitePreferenceStore(path).readPreferences() == expected);
            QVERIFY(catalog.readCatalog() == before);
        }
    }
    void updateSchedulesSurviveReopenWithoutChangingTheCatalog() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath("preferences.sqlite3").toStdWString();
        SqliteCatalogStore catalog(path);
        const auto before = catalog.readCatalog();
        QVERIFY(before);
        auto initial = SqlitePreferenceStore(path).readPreferences();
        QVERIFY(initial);
        const auto stale = *initial;
        auto expected = stale;
        for (auto member : {&PreferenceValues::profileUpdate, &PreferenceValues::subscriptionUpdate,
                            &PreferenceValues::regionDatabaseUpdate}) {
            for (auto frequency : {UpdateFrequency::Hours6, UpdateFrequency::Weekly,
                                   UpdateFrequency::Manual, UpdateFrequency::Daily}) {
                auto version = expected.preferenceRevision++;
                expected.values.*member = frequency;
                QVERIFY(SqlitePreferenceStore(path).savePreferences(version, expected) == expected);
                auto rejected = stale;
                ++rejected.preferenceRevision;
                QVERIFY(!SqlitePreferenceStore(path).savePreferences(stale.preferenceRevision,
                                                                     rejected));
                QVERIFY(SqlitePreferenceStore(path).readPreferences() == expected);
                QVERIFY(catalog.readCatalog() == before);
            }
        }
    }

    void changingLanguageKeepsAnOutstandingPreviewValid() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath("catalog.sqlite3").toStdWString();
        OfflineCatalog catalog(std::make_unique<SqliteCatalogStore>(path));
        const auto before = std::get<OfflineSnapshot>(catalog.load());
        const auto pending = std::get<HttpPreview>(catalog.preview("example.test", 1080, "A"));
        SqlitePreferenceStore adapter(path);
        PreferenceStore& preferences = adapter;
        const auto initial = preferences.readPreferences();
        QVERIFY(initial);
        PreferenceSnapshot chinese{initial->preferenceRevision + 1, initial->values};
        chinese.values.language = Language::SimplifiedChinese;
        QVERIFY(preferences.savePreferences(initial->preferenceRevision, chinese));
        const auto result =
            catalog.commit(pending.token, {before.catalogRevision, before.runtimeRevision});
        const auto* after = std::get_if<OfflineSnapshot>(&result);
        QVERIFY(after && after->nodes.size() == 1 && after->nodes.front().name == "A");
        const auto saved = SqlitePreferenceStore(path).readPreferences();
        QVERIFY(saved && saved->preferenceRevision == chinese.preferenceRevision &&
                saved->values == chinese.values);
    }

    void competingRecoveryAndStaleOwnerShareOneReturn() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        auto root = std::filesystem::path(dir.path().toStdWString());
        ProtectedJournal first(root), second(root);
        nuclearboat::tests::LeaseEnvironment env;
        LeaseTransaction host(first, env, &env), guard(second, env, nullptr);
        auto old = env.binding;
        QCOMPARE(host.acquire(old), Acquisition::Held);
        std::barrier together(2);
        auto other = std::async(std::launch::async, [&] {
            together.arrive_and_wait();
            return guard.restore(old);
        });
        together.arrive_and_wait();
        auto home = host.restore(old);
        auto previous = other.get();
        QVERIFY(home.settled && previous.settled && home.state == ReturnState::Restored &&
                home == previous);
        QCOMPARE(env.writes, 2);
        QVERIFY(first.lock());
        std::optional<RecoveryRecord> saved;
        QVERIFY(first.load(saved) && saved);
        saved->watchReleaseAllowed = true;
        QVERIFY(first.save(*saved) && first.clearFinished(old));
        first.unlock();
        ++env.binding.watchId;
        ++env.binding.leaseId;
        ++env.binding.generation;
        QCOMPARE(host.acquire(env.binding), Acquisition::Held);
        QCOMPARE(guard.restore(old).state, ReturnState::Unknown);
        QCOMPARE(env.writes, 3);
        QCOMPARE(host.restore(env.binding).state, ReturnState::Restored);
        QCOMPARE(env.writes, 4);
    }

    void droppedPipeRequiresBoundReleaseAndObservedChildExit() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto root = std::filesystem::path(dir.path().toStdWString());
        std::ofstream(root / L"nuclearboat-test-fixture") << "B13";
        auto executable =
            std::filesystem::path(qEnvironmentVariable("NB_GUARD_PROBE").toStdWString());
        ProtectedJournal journal(root);
        struct Service final : LeasedServicePort {
            LeaseBinding identity;
            bool stopAfterReturn(ReleasedLeasePermit permit) noexcept override {
                return permit.consume(identity);
            }
        } core;
        for (auto disconnectFirst : {true, false}) {
            nuclearboat::tests::LeaseEnvironment settings;
            if (!disconnectFirst)
                ++settings.binding.watchId;
            core.identity = settings.binding;
            GuardWatch watch(journal, executable, root);
            LeaseTransaction lease(journal, settings, &watch);
            QCOMPARE(lease.acquire(settings.binding), Acquisition::Held);
            QVERIFY(watch.alive(settings.binding));
            if (disconnectFirst) {
                watch.disconnect();
                QVERIFY(!watch.alive(settings.binding) && watch.running());
            }
            LeaseRelease release(settings.binding, lease, core);
            QVERIFY(!release.confirmation());
            QVERIFY(release.release() && release.confirmation());
            QVERIFY(watch.running());
            QCOMPARE(lease.acquire(settings.binding), Acquisition::RecoveryRequired);
            settings.current.address = L"localhost:7890";
            QVERIFY(!watch.finish(*release.confirmation(), settings));
            settings.current = settings.original;
            QVERIFY(watch.finish(*release.confirmation(), settings));
            QVERIFY(watch.finish(*release.confirmation(), settings));
            QVERIFY(!watch.running() && !std::filesystem::exists(root / L"proxy-lease.record"));
            QVERIFY(!std::filesystem::exists(root / L"undo"));
            QCOMPARE(settings.writes, 2);
        }
    }

    void postWriteCancellationCannotBypassReferenceAndReleaseChecks() {
        for (int scenario = 0; scenario < 5; ++scenario) {
            nuclearboat::tests::LeaseEnvironment env;
            LeaseTransaction lease(env, env, &env);
            std::stop_source cancelled;
            env.writing = [&](const auto& value) {
                env.current = value;
                cancelled.request_stop();
                return true;
            };
            QCOMPARE(lease.acquire(env.binding, cancelled.get_token()),
                     Acquisition::RecoveryRequired);
            struct Core final : LeasedServicePort {
                LeaseBinding binding;
                unsigned stops{};
                bool stopAfterReturn(ReleasedLeasePermit permit) noexcept override {
                    ++stops;
                    return permit.consume(binding);
                }
            } core;
            core.binding = env.binding;
            LeaseRelease release(env.binding, lease, core);
            if (scenario == 1)
                env.current.address = L"other:1010";
            if (scenario == 2)
                env.current.bypass = L"<changed>";
            if (scenario == 3)
                env.writing = [](const auto&) { return false; };
            if (scenario == 4)
                env.unreadable = true;
            QCOMPARE(release.release(), scenario <= 1);
            const ReturnState expected[]{ReturnState::Restored, ReturnState::ExternalChange,
                                         ReturnState::ExternalChange, ReturnState::StillOwned,
                                         ReturnState::Unknown};
            QCOMPARE(release.observed().state, expected[scenario]);
            QCOMPARE(core.stops, scenario <= 1 ? 1u : 0u);
            if (scenario == 2)
                QVERIFY(env.current.bypass == L"<changed>" && env.writes == 1);
            if (scenario >= 3)
                QVERIFY(!release.observed().settled);
        }
    }

    void newerDurableVersionsCannotBeReplacedByAPreviousPublication() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto file = std::filesystem::path(root.path().toStdWString()) / L"recovery.sqlite";
        {
            OfflineCatalog current(std::make_unique<SqliteCatalogStore>(file));
            QVERIFY(std::holds_alternative<OfflineSnapshot>(current.load()));
            const auto draft = std::get<HttpPreview>(current.preview("demo.invalid", 80, "A"));
            const auto first = std::get<OfflineSnapshot>(current.commit(draft.token, {1, 1}));
            const auto repaired = std::get<OfflineSnapshot>(current.rebuildPublication({2, 2}));
            QVERIFY(repaired.verifiedCommit == CommitState::Committed &&
                    repaired.nodes == first.nodes);
            // 同一临时库推进到下一版，旧回执仍可查询，不能作为最新投影。
            OfflineCatalog later(std::make_unique<SqliteCatalogStore>(file));
            QVERIFY(std::holds_alternative<OfflineSnapshot>(later.load()));
            QVERIFY(std::holds_alternative<OfflineSnapshot>(
                later.favorite(*first.selected, true, {2, 2})));
            QVERIFY(std::holds_alternative<ErrorCode>(current.rebuildPublication({2, 2})));
            QVERIFY(!current.settled());
        }
        OfflineCatalog reopened(std::make_unique<SqliteCatalogStore>(file));
        auto restored = std::get<OfflineSnapshot>(reopened.load());
        QCOMPARE(restored.catalogRevision, 3u);
        QCOMPARE(restored.runtimeRevision, 2u);
        QVERIFY(restored.nodes.size() == 1 && restored.nodes.front().favorite &&
                !restored.verifiedCommit);
    }

    void credentialPreviewReturnsOnlyDisplayNameAndStoresOneSealedValue() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto file = std::filesystem::path(root.path().toStdWString()) / L"auth.sqlite";
        ManualCatalog catalog(std::make_unique<SqliteCatalogStore>(file));
        QVERIFY(!catalog.load());
        auto now = ManualCatalog::Time{};
        auto reject =
            catalog.preview("example.test", 8080, "test", now, "user", std::string(129, 'p'));
        QVERIFY(std::holds_alternative<ErrorCode>(reject));
        QCOMPARE(catalog.current().versions.catalogRevision, 1u);
        auto response = catalog.preview("example.test", 8080, "test", now, "fake-account",
                                        "test-only-password");
        auto* preview = std::get_if<ManualPreview>(&response);
        QVERIFY(preview && preview->name == "test");
        QVERIFY(SqliteCatalogStore(file).readCatalog() == LocalCatalog{});
        auto node = catalog.redeem(preview->token, now);
        QVERIFY(node && !node->authentication.empty());
        auto next = catalog.current();
        next.nodes.push_back(*node);
        next.selected = node->id;
        QVERIFY(!catalog.save(next));
        ManualCatalog reopened(std::make_unique<SqliteCatalogStore>(file));
        QVERIFY(!reopened.load());
        QVERIFY(reopened.current() == catalog.current());
        bool matches{};
        QVERIFY(
            readNodeAuthentication(reopened.current().nodes.front(), [&](auto user, auto secret) {
                matches = user == "fake-account" && secret == "test-only-password";
            }));
        QVERIFY(matches);
    }

    void controlWriteCannotStartServiceOrUseAPriorGeneration() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        ManagedControl service(std::filesystem::path(root.path().toStdWString()));
        ControlSelectionCheck before(service, {1, 4321});
        QVERIFY(!before.read());
        QCOMPARE(before.apply(ControlMode::Global), ReadbackResult::Unconfirmed);
        QCOMPARE(before.apply(ControlReload{ControlMember::Drop}), ReadbackResult::Unconfirmed);
        QVERIFY(!service.activeService() && !service.preflight().active());
        QVERIFY(std::filesystem::is_empty(std::filesystem::path(root.path().toStdWString())));
    }

    void priorRecordBlocksVersionAttemptBeforeTestingTheWorkDirectory() {
        QTemporaryDir fixture;
        QVERIFY(fixture.isValid());
        const auto root = std::filesystem::path(fixture.path().toStdWString());
        StartupLeaseInspection lease(root);
        QVERIFY(lease);
        IsolatedCore core(root);
        CoreInspection operations(core, lease);
        const auto record = root / L"proxy-lease.record";
        std::ofstream(record) << "unfinished";
        QCOMPARE(operations.run(), InspectionResult::PendingRecovery);
        QVERIFY(!core.active());
        QCOMPARE(core.metrics().created, 0u);
        QVERIFY(std::filesystem::remove(record));
        // 同一对象仍然可以进入第一步，但工作目录里有实例锁，必须拒绝。
        QCOMPARE(operations.run(), InspectionResult::InvalidDirectory);
        QVERIFY(!core.active());
        QCOMPARE(core.metrics().created, 0u);
    }

    void freshNetworkFactsGateFallbackButNeverAuthorizeManualSamples() {
        using namespace nuclearboat::sdk::domain;
        NetworkObservation::Receive receive;
        NetworkObservation network([&](auto notify) {
            receive = notify;
            notify({NetworkState::Unknown, 1});
            return [] {};
        });
        ConnectionSession session(network);
        const std::vector<NodeId> candidates{{"a"}};
        FallbackPolicy policy{true, "home", 1, 4, 100, 20};
        std::vector<FallbackSample> samples{
            {candidates[0], "home", 1, 4, 95, SamplePurpose::VerifiedFallback, 20}};
        auto assess = [&] {
            return session.assessFallback(NetworkState::Online, policy, candidates, samples);
        };
        QVERIFY(!assess());
        receive({NetworkState::Offline, 3});
        receive({NetworkState::Online, 2});
        QVERIFY(!assess() && session.networkSample()->observedAtMs == 3);
        receive({NetworkState::Online, 4});
        QVERIFY(assess() == candidates[0]);
        samples[0].purpose = SamplePurpose::Manual;
        QVERIFY(!assess());
        network.cancel();
        samples[0].purpose = SamplePurpose::VerifiedFallback;
        QVERIFY(!assess() && !session.networkSample());
    }

    void offlineSelectionAndFavoriteSurviveReopenAndClearingPreservesIdHistory() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath("nested/目录.sqlite").toStdWString();
        const auto open = [&] {
            return OfflineCatalog(std::make_unique<SqliteCatalogStore>(path));
        };
        OfflineSnapshot saved;
        {
            auto catalog = open();
            QVERIFY(std::get<OfflineSnapshot>(catalog.load()).nodes.empty());
            QCOMPARE(std::get<ErrorCode>(catalog.preview("user:secret@example.test", 80, "")),
                     ErrorCode::InvalidInput);
            const auto a = std::get<HttpPreview>(catalog.preview("192.0.2.1", 1080, "A"));
            QVERIFY(SqliteCatalogStore(path).readCatalog() == LocalCatalog{});
            auto state = std::get<OfflineSnapshot>(catalog.commit(a.token, {1, 1}));
            QVERIFY(state.selected == state.nodes.front().id);
            const auto b = std::get<HttpPreview>(catalog.preview("2001:db8::2", 8080, "B"));
            state = std::get<OfflineSnapshot>(catalog.commit(b.token, {2, 2}));
            QCOMPARE(state.nodes.size(), 2U);
            QVERIFY(state.selected == state.nodes.front().id);
            const auto selected = state.nodes.back().id;
            state = std::get<OfflineSnapshot>(catalog.select(selected, {3, 2}));
            QVERIFY(state.selected == selected);
            saved = std::get<OfflineSnapshot>(catalog.favorite(selected, true, {3, 3}));
            QVERIFY(saved.nodes.back().favorite && saved.selected == selected);
        }
        auto reopened = open();
        QVERIFY(std::get<OfflineSnapshot>(reopened.load()) == saved);
        QCOMPARE(std::get<ErrorCode>(reopened.clear({3, 3})), ErrorCode::StaleCatalog);
        QVERIFY(std::get<OfflineSnapshot>(open().load()) == saved);
        const auto empty = std::get<OfflineSnapshot>(reopened.clear({4, 3}));
        QVERIFY(empty.nodes.empty() && !empty.selected);
        QVERIFY(std::get<OfflineSnapshot>(open().load()) == empty);
        const auto next = std::get<HttpPreview>(reopened.preview("example.test", 80, "B"));
        const auto state = std::get<OfflineSnapshot>(reopened.commit(next.token, {5, 4}));
        QVERIFY(state.selected != saved.selected);
        QVERIFY(!state.nodes.front().favorite);
    }

    void settlementRequiresFreshFactsEvenWhenCoreIsGone() {
        CoreObservation process{true, true, true};
        RecoveryEvidence evidence{LeasePhase::Settled, SettingsMatch::External,
                                  EndpointReference::Present, true, true};
        ProxyCoreInspection core(process);
        SystemProxyInspection lease(evidence);
        ConnectionSession session(core, lease);
        QVERIFY(!session.stopSession());
        evidence.endpointReference = EndpointReference::Absent;
        QVERIFY(session.stopSession());
        evidence.bindingVerified = false;
        QVERIFY(!session.stopSession());
    }

    void staleSnapshotCannotConfirmCommit() {
        const CatalogWrite write{"change", {3, 5}, {4, 5}};
        CommitObservation fact{"change", {3, 5}, {4, 5}, CatalogVersions{3, 5}, true, false};
        const auto inspect = [&] { return reconcileCommit(LocalCommitInspection(fact), write); };
        QCOMPARE(inspect(), CommitState::Unknown);
        fact.freshSnapshot = true;
        QCOMPARE(inspect(), CommitState::NotCommitted);
        fact.receiptPresent = true;
        fact.observedVersions = fact.proposed;
        QCOMPARE(inspect(), CommitState::Committed);
    }
};

QTEST_APPLESS_MAIN(SessionObservationTests)
#include "B07-session-observations.integration-tests.moc"
