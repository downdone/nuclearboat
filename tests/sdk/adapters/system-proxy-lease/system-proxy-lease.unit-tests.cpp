// U21 · 宿主与守护复用只读归还判定。缺失记录不等于已核实无租约。
// 隔离输入，按同目录 unit-cases 分支核对，CTest 运行。
#include "system-proxy-lease.hpp"
#include "../../../support/lease-environment.hpp"
#include "default-connection.hpp"
#include "protected-journal.hpp"
#include "startup-lease-inspection.hpp"
#include <QTemporaryDir>
#include <fstream>
#include <future>
#include <thread>

#include <QtTest/QTest>

using namespace nuclearboat::sdk::adapters;
using nuclearboat::sdk::application::EndpointReference;

class SystemProxyLeaseTests : public QObject {
    Q_OBJECT
private slots:
    void briefConcurrentInspectionCannotLoseTheOnlyReturnAttempt() {
        using namespace nuclearboat::sdk::application;
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        auto root = std::filesystem::path(temp.path().toStdWString());
        ProtectedJournal owner(root), inspector(root);
        nuclearboat::tests::LeaseEnvironment env;
        LeaseTransaction lease(owner, env, &env);
        QCOMPARE(lease.acquire(env.binding), Acquisition::Held);
        QVERIFY(inspector.lock());
        std::promise<void> starting;
        auto signalled = starting.get_future();
        auto returning = std::async(std::launch::async, [&] {
            starting.set_value();
            return lease.restore(env.binding);
        });
        signalled.wait();
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        inspector.unlock();
        QCOMPARE(returning.get().state, ReturnState::Restored);
        LeaseTransaction other(inspector, env, nullptr);
        QCOMPARE(other.restore(env.binding).state, ReturnState::Restored);
        QCOMPARE(env.writes, 2);
    }

