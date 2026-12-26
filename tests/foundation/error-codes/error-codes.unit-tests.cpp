// U23-1 至 U23-4 · 核对稳定码和阶段，异常原文不能进入故障值，补偿不能覆盖首错。
// 验证　CTest · M23
#include "error-codes.hpp"

#include <QtTest/QTest>

#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>

using namespace nuclearboat::foundation;
using namespace std::string_view_literals;

class ErrorCodeTests final : public QObject {
    Q_OBJECT

private slots:
    void stableCodePreservesFailureCategory_data() {
        QTest::addColumn<ErrorCode>("code");
        QTest::addColumn<std::string_view>("expected");
        QTest::newRow("U23-1 readiness") << ErrorCode::CoreNotReady << "CORE.NOT_READY"sv;
        QTest::newRow("U23-1 external change") << ErrorCode::LeaseConflict << "LEASE.CONFLICT"sv;
        QTest::newRow("U23-1 still owned") << ErrorCode::LeaseStillOwned << "LEASE.STILL_OWNED"sv;
        QTest::newRow("U23-1 unreadable") << ErrorCode::LeaseUnknown << "LEASE.UNKNOWN"sv;
        QTest::newRow("U23-2 unmapped") << static_cast<ErrorCode>(1234) << "INTERNAL.UNEXPECTED"sv;
        QTest::newRow("U23-3 stale catalog") << ErrorCode::StaleCatalog << "CATALOG.STALE"sv;
        QTest::newRow("U23-3 lost eligibility") << ErrorCode::StaleRuntime << "RUNTIME.STALE"sv;
        QTest::newRow("U23-3 unconfirmed") << ErrorCode::Unconfirmed << "RUNTIME.UNCONFIRMED"sv;
        QTest::newRow("U23-4 changed payload")
            << ErrorCode::RequestConflict << "REQUEST.CONFLICT"sv;
        QTest::newRow("U23-4 expired") << ErrorCode::RequestExpired << "REQUEST.EXPIRED"sv;
        QTest::newRow("invalid input") << ErrorCode::InvalidInput << "INPUT.INVALID"sv;
        QTest::newRow("unsupported") << ErrorCode::Unsupported << "FEATURE.UNSUPPORTED"sv;
        QTest::newRow("unavailable") << ErrorCode::Unavailable << "SERVICE.UNAVAILABLE"sv;
        QTest::newRow("state conflict") << ErrorCode::Conflict << "STATE.CONFLICT"sv;
        QTest::newRow("cancelled") << ErrorCode::Cancelled << "REQUEST.CANCELLED"sv;
        QTest::newRow("busy") << ErrorCode::Busy << "REQUEST.BUSY"sv;
        QTest::newRow("closing") << ErrorCode::RequestClosing << "REQUEST.CLOSING"sv;
        QTest::newRow("different instance")
            << ErrorCode::InstanceChanged << "REQUEST.INSTANCE_CHANGED"sv;
    }

    void stableCodePreservesFailureCategory() {
        QFETCH(ErrorCode, code);
        QFETCH(std::string_view, expected);
        QCOMPARE(stableCode(code), expected);
    }

    void unexpectedFailureKeepsOnlyCategoryAndStage_data() {
        QTest::addColumn<FailureStage>("stage");
        QTest::addColumn<std::string_view>("expected");
        QTest::newRow("startup") << FailureStage::Startup << "startup"sv;
        QTest::newRow("dispatch") << FailureStage::Dispatch << "dispatch"sv;
        QTest::newRow("accept") << FailureStage::Accept << "accept"sv;
        QTest::newRow("validate") << FailureStage::Validate << "validate"sv;
        QTest::newRow("write") << FailureStage::Write << "write"sv;
        QTest::newRow("readback") << FailureStage::Readback << "readback"sv;
        QTest::newRow("persist") << FailureStage::Persist << "persist"sv;
        QTest::newRow("commit") << FailureStage::Commit << "commit"sv;
        QTest::newRow("compensate") << FailureStage::Compensate << "compensate"sv;
        QTest::newRow("complete") << FailureStage::Complete << "complete"sv;
        QTest::newRow("recovery") << FailureStage::Recovery << "recovery"sv;
        QTest::newRow("shutdown") << FailureStage::Shutdown << "shutdown"sv;
        QTest::newRow("unmapped") << static_cast<FailureStage>(1234) << ""sv;
    }

    // U23-2 · 模拟调用方在边界捕获异常，离开作用域后异常及其消息均已释放。
    void unexpectedFailureKeepsOnlyCategoryAndStage() {
        QFETCH(FailureStage, stage);
        QFETCH(std::string_view, expected);
        const auto [code, savedStage] = [stage] {
            try {
                const std::string detail{"U23-private-adapter-message-7d42c0"};
                throw std::runtime_error(detail);
            } catch (...) {
                return Failure{ErrorCode::Internal, stage};
            }
        }();
        static_assert(std::is_same_v<decltype(code), const ErrorCode>);
        static_assert(std::is_same_v<decltype(savedStage), const FailureStage>);
        QCOMPARE(stableCode(code), "INTERNAL.UNEXPECTED"sv);
        QCOMPARE(savedStage, stage);
        QCOMPARE(stableStage(savedStage), expected);
    }

    // U23-3 · 持久化已确认失败，后续补偿失去资格时仍可追查首错。
    void changingCompensationLeavesFirstFailureIntact() {
        const Failure first{ErrorCode::Unavailable, FailureStage::Persist};
        auto compensation = first;
        compensation.stage = FailureStage::Compensate;
        compensation.code = ErrorCode::Unconfirmed;
        QCOMPARE(stableCode(compensation.code), "RUNTIME.UNCONFIRMED"sv);
        compensation.code = ErrorCode::StaleRuntime;
        QCOMPARE(stableCode(compensation.code), "RUNTIME.STALE"sv);
        QCOMPARE(stableStage(compensation.stage), "compensate"sv);
        QCOMPARE(stableCode(first.code), "SERVICE.UNAVAILABLE"sv);
        QCOMPARE(stableStage(first.stage), "persist"sv);
    }
};

QTEST_APPLESS_MAIN(ErrorCodeTests)
#include "error-codes.unit-tests.moc"
