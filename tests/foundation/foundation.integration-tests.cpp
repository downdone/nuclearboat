// I9 · M23 分类与 M24 诊断协作。输出故障不能阻塞后续记录或改写首错。
// 验证　CTest · nuclearboat_foundation_integration_tests，见 foundation.integration-cases.md。
#include "diagnostics.hpp"
#include "error-codes.hpp"

#include <QtCore/QByteArray>
#include <QtCore/QList>
#include <QtTest/QTest>

#include <algorithm>
#include <chrono>
#include <future>
#include <string_view>

using namespace nuclearboat::foundation;
using namespace std::chrono_literals;

namespace {

struct CapturedOutput : DiagnosticOutput {
    QList<QList<QByteArray>> rows;

    bool write(std::string_view line) override {
        rows.append(QByteArray(line.data(), static_cast<qsizetype>(line.size())).split(' '));
        return true;
    }
};

struct PausedDiskFullOutput final : CapturedOutput {
    std::promise<void> entered;
    std::promise<void> resume;
    bool resumed{};

    bool write(std::string_view line) override {
        CapturedOutput::write(line);
        if (rows.size() > 1) {
            return true;
        }
        entered.set_value();
        // 若生产者意外等待输出锁，超时也要让消费者退出，测试再检查是否由生产者放行。
        resumed = resume.get_future().wait_for(5s) == std::future_status::ready;
        return false;
    }
};

} // namespace

class FoundationTests final : public QObject {
    Q_OBJECT

private slots:
    // I9-1
    void drainOne_keepsBothStagesAfterCallerReusesInput() {
        DiagnosticBuffer buffer(2);
        {
            DiagnosticEvent input{11, {ErrorCode::CoreNotReady, FailureStage::Startup}, 8};
            input.origin = DiagnosticOrigin::Connection;
            buffer.record(input);
            input.failure = {ErrorCode::LeaseUnknown, FailureStage::Recovery};
            input.leaseId = 32;
            buffer.record(input);
        }
        CapturedOutput output;
        QVERIFY(buffer.drainOne(output));
        QVERIFY(buffer.drainOne(output));
        QVERIFY(!buffer.drainOne(output));
        QCOMPARE(output.rows.size(), 2);
        for (const auto& row : output.rows) {
            QVERIFY(row.contains("operationId=11"));
            QVERIFY(row.contains("requestId=8"));
        }
        const auto& cause = output.rows[0];
        QVERIFY(cause.contains("code=CORE.NOT_READY"));
        QVERIFY(cause.contains("stage=startup"));
        QVERIFY(!cause.contains("leaseId=32"));
        const auto& cleanup = output.rows[1];
        QVERIFY(cleanup.contains("code=LEASE.UNKNOWN"));
        QVERIFY(cleanup.contains("stage=recovery"));
        QVERIFY(cleanup.contains("leaseId=32"));
        QCOMPARE(buffer.dropped(), 0u);
    }

    // I9-2
    void record_keepsRecoveryAvailableWhenFirstWriteStallsAndFails() {
        DiagnosticBuffer buffer(1);
        PausedDiskFullOutput output;
        auto entered = output.entered.get_future();
        const Failure cause{ErrorCode::CoreNotReady, FailureStage::Startup};
        // 先入队再启动消费者，隔离启动时的锁竞争，单独检验输出阻塞。
        DiagnosticEvent input{11, cause, 8};
        input.origin = DiagnosticOrigin::Connection;
        buffer.record(input);
        {
            DiagnosticWriter writer(buffer, output);
            QVERIFY(entered.wait_for(2s) == std::future_status::ready);
            input.failure = {ErrorCode::LeaseStillOwned, FailureStage::Recovery};
            input.leaseId = 32;
            const auto cleanupCode = stableCode(input.failure.code);
            buffer.record(input);
            const auto droppedAfterCleanup = buffer.dropped();
            buffer.record({12, {ErrorCode::Busy, FailureStage::Dispatch}, 9});
            const auto droppedBeforeResume = buffer.dropped();
            output.resume.set_value();
            QVERIFY(cleanupCode == "LEASE.STILL_OWNED");
            QCOMPARE(droppedAfterCleanup, 0u);
            QCOMPARE(droppedBeforeResume, 1u);
        }
        // 消费线程已退出，才读取输出替身持有的记录。
        QVERIFY(output.resumed);
        QCOMPARE(buffer.dropped(), 2u);
        QCOMPARE(output.rows.size(), 2);
        QVERIFY(output.rows[0].contains("code=CORE.NOT_READY"));
        QVERIFY(output.rows[1].contains("code=LEASE.STILL_OWNED"));
        QVERIFY(output.rows[1].contains("stage=recovery"));
        QVERIFY(output.rows[1].contains("operationId=11"));
        QVERIFY(!buffer.take());
        QVERIFY(stableCode(cause.code) == "CORE.NOT_READY");
        QVERIFY(cause.stage == FailureStage::Startup);
    }