    void protectedJournalRejectsCompetingLockAndDamagedEvidence() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        auto root = std::filesystem::path(dir.path().toStdWString());
        ProtectedJournal current(root), later(root);
        nuclearboat::tests::LeaseEnvironment env;
        const RecoveryRecord prepared{
            env.binding, env.original, {3, L"127.0.0.1:7890", env.original.bypass, {}}};
        QVERIFY(current.lock() && !later.lock());
        QVERIFY(current.save(prepared));
        current.unlock();
        QVERIFY(later.lock());
        std::optional<RecoveryRecord> record;
        QVERIFY(later.load(record) && record == prepared);
        ++record->binding.generation;
        QVERIFY(!later.save(*record));
        QVERIFY(!later.clearFinished(env.binding));
        later.unlock();
        const auto path = root / L"proxy-lease.record";
        std::ifstream file(path, std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(file)), {});
        file.close();
        const auto& address = prepared.planned.address;
        QVERIFY(!bytes.empty() &&
                bytes.find(std::string(reinterpret_cast<const char*>(address.data()),
                                       address.size() * sizeof(wchar_t))) == bytes.npos);
        std::ofstream(path, std::ios::trunc | std::ios::binary) << "truncated";
        QVERIFY(current.lock() && !current.load(record) && !current.save(prepared));
        current.unlock();
    }

    void releaseMustNotifyReadBackAndRemainIdempotent() {
        using namespace nuclearboat::sdk::application;
        nuclearboat::tests::LeaseEnvironment env;
        LeaseTransaction lease(env, env, &env);
        QCOMPARE(lease.acquire(env.binding), Acquisition::Held);
        QVERIFY(env.stored && env.current == env.stored->planned &&
                env.stored->original == env.original);
        QVERIFY(env.trace.starts_with("RSGR") && env.trace.ends_with("WNRS"));
        auto returned = lease.restore(env.binding);
        QVERIFY(returned.settled && returned.state == ReturnState::Restored &&
                returned.reference == EndpointReference::Absent);
        QVERIFY(lease.restore(env.binding) == returned);
        QVERIFY(env.trace.find("WNR") != env.trace.npos && env.orderValid);
        QCOMPARE(env.notifications, 2);
        QCOMPARE(env.writes, 2);
        QVERIFY(env.current == env.original);
        env.current = env.stored->planned;
        QCOMPARE(lease.inspectReturn(env.binding).reference, EndpointReference::Present);
        QCOMPARE(lease.restore(env.binding).state, ReturnState::ExternalChange);
        QCOMPARE(env.writes, 2);
    }
    void preservationAndPreparationAreWriteBarriers() {
        using namespace nuclearboat::sdk::application;
        for (int scenario = 0; scenario < 10; ++scenario) {
            nuclearboat::tests::LeaseEnvironment env;
            LeaseTransaction lease(env, env, &env);
            switch (scenario) {
            case 0:
                env.current.flags = 3;
                env.current.address = L"proxy:8888";
                break;
            case 1:
                env.current.autoConfigUrl = L"example.pac";
                break;
            case 2:
                env.failSave = 1;
                break;
            case 3:
                env.ready = false;
                break;
            case 4:
                env.atReady = [&] { env.current.bypass = L"other"; };
                break;
            case 5:
                env.atReady = [&] { env.current = env.stored->planned; };
                break;
            case 6:
                env.failSave = 2;
                break;
            case 7:
                env.aliveNow = false;
                break;
            case 8:
                env.atSave = [&] {
                    if (env.saves == 2)
                        env.current = env.stored->planned;
                };
                break;
            case 9:
                env.unavailable = true;
                break;
            }
            QVERIFY(lease.acquire(env.binding) != Acquisition::Held);
            if (env.stored)
                (void)lease.restore(env.binding);
            QVERIFY2(env.writes == 0, qPrintable(QString::number(scenario)));
            QVERIFY(env.orderValid);
        }
    }
    void partialAndUnknownAreNotARelease() {
        using namespace nuclearboat::sdk::application;
        nuclearboat::tests::LeaseEnvironment env;
        LeaseTransaction lease(env, env, &env);
        QCOMPARE(lease.acquire(env.binding), Acquisition::Held);
        env.writing = [&](const auto& value) {
            env.current.flags = value.flags;
            env.unreadable = true;
            return false;
        };
        auto unknown = lease.restore(env.binding);
        QVERIFY(!unknown.settled && unknown.state == ReturnState::Unknown &&
                unknown.reference == EndpointReference::Unknown);
        env.unreadable = false;
        QCOMPARE(lease.restore(env.binding).state, ReturnState::Unknown);
        QCOMPARE(env.writes, 2);
        QVERIFY(env.stored && env.stored->phase == LeasePhase::Restoring);
    }
    void wrongIdentityReusedPortAndExternalReplacementCannotWrite() {
        using namespace nuclearboat::sdk::application;
        nuclearboat::tests::LeaseEnvironment env;
        LeaseTransaction lease(env, env, &env);
        QCOMPARE(lease.acquire(env.binding), Acquisition::Held);
        auto old = env.binding;
        ++old.watchId;
        QCOMPARE(lease.restore(old).state, ReturnState::Unknown);
        env.current.address = L"http=localhost:3456;https=localhost:1001";
        auto conflict = lease.restore(env.binding);
        QVERIFY(conflict.settled && conflict.state == ReturnState::ExternalChange &&
                conflict.reference == EndpointReference::Present);
        env.current.address = L"127.0.0.1:7890";
        QCOMPARE(lease.restore(env.binding).state, ReturnState::ExternalChange);
        env.current.address = L"proxy:5000";
        QCOMPARE(lease.inspectReturn(env.binding).reference, EndpointReference::Absent);
        QCOMPARE(env.writes, 1);
    }

    void compareAllDefaultConnectionFields() {
        DefaultConnection saved{9, L"127.0.0.1:6789", L"<local>", L"test.pac"};
        auto next = saved;
        next.flags ^= 8;
        QVERIFY(saved != next);
        for (auto part : {&DefaultConnection::address, &DefaultConnection::bypass,
                          &DefaultConnection::autoConfigUrl}) {
            next = saved;
            (next.*part).clear();
            QVERIFY(saved != next);
        }
    }

    void absenceAloneDoesNotProveWriteHistory() {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        auto root = std::filesystem::path(temporary.path().toStdWString());
        {
            StartupLeaseInspection desktop(root);
            QVERIFY(!desktop.inspectLease().neverApplied);
            ReadOnlyControlLease blocked(root);
            QVERIFY(!blocked.inspectLease().neverApplied);
        }
        ReadOnlyControlLease lease(root);
        QVERIFY(lease.inspectLease().neverApplied);
        std::ofstream(root / L"proxy-lease.record") << "incomplete";
        QVERIFY(!lease.inspectLease().neverApplied);
    }

    void lockSpansInspectionAndOnlyConfirmedAbsencePasses() {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const auto root = std::filesystem::path(temporary.path().toStdWString()) / L"用户";
        const auto record = root / L"proxy-lease.record";
        {
            StartupLeaseInspection exclusive(root);
            QVERIFY(exclusive && !exclusive.busy());
            const auto empty = exclusive.inspectLease();
            QVERIFY(empty.settled && empty.guardStopped &&
                    empty.endpointReference == EndpointReference::Absent);
            StartupLeaseInspection second(root);
            QVERIFY(!second && second.busy());
            QVERIFY(!second.inspectLease().settled);
            std::ofstream(record, std::ios::binary) << "prior";
            QVERIFY(!exclusive.inspectLease().settled);
        }
        StartupLeaseInspection reopened(root);
        QVERIFY(reopened);
        QVERIFY(!reopened.inspectLease().settled);
        QCOMPARE(std::filesystem::file_size(record), 5u);
        QVERIFY(!std::filesystem::exists(root / L"catalog.sqlite3"));
    }
    void invalidRootAndUnexpectedRecordTypeDoNotQualify() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto root = std::filesystem::path(dir.path().toStdWString());
        StartupLeaseInspection relative(L"relative");
        QVERIFY(!relative && !relative.inspectLease().settled);
        std::ofstream(root / L"file") << "x";
        StartupLeaseInspection invalid(root / L"file");
        QVERIFY(!invalid && !invalid.busy());
        QVERIFY(std::filesystem::create_directory(root / L"proxy-lease.record"));
        StartupLeaseInspection recordFolder(root);
        QVERIFY(recordFolder && !recordFolder.inspectLease().settled);
    }

    void preparedOrReplacedLeaseCannotProveOwnership() {
        RecoveryEvidence evidence{LeasePhase::Prepared, SettingsMatch::Planned,
                                  EndpointReference::Present, true, false};
        QCOMPARE(inspectRecovery(evidence), RecoveryDecision::Unconfirmed);
        evidence.phase = LeasePhase::Applying;
        QCOMPARE(inspectRecovery(evidence), RecoveryDecision::StillOwned);
        evidence.bindingVerified = false;
        QCOMPARE(inspectRecovery(evidence), RecoveryDecision::Unconfirmed);
    }

    void externalChangeDoesNotProveEndpointRelease() {
        RecoveryEvidence evidence{LeasePhase::Settled, SettingsMatch::External,
                                  EndpointReference::Present, true, true};
        SystemProxyInspection lease(evidence);
        QCOMPARE(inspectRecovery(evidence), RecoveryDecision::ExternalChange);
        QCOMPARE(lease.inspectLease().endpointReference, EndpointReference::Present);
        evidence.endpointReference = EndpointReference::Absent;
        QCOMPARE(lease.inspectLease().endpointReference, EndpointReference::Absent);
        evidence.phase = LeasePhase::Unknown;
        QVERIFY(!lease.inspectLease().settled);
    }
};

QTEST_APPLESS_MAIN(SystemProxyLeaseTests)
#include "system-proxy-lease.unit-tests.moc"
