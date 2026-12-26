// U31 · 按观察身份去重，取消或过期的通知不改变联网判断。
// 隔离输入，按同目录 unit-cases 分支核对，CTest 运行。
#include "network-status.hpp"
#include "network-observation.hpp"
#include <QNetworkInformation>
#include <stdexcept>
#include <vector>

#include <QtTest/QTest>

using namespace nuclearboat::sdk::adapters;
using nuclearboat::sdk::application::NetworkState;

class NetworkStatusTests : public QObject {
    Q_OBJECT
private slots:
    void firstObservationChangesAndDuplicateOfflineAreDeliveredOnce() {
        NetworkObservation::Receive send;
        std::vector<NetworkState> delivered;
        int releases = 0;
        NetworkObservation subscription(
            [&](auto receive) {
                send = receive;
                send({NetworkState::Online, 1});
                return [&] {
                    ++releases;
                    send({NetworkState::Online, 10});
                };
            },
            [&](auto sample) { delivered.push_back(sample.state); });
        QVERIFY(subscription.latest() && subscription.latest()->state == NetworkState::Online);
        send({NetworkState::Offline, 3});
        send({NetworkState::Offline, 4});
        send({NetworkState::Online, 2});
        QCOMPARE(subscription.latest()->observedAtMs, 4u);
        send({NetworkState::Online, 5});
        subscription.cancel();
        subscription.cancel();
        send({NetworkState::Offline, 11});
        QVERIFY(!subscription.latest());
        QCOMPARE(releases, 1);
        QVERIFY(delivered == std::vector<NetworkState>({NetworkState::Online, NetworkState::Offline,
                                                        NetworkState::Online}));
    }

    void lateCallbackFromReusedPlatformIdentityCannotReplaceCurrentSample() {
        NetworkObservation::Receive old;
        int calls = 0;
        {
            NetworkObservation original(
                [&](auto receive) {
                    old = receive;
                    receive({NetworkState::Online, 4});
                    return [] {};
                },
                [&](auto) { ++calls; });
        }
        NetworkObservation current([](auto receive) {
            receive({NetworkState::Unknown, 1});
            return [] {};
        });
        old({NetworkState::Offline, 8});
        QCOMPARE(calls, 1);
        QVERIFY(current.latest() && current.latest()->state == NetworkState::Unknown);
        QCOMPARE(current.latest()->observedAtMs, 1u);
    }

    void platformFailureKeepsUnknownAndInvalidatesPartialRegistration() {
        NetworkObservation::Receive stale;
        std::vector<NetworkState> events;
        NetworkObservation observation(
            [&](auto receive) -> NetworkObservation::Detach {
                stale = receive;
                receive({NetworkState::Online, 7});
                throw std::runtime_error("platform unavailable");
            },
            [&](auto sample) { events.push_back(sample.state); });
        QVERIFY(events == std::vector<NetworkState>{NetworkState::Unknown});
        auto first = observation.latest();
        QVERIFY(first && first->state == NetworkState::Unknown && first->observedAtMs > 0);
        stale({NetworkState::Online, first->observedAtMs + 1});
        QVERIFY(observation.latest()->state == NetworkState::Unknown);
    }

    void platformObservationOnlyUsesTheApplicationEventLoop() {
        int received = 0;
        NetworkObservation observation(observePlatformNetwork, [&](auto) { ++received; });
        const auto first = observation.latest();
        QVERIFY(first && first->observedAtMs > 0);
        QCOMPARE(received, 1);
        auto* backend = QNetworkInformation::instance();
        if (!backend)
            QVERIFY(first->state == NetworkState::Unknown);
        qInfo() << "Network backend"
                << (backend ? backend->backendName() : QStringLiteral("unavailable"));
        observation.cancel();
        QCoreApplication::processEvents();
        QVERIFY(!observation.latest());
        QCOMPARE(received, 1);
    }

    void repeatedOfflineObservationAdvancesWatermark() {
        NetworkStatus network(7);
        QVERIFY(network.observe(7, {NetworkState::Offline, 10}));
        QVERIFY(!network.observe(7, {NetworkState::Offline, 12}));
        QVERIFY(!network.observe(7, {NetworkState::Online, 11}));
        QVERIFY(network.latest()->state == NetworkState::Offline);
        QVERIFY(network.observe(7, {NetworkState::Unknown, 13}));
    }

    void lateCallbackCannotRestoreCancelledObservation() {
        NetworkStatus network(8);
        QVERIFY(!network.observe(7, {NetworkState::Online, 10}));
        network.cancel();
        QVERIFY(!network.observe(8, {NetworkState::Online, 11}));
        QVERIFY(!network.latest());
    }
};

QTEST_GUILESS_MAIN(NetworkStatusTests)
#include "network-status.unit-tests.moc"
