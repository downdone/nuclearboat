// B9 · 核实控制端归属失败不记录地址和凭据。
// 验证　CTest · B09-sdk-adapters-to-foundation.integration-tests
#include "../support/lease-environment.hpp"
#include "diagnostics.hpp"
#include "node-authentication.hpp"
#include "proxy-core.hpp"

#include <QtTest/QTest>

using namespace nuclearboat;

class ControlFailureTests final : public QObject {
    Q_OBJECT

private slots:
    void failedReturnUsesReadbackEvenWithDiagnosticsFull() {
        using namespace sdk::application;
        for (int condition = 0; condition < 4; ++condition) {
            std::string trace;
            for (int capacity : {1, 0}) {
                tests::LeaseEnvironment env;
                foundation::DiagnosticBuffer sink(capacity);
                sdk::adapters::LeaseTransaction lease(env, env, &env, &sink);
                QCOMPARE(lease.acquire(env.binding), Acquisition::Held);
                env.writing = [&](const auto& value) {
                    if (condition == 0)
                        env.current = value;
                    if (condition == 1)
                        env.current.address = L"external:1100";
                    if (condition == 3)
                        env.unreadable = true;
                    return false;
                };
                const auto result = lease.restore(env.binding);
                const ReturnState states[]{ReturnState::Restored, ReturnState::ExternalChange,
                                           ReturnState::StillOwned, ReturnState::Unknown};
                QCOMPARE(result.state, states[condition]);
                QCOMPARE(env.writes, 2);
                QVERIFY(env.stored && env.stored->binding == env.binding);
                if (capacity) {
                    trace = env.trace;
                    const auto event = sink.take();
                    if (condition) {
                        const foundation::ErrorCode codes[]{foundation::ErrorCode::Internal,
                                                            foundation::ErrorCode::LeaseConflict,
                                                            foundation::ErrorCode::LeaseStillOwned,
                                                            foundation::ErrorCode::LeaseUnknown};
                        QVERIFY(event && event->failure.code == codes[condition] &&
                                event->leaseId == env.binding.leaseId);
                    } else
                        QVERIFY(!event);
                } else {
                    QCOMPARE(env.trace, trace);
                    QCOMPARE(sink.dropped(), condition ? 1u : 0u);
                }
            }
        }
    }

    void invalidProtectedBytesCannotReachDiagnostics() {
        sdk::application::LocalNode node{2, "example.test", 80, "test"};
        const std::string fake = "never-log-the-test-marker";
        node.authentication.assign(fake.begin(), fake.end());
        using Protocol = sdk::application::LocalPasswordProtocol;
        for (auto protocol : {Protocol::Http, Protocol::Socks5, Protocol::ShadowsocksAes128Gcm,
                              Protocol::TrojanTls}) {
            node.passwordProtocol = protocol;
            bool read{};
            QVERIFY(!sdk::adapters::readNodeAuthentication(node, [&](auto, auto) { read = true; }));
            QVERIFY(!read);
        }
        foundation::DiagnosticBuffer log(1);
        log.record({1, {foundation::ErrorCode::Unavailable, foundation::FailureStage::Persist}});
        const auto event = log.take();
        QVERIFY(event && event->failure.code == foundation::ErrorCode::Unavailable);
        QVERIFY(foundation::stableCode(event->failure.code).find(fake) == std::string_view::npos);
    }

    void classifiesEndpointError() {
        auto error = sdk::adapters::validateControlEndpoint({});
        QVERIFY(error.has_value());
        foundation::DiagnosticBuffer buffer(1);
        buffer.record({7, {*error, foundation::FailureStage::Readback}});
        auto saved = buffer.take();
        QVERIFY(saved && !saved->requestId);
        QVERIFY(foundation::stableCode(saved->failure.code) == "RUNTIME.UNCONFIRMED");
    }
};

QTEST_APPLESS_MAIN(ControlFailureTests)
#include "B09-sdk-adapters-to-foundation.integration-tests.moc"
