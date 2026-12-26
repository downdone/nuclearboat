// D05.3 · 只验证生命周期替身，不在本机注销或写 WinINet。E2E-23 仍需隔离账户。
// 子进程仅在专用临时目录中断；父进程以独立保护记录启动，业务库故意损坏。
#include "../support/lease-environment.hpp"
#include "connection-session.hpp"
#include "desktop-startup.hpp"
#include "protected-journal.hpp"
#include "startup-lease-inspection.hpp"
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest/QTest>
#include <cstdlib>
#include <fstream>
#include <stdexcept>

using namespace nuclearboat::sdk::application;
using namespace nuclearboat::sdk::adapters;
using namespace nuclearboat::bootstrap;
using nuclearboat::tests::LeaseEnvironment;
namespace {
int interrupted(const std::filesystem::path& root, std::string_view stage) {
    if (!std::filesystem::is_regular_file(root / L"nuclearboat-test-fixture"))
        return 2;
    StartupLeaseInspection owner(root);
    if (!owner)
        return 3;
    LeaseEnvironment env;
    ProtectedJournal journal(root);
    LeaseTransaction lease(journal, env, &env);
    env.atReady = [&] {
        if (stage == "prepared")
            std::_Exit(71);
    };
    env.writing = [&](const auto& value) {
        if (stage == "before-write")
            std::_Exit(71);
        env.current = value;
        if (stage == "before-readback")
            std::_Exit(71);
        return true;
    };
    if (lease.acquire(env.binding) == Acquisition::Held && stage == "held")
        std::_Exit(71);
    return 4;
}
} // namespace
class PreviousLeaseTests final : public QObject {
    Q_OBJECT
private slots:
    void startup_data() {
        QTest::addColumn<QString>("stage");
        QTest::addColumn<QString>("initial");
        QTest::addColumn<int>("expectedWrites");
        QTest::addColumn<bool>("canOpen");
        QTest::newRow("prepared-foreign-match") << "prepared" << "planned" << 0 << false;
        QTest::newRow("no-write") << "before-write" << "original" << 0 << true;
        QTest::newRow("written-but-no-ack") << "before-readback" << "planned" << 1 << true;
        QTest::newRow("held") << "held" << "planned" << 1 << true;
        QTest::newRow("third-party") << "held" << "external" << 0 << true;
        QTest::newRow("referenced") << "held" << "reference" << 0 << false;
        QTest::newRow("mixed") << "before-readback" << "partial" << 0 << false;
        QTest::newRow("no-readback") << "held" << "unknown" << 0 << false;
        QTest::newRow("no-exit-proof") << "held" << "alive" << 1 << false;
        QTest::newRow("guard-present") << "held" << "watch" << 0 << false;
        QTest::newRow("corrupt-record") << "held" << "corrupt" << 0 << false;
    }
    void startup() {
        QFETCH(QString, stage);
        QFETCH(QString, initial);
        QFETCH(int, expectedWrites);
        QFETCH(bool, canOpen);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto root = std::filesystem::path(dir.path().toStdWString());
        std::ofstream(root / L"nuclearboat-test-fixture") << "isolated";
        std::ofstream(root / L"catalog.sqlite3") << "broken";
        QProcess process;
        process.setWorkingDirectory(dir.path());
        process.start(QCoreApplication::applicationFilePath(), {"--interrupt-fixture", stage});
        QVERIFY(process.waitForStarted(4000) && process.waitForFinished(8000));
        QCOMPARE(process.exitCode(), 71);
        ProtectedJournal guard(root);
        auto slot = initial == "watch" ? guard.holdWatchSlot() : nullptr;
        if (initial == "watch")
            QVERIFY(slot);
        if (initial == "corrupt")
            std::ofstream(root / L"proxy-lease.record") << "bad";
        LeaseEnvironment settings;
        settings.current = {3, L"127.0.0.1:7890", L"<local>", {}};
        if (initial == "original")
            settings.current = settings.original;
        if (initial == "reference")
            settings.current.bypass = L"external";
        if (initial == "external")
            settings.current.address = L"other:8123";
        if (initial == "partial")
            settings.current.flags = settings.original.flags;
        if (initial == "unknown")
            settings.unreadable = true;
        const auto initialValue = settings.current;
        int businessOpens = 0;
        for (int round = 0; round < 2; ++round) {
            bool migrationFailed = false;
            try {
                const auto rc = runAfterLeaseInspection(
                    [&] {
                        return StartupLeaseInspection(root, settings, [&](LeaseBinding id) {
                            return id == settings.binding && initial != "alive";
                        });
                    },
                    [](auto& check) { return ConnectionSession::prepareDesktop(check); },
                    [&] {
                        ++businessOpens;
                        if (std::filesystem::exists(root / L"proxy-lease.record"))
                            return 9;
                        if (!round)
                            throw std::runtime_error("migration fixture");
                        return 0;
                    },
                    [](StartupBlock block) {
                        return block == StartupBlock::RecoveryRequired ? 1 : 2;
                    });
                QCOMPARE(rc, canOpen ? 0 : 1);
            } catch (const std::runtime_error&) {
                migrationFailed = true;
            }
            QCOMPARE(migrationFailed, canOpen && !round);
            QCOMPARE(settings.writes, expectedWrites);
            QCOMPARE(std::filesystem::exists(root / L"proxy-lease.record"), !canOpen);
            QVERIFY(settings.current == (expectedWrites ? settings.original : initialValue));
        }
        QCOMPARE(businessOpens, canOpen ? 2 : 0);
        QCOMPARE(std::filesystem::file_size(root / L"catalog.sqlite3"), 6u);
    }
};
int main(int argc, char** argv) {
    if (argc == 3 && std::string_view(argv[1]) == "--interrupt-fixture")
        return interrupted(std::filesystem::current_path(), argv[2]);
    QCoreApplication app(argc, argv);
    PreviousLeaseTests fixture;
    return QTest::qExec(&fixture, argc, argv);
}
#include "previous-lease.e2e-tests.moc"