    // I9-3
    void drainOne_limitsStartupRecoveryToApprovedFields() {
        DiagnosticBuffer buffer(1);
        DiagnosticEvent readback{19, {ErrorCode::LeaseUnknown, FailureStage::Readback}};
        readback.origin = DiagnosticOrigin::Recovery;
        readback.leaseId = 32;
        readback.occurredAt = std::chrono::system_clock::time_point{123ms};
        readback.elapsed = 7ms;
        buffer.record(readback);
        const auto saved = buffer.take();
        QVERIFY(saved && !saved->requestId && saved->operationId == 19 && saved->leaseId == 32);
        QVERIFY(saved->failure == readback.failure);
        buffer.record(*saved);
        CapturedOutput output;
        QVERIFY(buffer.drainOne(output));
        QCOMPARE(output.rows.size(), 1);
        // 精确比对全部字段，防止附带伪造请求、代理原值或凭据。
        QList<QByteArray> expected{
            "timeMs=123",  "level=error",    "module=M15", "operation=recovery", "result=failed",
            "elapsedMs=7", "operationId=19", "leaseId=32", "code=LEASE.UNKNOWN", "stage=readback"};
        auto& actual = output.rows.first();
        std::sort(expected.begin(), expected.end());
        std::sort(actual.begin(), actual.end());
        QCOMPARE(actual, expected);
    }

    // I9-4
    void drainOne_distinguishesLateRuntimeChangeFromStaleCatalog() {
        DiagnosticBuffer buffer(3);
        DiagnosticEvent current{24, {ErrorCode::Unconfirmed, FailureStage::Readback}, 17};
        current.runtimeGeneration = 5;
        current.runtimeRevision = 22;
        current.changeId = 4;
        current.origin = DiagnosticOrigin::Connection;
        buffer.record(current);
        DiagnosticEvent late{23, {ErrorCode::StaleRuntime, FailureStage::Commit}, 16};
        late.runtimeGeneration = 5;
        late.runtimeRevision = 21;
        late.changeId = 3;
        late.origin = DiagnosticOrigin::Connection;
        buffer.record(late);
        buffer.record({25, {ErrorCode::StaleCatalog, FailureStage::Commit}, 18});

        CapturedOutput output;
        for (int i = 0; i < 3; ++i) {
            QVERIFY(buffer.drainOne(output));
        }
        QCOMPARE(output.rows.size(), 3);
        const auto& latest = output.rows[0];
        QVERIFY(latest.contains("runtimeGeneration=5"));
        QVERIFY(latest.contains("runtimeRevision=22"));
        QVERIFY(latest.contains("changeId=4"));
        QVERIFY(latest.contains("code=RUNTIME.UNCONFIRMED"));
        const auto& stale = output.rows[1];
        QVERIFY(stale.contains("runtimeGeneration=5"));
        QVERIFY(stale.contains("runtimeRevision=21"));
        QVERIFY(stale.contains("changeId=3"));
        QVERIFY(stale.contains("code=RUNTIME.STALE"));
        QVERIFY(output.rows[2].contains("code=CATALOG.STALE"));
    }
};

QTEST_APPLESS_MAIN(FoundationTests)
#include "foundation.integration-tests.moc"
