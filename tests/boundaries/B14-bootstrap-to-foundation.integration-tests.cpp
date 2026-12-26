// B14 · 宿主交付故障只留下结构化诊断，输出拥塞不能批准退出。
// 验证　CTest · B14-bootstrap-to-foundation.integration-tests
#include "desktop-lifecycle.hpp"

#include <QtTest/QTest>

#include <stdexcept>
#include <string>
#include <string_view>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using Task = DesktopLifecycle::Task;

class HostDiagnosticTests final : public QObject {
    Q_OBJECT

private slots:
    void diagnosticStartupFailure_keepsTheCauseWithoutInventingARequest() {
        foundation::DiagnosticBuffer fallback(3);
        DesktopInitialization startup(fallback);
        startup.startDiagnosticOutput([] { throw std::runtime_error("private output path"); });
        // 后续启动错误独立记录。即使常规输出未就绪，原始原因、阶段和操作关联仍可检查。
        startup.recordFailure(foundation::ErrorCode::Unsupported);
        const auto outputError = fallback.take();
        const auto protocolError = fallback.take();
        QVERIFY(outputError && protocolError && !fallback.take());
        QVERIFY(outputError->failure.code == foundation::ErrorCode::Unavailable);
        QVERIFY(protocolError->failure.code == foundation::ErrorCode::Unsupported);
        QVERIFY(outputError->operationId && outputError->operationId == protocolError->operationId);
        for (const auto& event : {*outputError, *protocolError}) {
            QVERIFY(event.origin == foundation::DiagnosticOrigin::DesktopStartup);
            QVERIFY(event.failure.stage == foundation::FailureStage::Startup);
            QVERIFY(!event.requestId && !event.sdkInstanceId && !event.leaseId && !event.changeId);
        }
        struct Output final : foundation::DiagnosticOutput {
            std::string text;
            bool write(std::string_view line) override {
                text.assign(line);
                return true;
            }
        } output;
        fallback.record(*outputError);
        QVERIFY(fallback.drainOne(output));
        QVERIFY(output.text.find("module=M25 operation=startup") != std::string::npos);
        QVERIFY(output.text.find("stage=startup code=SERVICE.UNAVAILABLE") != std::string::npos);
        QVERIFY(output.text.find("operationId=") != std::string::npos);
        QVERIFY(output.text.find("requestId=") == std::string::npos);
        QVERIFY(output.text.find("private") == std::string::npos);
    }

    void stripsException() {
        for (int capacity : {0, 1}) {
            foundation::DiagnosticBuffer log(capacity);
            bool released = false;
            DesktopLifecycle host(
                log, [](Task) { throw std::runtime_error("private"); }, [](Task) {},
                [&] { released = true; });
            host.requestShutdown();
            QVERIFY(!released);
            const auto record = log.take();
            if (capacity) {
                QVERIFY(record && !record->requestId);
                QVERIFY(record->failure.stage == foundation::FailureStage::Shutdown);
                QVERIFY(foundation::stableCode(record->failure.code) == "INTERNAL.UNEXPECTED");
            } else {
                QCOMPARE(log.dropped(), 1u);
            }
        }
    }
};

QTEST_APPLESS_MAIN(HostDiagnosticTests)
#include "B14-bootstrap-to-foundation.integration-tests.moc"
