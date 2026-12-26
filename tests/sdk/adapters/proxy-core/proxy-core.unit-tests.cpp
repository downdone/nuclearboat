// U20 · 校验本代回环控制端归属，缺少证据时拒绝发送请求。
// 隔离输入，按同目录 unit-cases 分支核对，CTest 运行。
#include "proxy-core.hpp"
#include "controller-channel.hpp"
#include "inspection-process.hpp"
#include "managed-activity-source.hpp"
#include "managed-control.hpp"
#include "local-proxy-runtime.hpp"
#include "managed-traffic-source.hpp"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <atomic>
#include <chrono>
#include <fstream>
#include <future>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <QtTest/QTest>

using namespace nuclearboat::sdk::adapters;
using nuclearboat::foundation::ErrorCode;
using namespace std::chrono_literals;
namespace application = nuclearboat::sdk::application;

namespace {
using namespace application;

class ActivityControl final : public ControlServicePort, private CoreInspectionPort {
public:
    std::optional<ControlIdentity> service;
    bool owned{};
    mutable unsigned ownershipChecks{};
    CoreInspectionPort& preflight() noexcept override { return *this; }
    ControlResult launch(std::uint64_t) override { return ControlResult::Rejected; }
    std::optional<ControlIdentity> activeService() const noexcept override { return service; }
    bool ownsController(ControlIdentity target) const noexcept override {
        ++ownershipChecks;
        return owned && service == target;
    }
    bool listenersAccountedFor(ControlIdentity target) const noexcept override {
        return service == target;
    }
    bool stopService(ControlStopPermit) noexcept override { return false; }

private:
    InspectionResult inspect(InspectionPurpose) override { return InspectionResult::Rejected; }
    std::optional<InspectionIdentity> active() const noexcept override { return {}; }
    bool noListeners(InspectionIdentity) const noexcept override { return false; }
    bool stop(InspectionStopPermit) noexcept override { return false; }
};

class ActivitySink final : public ActivityStore {
public:
    bool writable{true};
    unsigned attempts{};
    std::vector<std::pair<ActivityCategory, ActivityEntry>> rows;
    bool append(ActivityCategory category, const ActivityEntry& entry) override {
        ++attempts;
        if (!writable)
            return false;
        rows.emplace_back(category, entry);
        return true;
    }
    std::optional<std::vector<StoredActivity>> read(ActivityCategory, std::uint64_t,
                                                    std::size_t) override {
        return {};
    }
};
} // namespace

class ProxyCoreTests : public QObject {
    Q_OBJECT

    static application::ProbeTask manualHttp() {
        return {{"7", 8, 5, 3, application::ProbeMethod::Http},
                {7},
                std::chrono::steady_clock::now() + 10s};
    }

private slots:
    void localListenerCannotPointAtItselfOrPublishBeforeLaunch(){
        using namespace application;
        LocalProxyRuntime runtime({},[](auto,auto,auto){return true;},7890);
        ManagedRoutePlan plan{2,2,1,2,{{2,"127.0.0.1",7890}}};
        QVERIFY(!runtime.prepare(plan));
        plan.members.front().host="localhost";
        QVERIFY(!runtime.prepare(plan));
        QVERIFY(!runtime.publish(1));
        QVERIFY(!runtime.inspectReload({}).localControlVerified);
        QVERIFY(!runtime.inspectSelection({}).held);
        QVERIFY(!runtime.traffic()->requested(1));
    }
    void trafficDemandSharesOneOwnedSourceAndStopsAtTheLastRelease() {
        using namespace application;
        ActivityControl control;
        ManagedTrafficSource source;
        TrafficSampleSource& port = source;
        std::vector<TimedTrafficSample> statistics, details;
        const auto collect = [&](TimedTrafficSample sample) { statistics.push_back(sample); };
        QVERIFY(!source.begin(control, 7));
        QVERIFY(!port.subscribe(7, collect));
        control.service = ControlIdentity{7, 1234, 1235};
        QVERIFY(!source.begin(control, 7));
        control.owned = true;
        QVERIFY(!source.begin(control, 0) && !source.begin(control, 6));
        QVERIFY(source.begin(control, 7));
        QVERIFY(!source.begin(control, 7));
        QVERIFY(!port.subscribe(0, collect) && !port.subscribe(8, collect) &&
                !port.subscribe(7, {}));
        const TimedTrafficSample sample{7, 1, 100, 150, 50};
        const auto idle = control.ownershipChecks;
        QVERIFY(!source.requested(7) && !source.record(control, sample));
        QCOMPARE(control.ownershipChecks, idle);
        auto stopStatistics = port.subscribe(7, collect);
        auto closeDetails = port.subscribe(7, [&](auto next) { details.push_back(next); });
        QVERIFY(stopStatistics && closeDetails && source.requested(7) && !source.requested(6));
        QVERIFY(!source.record(control, {7, 0, 0, 0, 0, true}));
        QVERIFY(!source.record(control, {6, 2, 0, 0, 0}));
        QVERIFY(!source.record(control, {8, 2, 0, 0, 0}));
        QVERIFY(source.record(control, sample));
        QVERIFY(!source.record(control, sample));
        QCOMPARE(control.ownershipChecks, idle + 1);
        QVERIFY(statistics.size() == 1 && details.size() == 1);
        for (const auto& row : {statistics.front(), details.front()})
            QVERIFY(row.runtimeGeneration == 7 && row.sampleId == 1 && row.uploadBytes == 100 &&
                    row.downloadBytes == 150 && row.monotonicMs == 50 && !row.gap);
        const auto closeAgain = closeDetails;
        closeDetails();
        closeAgain();
        QVERIFY(source.requested(7));
        QVERIFY(source.record(control, {7, 2, 150, 210, 100}));
        QVERIFY(statistics.size() == 2 && details.size() == 1);
        QVERIFY(source.record(control, {7, 4, 900, 901, 150, true}));
        const auto& gap = statistics.back();
        QVERIFY(gap.gap && !gap.uploadBytes && !gap.downloadBytes && gap.sampleId == 4);
        QVERIFY(!source.record(control, {7, 3, 900, 901, 120}));
        stopStatistics();
        QVERIFY(!source.requested(7) && !source.record(control, {7, 5, 200, 220, 200}));
        QCOMPARE(control.ownershipChecks, idle + 3);
        QCOMPARE(statistics.size(), 3u);
    }

    void trafficOwnershipLossAndRetiredHandlesCannotReviveAnotherGeneration() {
        using namespace application;
        ActivityControl control;
        control.service = ControlIdentity{4, 1234, 1235};
        control.owned = true;
        unsigned seen = 0;
        const auto receive = [&](auto) { ++seen; };
        std::function<void()> release;
        {
            ManagedTrafficSource source;
            QVERIFY(source.begin(control, 4));
            auto retired = source.subscribe(4, receive);
            control.owned = false;
            QVERIFY(!source.record(control, {4, 1, 20, 30, 10}));
            control.owned = true;
            QVERIFY(!source.requested(4) && !source.subscribe(4, receive));
            QVERIFY(!source.begin(control, 4));
            control.service->generation = 5;
            QVERIFY(source.begin(control, 5));
            auto drifted = source.subscribe(5, receive);
            ++control.service->controlPort;
            QVERIFY(!source.record(control, {5, 1, 20, 30, 10}));
            QVERIFY(!source.requested(5));
            control.service->generation = 6;
            QVERIFY(source.begin(control, 6));
            auto previous = source.subscribe(6, receive);
            control.service->generation = 7;
            QVERIFY(source.begin(control, 7));
            QVERIFY(!source.requested(7) && !source.requested(6));
            release = source.subscribe(7, receive);
            QVERIFY(retired && drifted && previous && release);
            source.end(6);
            retired();
            drifted();
            previous();
            QVERIFY(source.requested(7) && !seen);
            std::function<void()> close;
            close = source.subscribe(7, [&](auto) {
                close();
                throw std::runtime_error("consumer stopped");
            });
            QVERIFY(source.record(control, {7, 1, 0, 0, 0}));
            QVERIFY(source.requested(7) && seen == 1);
            QVERIFY(source.record(control, {7, 2, 1, 2, 10}));
            QCOMPARE(seen, 2u);
            source.end(7);
            QVERIFY(!source.requested(7) && !source.record(control, {7, 3, 2, 3, 20}));
            QVERIFY(!source.begin(control, 7));
        }
        release();
        QCOMPARE(seen, 2u);
    }

    void activityRequiresAnOwnedGenerationAndExplicitSources() {
        using namespace application;
        ActivityControl control;
        const auto sink = std::make_shared<ActivitySink>();
        ManagedActivitySource source(sink);
        const ActivityLogSource& status = source;
        const ActivityEntry proxy{1700000000000, ActivityOutcome::Direct, 7};
        const ActivityEntry dns{1700000000001, ActivityOutcome::Resolved, 3};
        QVERIFY(!status.available(ActivityCategory::Proxy));
        QVERIFY(!status.available(ActivityCategory::Dns));
        QVERIFY(!source.begin(control, 1, true, true));
        control.service = ControlIdentity{9, 1234, 1235};
        QVERIFY(!source.begin(control, 9, true, true));
        control.owned = true;
        QVERIFY(!source.begin(control, 0, true, true));
        QVERIFY(!source.begin(control, 8, true, true));
        QVERIFY(!ManagedActivitySource(nullptr).begin(control, 9, true, true));
        QVERIFY(source.begin(control, 9, true, false));
        QVERIFY(status.available(ActivityCategory::Proxy));
        QVERIFY(!status.available(ActivityCategory::Dns));
        QVERIFY(!source.begin(control, 9, true, true));
        QVERIFY(!source.record(control, 9, ActivityCategory::Dns, dns));
        QVERIFY(!source.record(control, 8, ActivityCategory::Proxy, proxy));
        QVERIFY(!source.record(control, 10, ActivityCategory::Proxy, proxy));
        QVERIFY(!source.record(control, 9, ActivityCategory::Proxy, dns));
        QVERIFY(
            !source.record(control, 9, ActivityCategory::Proxy, {0, ActivityOutcome::Proxied, 4}));
        QCOMPARE(sink->attempts, 0u);
        QVERIFY(source.record(control, 9, ActivityCategory::Proxy, proxy));
        source.end(9);
        QVERIFY(!status.available(ActivityCategory::Proxy));
        QVERIFY(!source.record(control, 9, ActivityCategory::Proxy, proxy));
        QVERIFY(!source.begin(control, 9, true, true));
        control.service->generation = 10;
        QVERIFY(source.begin(control, 10, false, true));
        source.end(9);
        QVERIFY(!status.available(ActivityCategory::Proxy));
        QVERIFY(status.available(ActivityCategory::Dns));
        QVERIFY(!source.record(control, 10, ActivityCategory::Dns, proxy));
        QVERIFY(source.record(control, 10, ActivityCategory::Dns, dns));
        QCOMPARE(sink->attempts, 2u);
        QVERIFY(sink->rows.size() == 2 && sink->rows[0].first == ActivityCategory::Proxy &&
                sink->rows[0].second == proxy && sink->rows[1].first == ActivityCategory::Dns &&
                sink->rows[1].second == dns);
    }

    void activityStopsOnLostOwnershipAndDoesNotRetryFailedWrites() {
        using namespace application;
        ActivityControl control;
        control.service = ControlIdentity{4, 1234, 1235};
        control.owned = true;
        const auto sink = std::make_shared<ActivitySink>();
        ManagedActivitySource source(sink);
        const ActivityEntry entry{1700000000000, ActivityOutcome::Failed, 0};
        QVERIFY(!source.begin(control, 4, false, false));
        QVERIFY(!source.record(control, 4, ActivityCategory::Proxy, entry));
        control.service->generation = 5;
        QVERIFY(source.begin(control, 5, true, true));
        control.owned = false;
        QVERIFY(!source.record(control, 5, ActivityCategory::Dns, entry));
        QVERIFY(!source.available(ActivityCategory::Proxy) &&
                !source.available(ActivityCategory::Dns));
        control.owned = true;
        QVERIFY(!source.begin(control, 5, true, true));
        control.service->generation = 6;
        QVERIFY(source.begin(control, 6, true, true));
        ++control.service->controlPort;
        QVERIFY(!source.record(control, 6, ActivityCategory::Proxy, entry));
        QCOMPARE(sink->attempts, 0u);
        control.service->generation = 7;
        QVERIFY(source.begin(control, 7, true, true));
        sink->writable = false;
        QVERIFY(!source.record(control, 7, ActivityCategory::Proxy, entry));
        QCOMPARE(sink->attempts, 1u);
        QVERIFY(sink->rows.empty());
    }

    void reloadRetainsTheEffectiveExitWithoutReplacingTheSelection() {
        application::ManagedRoutePlan plan{
            3, 2, 1, 2, {{2, "127.0.0.1", 8080}, {3, "127.0.0.1", 8081}}};
        const auto compile = [&] {
            return QJsonDocument::fromJson(control::compilePlan(QByteArray(64, 'e'), plan, {}))
                .object();
        };
        plan.fallbackNodeId = 3;
        const auto replacement = compile();
        QVERIFY(!replacement.isEmpty());
        plan.selectedId = 3;
        plan.fallbackNodeId.reset();
        QCOMPARE(replacement, compile());
        plan.fallbackNodeId = 2;
        plan.selectedId = 4;
        QVERIFY(compile().isEmpty());
        plan.selectedId = 3;
        plan.routeMode = application::ControlMode::Direct;
        QVERIFY(compile().isEmpty());
    }

    void globalModeRetainsTheSameRulesAndMembers() {
        application::ManagedRoutePlan plan{3, 2, 1, 2, {{2, "127.0.0.1", 8080}}};
        const auto compile = [&] {
            return QJsonDocument::fromJson(control::compilePlan(QByteArray(64, 'e'), plan, {}))
                .object();
        };
        const auto original = compile();
        QCOMPARE(original.value("mode").toString(), QStringLiteral("rule"));
        plan.routeMode = application::ControlMode::Global;
        auto global = compile();
        QCOMPARE(global.value("mode").toString(), QStringLiteral("global"));
        global.insert("mode", "rule");
        QCOMPARE(global, original);
        plan.routeMode = application::ControlMode::Direct;
        QCOMPARE(compile().value("mode").toString(), QStringLiteral("direct"));
        plan.routeMode = static_cast<application::ControlMode>(97);
        QVERIFY(compile().isEmpty());
    }

    void profilesPreserveOrderAndOnlyTranslateTheManagedProxyAction() {
        application::ManagedRoutePlan plan{3, 2, 1, 2, {{2, "127.0.0.1", 8080}}};
        const auto compile = [&] { return control::compilePlan(QByteArray(64, 'e'), plan, {}); };
        plan.routingRules =
            "DOMAIN,demo.invalid,DIRECT\r\nDOMAIN-SUFFIX,test.invalid,REJECT\nMATCH,PROXY\n";
        QVERIFY(compile().isEmpty());
        plan.activeProfileId = 3;
        const QJsonArray expected{"DOMAIN,demo.invalid,DIRECT", "DOMAIN-SUFFIX,test.invalid,REJECT",
                                  "MATCH,NB-SELECT"};
        QCOMPARE(QJsonDocument::fromJson(compile()).object().value("rules").toArray(), expected);
        for (auto invalid :
             {"DOMAIN,a,PROXY", "MATCH,NB-SELECT", "DOMAIN,0x7f.0.0.1,DIRECT\nMATCH,PROXY",
              "DOMAIN,foo,bar,PROXY\nMATCH,PROXY", "MATCH,PROXY\nMATCH,DIRECT"}) {
            plan.routingRules = invalid;
            QVERIFY(compile().isEmpty());
        }
    }
    void tcpFastOpenChangesOnlyOneMemberAndCannotBeMixedWithVless() {
        using namespace nuclearboat::sdk::application;
        using Protocol = ManagedPasswordProtocol;
        const QByteArray key(64, 'f');
        ManagedRoutePlan plan{
            6,
            2,
            1,
            2,
            {{2, "127.0.0.1", 8001},
             {3, "127.0.0.1", 8002, {}, {}, Protocol::Socks5},
             {4, "127.0.0.1", 8003, {1}, {}, Protocol::ShadowsocksAes128Gcm},
             {5, "127.0.0.1", 8004, {2}, {}, Protocol::TrojanTls, "a.invalid"},
             {6, "127.0.0.1", 8005, {3}, ManagedVlessOptions{}, Protocol::Http, "b.invalid"}}};
        unsigned reads{};
        const auto read = [&](const auto& member, const auto& sink) {
            ++reads;
            sink({}, member.vless ? "e3ad4f94-d093-4f09-a89f-4a6ac2526ede" : "fixture");
            return true;
        };
        const auto compile = [&] { return control::compilePlan(key, plan, read); };
        const auto baseline = QJsonDocument::fromJson(compile()).object();
        const auto members = baseline.value("proxies").toArray();
        QCOMPARE(members.size(), 5);
        QCOMPARE(reads, 3u);
        for (qsizetype i = 0; i < members.size(); ++i) {
            const auto node = members.at(i).toObject();
            auto& member = plan.members[static_cast<std::size_t>(i)];
            if (member.vless) {
                QVERIFY(node.value("tfo").isBool() && !node.value("tfo").toBool());
                member.vless->tcpFastOpen = true;
            } else {
                QVERIFY(!node.contains("tfo"));
                member.passwordTcpFastOpen = true;
            }
            auto expected = baseline;
            auto changed = members;
            auto enabled = node;
            enabled.insert("tfo", true);
            changed.replace(i, enabled);
            expected.insert("proxies", changed);
            QVERIFY(QJsonDocument::fromJson(compile()).object() == expected);
            if (member.vless)
                member.vless->tcpFastOpen = false;
            else
                member.passwordTcpFastOpen = false;
            QVERIFY(QJsonDocument::fromJson(compile()).object() == baseline);
        }
        // 即使错误成员未选中，或两个来源同为 true，也必须在读取凭据前拒绝。
        reads = 0;
        plan.members.back().passwordTcpFastOpen = true;
        QVERIFY(compile().isEmpty());
        plan.members.back().vless->tcpFastOpen = true;
        QVERIFY(compile().isEmpty());
        QVERIFY(!ManagedControl::forRouting({}, plan, read));
        QCOMPARE(reads, 0u);
    }

    void certificateNamesAreScopedToOneTlsMemberAndCheckedBeforeDecryption() {
        using namespace nuclearboat::sdk::application;
        using Protocol = ManagedPasswordProtocol;
        const QByteArray key(64, 'c');
        ManagedRoutePlan plan{
            5,
            2,
            1,
            2,
            {{2, "127.0.0.1", 443, {1}, {}, Protocol::TrojanTls, "A-1.site.invalid"},
             {3, "127.0.0.1", 444, {2}, {}, Protocol::TrojanTls},
             {4, "127.0.0.1", 445, {3}, ManagedVlessOptions{}, Protocol::Http, "b.1-x"},
             {5, "127.0.0.1", 446, {4}, ManagedVlessOptions{}}}};
        unsigned reads{};
        const auto read = [&](const auto& member, const auto& sink) {
            ++reads;
            sink({}, member.vless ? "e3ad4f94-d093-4f09-a89f-4a6ac2526ede" : "test");
            return true;
        };
        const auto compile = [&] { return control::compilePlan(key, plan, read); };
        const auto root = QJsonDocument::fromJson(compile()).object();
        const auto nodes = root.value("proxies").toArray();
        QCOMPARE(nodes.size(), 4);
        QCOMPARE(reads, 4u);
        QVERIFY(!root.contains("tls"));
        for (qsizetype i = 0; i < nodes.size(); ++i) {
            const auto node = nodes.at(i).toObject();
            QVERIFY(node.value("server") == "127.0.0.1" && node.value("port").toInt() == 443 + i);
            QVERIFY(!node.contains("skip-cert-verify") && !node.contains("name-cert-verify") &&
                    !node.contains("fingerprint") && !node.contains("certificate"));
            if (i < 2) {
                QVERIFY(!node.contains("servername"));
                QVERIFY(node.value("sni") == (i == 0 ? "A-1.site.invalid" : "127.0.0.1"));
            } else {
                QVERIFY(!node.contains("sni") && node.value("tls").toBool());
                if (i == 2)
                    QVERIFY(node.value("servername") == "b.1-x");
                else
                    QVERIFY(!node.contains("servername"));
            }
        }
        auto& last = plan.members.back();
        const auto part = std::string(63, 'a') + ".";
        last.certificateName = part + part + part + std::string(61, 'b');
        QVERIFY(!compile().isEmpty());
        reads = 0;
        last.certificateName += 'b';
        QVERIFY(compile().isEmpty());
        last.certificateName = std::string(64, 'a') + ".invalid";
        QVERIFY(compile().isEmpty());
        last.certificateName.assign("a.\0b", 4);
        QVERIFY(compile().isEmpty());
        for (const auto* invalid :
             {"a",    ".a",    "a.",        "a..b",     "-a.b",   "a-.b",   "a.-b",
              "a.b-", "a.1-2", "127.0.0.1", "::1",      "*.site", "é.test", "a_b.test",
              " a.b", "a.b ",  "a.b:443",   "a.b/path", "a.b\n",  "a.\xff"}) {
            last.certificateName = invalid;
            QVERIFY(compile().isEmpty());
        }
        last.certificateName = "site.invalid";
        last.vless->tls = false;
        QVERIFY(compile().isEmpty());
        last.vless.reset();
        for (const auto protocol :
             {Protocol::Http, Protocol::Socks5, Protocol::ShadowsocksAes128Gcm}) {
            last.passwordProtocol = protocol;
            QVERIFY(compile().isEmpty());
        }
        last.passwordProtocol = Protocol::TrojanTls;
        last.certificateName = "a.123";
        QVERIFY(compile().isEmpty());
        QCOMPARE(reads, 0u);
    }

    void trojanPinsTheTlsIdentityAndRejectsMixedCredentials() {
        using namespace nuclearboat::sdk::application;
        const QByteArray key(64, 't');
        const auto protocol = ManagedPasswordProtocol::TrojanTls;
        ManagedRoutePlan plan{2, 2, 1, 2, {{2, "proxy.invalid", 443, {19}, {}, protocol}}};
        std::string user;
        std::string password = R"(测试","skip-cert-verify":true,"sni":"other.invalid)";
        unsigned reads{};
        const auto read = [&](const auto&, const auto& sink) {
            ++reads;
            sink(user, password);
            return true;
        };
        const auto compile = [&] { return control::compilePlan(key, plan, read); };
        const auto json = QJsonDocument::fromJson(compile()).object();
        const auto nodes = json.value("proxies").toArray();
        QVERIFY(!json.contains("tls") && nodes.size() == 1 && reads == 1);
        const auto proxy = nodes.first().toObject();
        QVERIFY(proxy.size() == 8 && proxy.value("name") == "nb-2" &&
                proxy.value("type") == "trojan" && proxy.value("network") == "tcp" &&
                proxy.value("server") == "proxy.invalid" && proxy.value("port").toInt() == 443 &&
                proxy.value("sni") == proxy.value("server") && !proxy.value("udp").toBool(true) &&
                !proxy.contains("skip-cert-verify") && !proxy.contains("username") &&
                !proxy.contains("plugin") &&
                proxy.value("password").toString().toStdString() == password);
        password = std::string(128, 'p');
        QVERIFY(!compile().isEmpty());
        password += 'p';
        QVERIFY(compile().isEmpty());
        for (const auto* invalid : {"", "\n", "\r", "\xff", "\xef\xbb\xbfkey"}) {
            password = invalid;
            QVERIFY(compile().isEmpty());
        }
        password.assign("a\0b", 3);
        QVERIFY(compile().isEmpty());
        password = "test";
        user = "name";
        QVERIFY(compile().isEmpty());
        user.clear();
        QVERIFY(control::compilePlan(key, plan, {}).isEmpty());
        QVERIFY(control::compilePlan(key, plan, [](const auto&, const auto& sink) {
                    sink({}, "test");
                    sink({}, "test");
                    return true;
                }).isEmpty());
        reads = 0;
        plan.members.push_back({3, "127.0.0.1", 443, {}, {}, protocol});
        QVERIFY(compile().isEmpty());
        plan.members.back().authentication = {20};
        plan.members.back().vless = ManagedVlessOptions{};
        QVERIFY(compile().isEmpty());
        QCOMPARE(reads, 0u);
    }

    void shadowsocksCompilesOnlyAes128GcmAndRequiresOnePassword() {
        using namespace nuclearboat::sdk::application;
        const auto protocol = ManagedPasswordProtocol::ShadowsocksAes128Gcm;
        const QByteArray key(64, 's');
        ManagedRoutePlan plan{2, 2, 1, 2, {{2, "127.0.0.1", 8388, {42}, {}, protocol}}};
        unsigned reads = 0;
        std::string user;
        std::string password = R"(测试","plugin":"fixture","udp":true,"x":")";
        const auto read = [&](const auto&, const auto& sink) {
            ++reads;
            sink(user, password);
            return true;
        };
        const auto compile = [&] { return control::compilePlan(key, plan, read); };
        const auto json = QJsonDocument::fromJson(compile()).object();
        QCOMPARE(reads, 1u);
        const auto members = json.value("proxies").toArray();
        QCOMPARE(members.size(), 1);
        const auto proxy = members.first().toObject();
        QVERIFY(proxy.size() == 7 && proxy.value("type") == "ss" &&
                proxy.value("cipher") == "aes-128-gcm" && proxy.value("name") == "nb-2" &&
                proxy.value("server") == "127.0.0.1" && proxy.value("port").toInt() == 8388 &&
                !proxy.value("udp").toBool(true) && !proxy.contains("username") &&
                !proxy.contains("plugin") && !proxy.contains("udp-over-tcp") &&
                proxy.value("password").toString().toStdString() == password);
        const auto groups = json.value("proxy-groups").toArray();
        QCOMPARE(groups.size(), 2);
        for (const auto& group : groups)
            QVERIFY(group.toObject().value("disable-udp").toBool());

        password = std::string(125, 'x') + "字";
        QVERIFY(!compile().isEmpty());
        password += 'x';
        QVERIFY(compile().isEmpty());
        for (const auto* invalid : {"", "a\rb", "a\nb", "\xff", "\xef\xbb\xbfkey"}) {
            password = invalid;
            QVERIFY(compile().isEmpty());
        }
        password.assign("a\0b", 3);
        QVERIFY(compile().isEmpty());
        password = "fixture";
        user = "unexpected";
        QVERIFY(compile().isEmpty());
        user.clear();
        QVERIFY(control::compilePlan(key, plan, {}).isEmpty());
        QVERIFY(control::compilePlan(key, plan, [](const auto&, const auto& sink) {
                    sink({}, "fixture");
                    sink({}, "fixture");
                    return true;
                }).isEmpty());
        QVERIFY(control::compilePlan(key, plan, [](const auto&, const auto& sink) {
                    sink({}, "fixture");
                    return false;
                }).isEmpty());
        reads = 0;
        // 未选中的错误组合也要先拒绝，不解包前一成员的凭据。
        plan.members.push_back({3, "127.0.0.1", 8389, {}, {}, protocol});
        QVERIFY(compile().isEmpty());
        plan.members.back().authentication = {43};
        plan.members.back().vless = ManagedVlessOptions{};
        QVERIFY(compile().isEmpty());
        plan.members.back().vless.reset();
        plan.members.back().passwordProtocol = static_cast<ManagedPasswordProtocol>(99);
        QVERIFY(compile().isEmpty());
        QCOMPARE(reads, 0u);
    }

    void subscriptionBatchAllowsRetainedIdsAfterEarlierMembersAreRemoved() {
        using namespace nuclearboat::sdk::application;
        const QByteArray key(64, 's');
        ManagedRoutePlan plan{
            2,
            2,
            1,
            4,
            {{2, "one.invalid", 80, {42}}, {3, "two.invalid", 81}, {4, "three.invalid", 82}}};
        unsigned reads = 0;
        const auto read = [&](const auto&, const auto& sink) {
            ++reads;
            sink("fixture", "fixture");
            return true;
        };
        const auto result = QJsonDocument::fromJson(control::compilePlan(key, plan, read)).object();
        QCOMPARE(reads, 1u);
        const auto group = result.value("proxy-groups").toArray().first().toObject();
        QCOMPARE(group.value("proxies").toArray(), (QJsonArray{"REJECT", "nb-2", "nb-3", "nb-4"}));
        QCOMPARE(group.value("default-selected").toString(), "nb-4");
        plan.members.back().id = plan.selectedId = 502;
        QVERIFY(control::compilePlan(key, plan, read).isEmpty());
        plan.members.back().id = plan.selectedId = 3;
        QVERIFY(control::compilePlan(key, plan, read).isEmpty());
        QCOMPARE(reads, 1u);
        plan.catalogRevision = 3;
        plan.members = {{501, "last.invalid", 80, {42}}};
        plan.selectedId = 501;
        QVERIFY(!control::compilePlan(key, plan, read).isEmpty());
        constexpr auto maxId = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
        plan.catalogRevision = maxId;
        plan.members.back().id = plan.selectedId = maxId + 1;
        QVERIFY(control::compilePlan(key, plan, read).isEmpty());
        QCOMPARE(reads, 2u);
    }

    void unsupportedUdpRejectsTheWholePlanBeforeAnyCredentialRead() {
        using namespace nuclearboat::sdk::application;
        ManagedRoutePlan plan{
            3,
            2,
            1,
            2,
            {{2, "localhost", 8080, {1}}, {3, "localhost", 443, {2}, ManagedVlessOptions{}}}};
        auto& options = *plan.members.back().vless;
        options.xudp = true;
        unsigned reads = 0;
        auto read = [&](const auto& member, const auto& sink) {
            ++reads;
            if (member.vless)
                sink({}, "e3ad4f94-d093-4f09-a89f-4a6ac2526ede");
            else
                sink("name", "password");
            return true;
        };
        const QByteArray key(64, 's');
        QVERIFY(control::compilePlan(key, plan, read).isEmpty());
        QVERIFY(!ManagedControl::forRouting({}, plan, read));
        QCOMPARE(reads, 0u);
        options.xudp = false;
        options.multiplex = true;
        const auto candidate =
            QJsonDocument::fromJson(control::compilePlan(key, plan, read)).object();
        QCOMPARE(reads, 2u);
        const auto members = candidate.value("proxies").toArray();
        QCOMPARE(members.size(), 2);
        const auto vless = members.at(1).toObject();
        QVERIFY(!vless.value("udp").toBool(true) && !vless.contains("packet-encoding") &&
                !vless.contains("xudp"));
        const auto mux = vless.value("smux").toObject();
        QVERIFY(mux.value("enabled").toBool() && mux.value("only-tcp").toBool());
    }

    void passwordFieldsCannotEnableUdpOrAddListeners() {
        using namespace nuclearboat::sdk::application;
        const QByteArray key(64, 's');
        const std::string text =
            R"(value","udp":true,"packet-encoding":"xudp","socks-port":1080,"x":")";
        for (auto protocol : {ManagedPasswordProtocol::Http, ManagedPasswordProtocol::Socks5}) {
            for (bool authenticated : {false, true}) {
                ManagedRoutePlan plan{2, 2, 1, 2, {{2, "127.0.0.1", 1080, {}, {}, protocol}}};
                if (authenticated)
                    plan.members.front().authentication = {1};
                unsigned reads = 0;
                auto read = [&](const auto&, const auto& sink) {
                    ++reads;
                    sink("fixture", text);
                    return true;
                };
                const auto candidate =
                    QJsonDocument::fromJson(control::compilePlan(key, plan, read, 8080)).object();
                QCOMPARE(reads, authenticated ? 1u : 0u);
                QCOMPARE(candidate.value("port").toInt(), 8080);
                for (auto field : {"socks-port", "mixed-port", "redir-port", "tproxy-port"})
                    QCOMPARE(candidate.value(field).toInt(-1), 0);
                QVERIFY(!candidate.contains("listeners"));
                const auto groups = candidate.value("proxy-groups").toArray();
                QCOMPARE(groups.size(), 2);
                for (const auto& value : groups) {
                    const auto group = value.toObject();
                    QVERIFY(group.value("type") == "select" && group.value("disable-udp").toBool());
                }
                const auto members = candidate.value("proxies").toArray();
                QCOMPARE(members.size(), 1);
                const auto proxy = members.first().toObject();
                if (protocol == ManagedPasswordProtocol::Http)
                    QVERIFY(!proxy.contains("udp"));
                else
                    QVERIFY(!proxy.value("udp").toBool(true));
                QVERIFY(!proxy.contains("packet-encoding") && !proxy.contains("xudp") &&
                        !proxy.contains("socks-port"));
                if (authenticated)
                    QVERIFY(proxy.value("password").toString().toStdString() == text);
                else
                    QVERIFY(!proxy.contains("password"));
            }
        }
    }

    void socks5RequiresAnExplicitProtocolAndAnExactCredentialPair() {
        using namespace nuclearboat::sdk::application;
        const QByteArray key(64, 'b');
        ManagedRoutePlan plan{
            2, 2, 1, 2, {{2, "127.0.0.1", 1080, {}, {}, ManagedPasswordProtocol::Socks5}}};
        auto fields = [&](const ReadMemberCredentials& read = {}) {
            auto bytes = control::compilePlan(key, plan, read);
            return QJsonDocument::fromJson(bytes)
                .object()
                .value("proxies")
                .toArray()
                .at(0)
                .toObject();
        };
        auto anon = fields();
        QVERIFY(anon.value("type") == "socks5" && !anon.contains("username") &&
                !anon.contains("password"));
        auto& member = plan.members.front();
        member.authentication = {1};
        QVERIFY(fields().isEmpty());
        QVERIFY(fields([](const auto&, const auto& sink) {
                    sink("demo", {});
                    return true;
                }).isEmpty());
        QVERIFY(fields([](const auto&, const auto& sink) {
                    sink("demo", "\xe4\xb8");
                    return true;
                }).isEmpty());
        QVERIFY(fields([](const auto&, const auto& sink) {
                    sink("demo", "\xef\xbb\xbfuser");
                    return true;
                }).isEmpty());
        auto auth = fields([](const auto&, const auto& sink) {
            sink("demo", "fixture");
            return true;
        });
        QVERIFY(auth.value("type") == "socks5" && auth.value("username") == "demo" &&
                auth.value("password") == "fixture");
        member.authentication.clear();
        member.passwordProtocol = static_cast<ManagedPasswordProtocol>(11);
        QVERIFY(fields().isEmpty());
    }

    void unverifiedOrMismatchedHttpDelayCannotUseTheChannel() {
        using namespace nuclearboat::sdk::application;
        constexpr std::uint16_t port = 8180;
        const QByteArray secret(64, 'a');
        const auto check = [&](ProbeTask task, std::uint16_t target, LatencyStatus status,
                               std::stop_token stop = {}) {
            const auto reply =
                std::async(std::launch::async, [&] {
                    return control::measureHttpDelay({port, secret, [] { return false; }, 8181},
                                                     task, target, stop);
                }).get();
            QVERIFY(reply.identity == task.identity && !reply.latencyMs);
            QCOMPARE(reply.latencyStatus, status);
        };
        auto task = manualHttp();
        check(task, 8182, LatencyStatus::Unavailable);
        std::stop_source cancelled;
        cancelled.request_stop();
        check(task, 8182, LatencyStatus::Cancelled, cancelled.get_token());
        task.deadline = std::chrono::steady_clock::now() - 1ms;
        check(task, 8182, LatencyStatus::Timeout);
        // 拒绝命中任何控制或数据入口的目标。身份不符时连归属核查都不应触发。
        std::atomic_int checks{};
        auto reject = [&](ProbeTask input, std::uint16_t target) {
            const auto result = std::async(std::launch::async, [&] {
                                    return control::measureHttpDelay({port, secret,
                                                                      [&] {
                                                                          ++checks;
                                                                          return false;
                                                                      },
                                                                      8181},
                                                                     input, target, {});
                                }).get();
            QVERIFY(result.identity == input.identity && !result.latencyMs &&
                    result.latencyStatus == LatencyStatus::Unavailable);
        };
        reject(manualHttp(), 0);
        reject(manualHttp(), port);
        reject(manualHttp(), 8181);
        task = manualHttp();
        task.target.host = "unexpected.invalid";
        reject(task, 8182);
        task = manualHttp();
        task.identity.nodeId = "8";
        reject(task, 8182);
        task = manualHttp();
        task.identity.purpose = ProbePurpose::Fallback;
        reject(task, 8182);
        task.identity.purpose = ProbePurpose::ActiveExit;
        task.identity.generation = 42;
        reject(task, 8182);
        task = manualHttp();
        task.identity.method = ProbeMethod::Tcp;
        reject(task, 8182);
        QCOMPARE(checks.load(), 0);
    }

    void vlessOptionsNeverBecomeHttpCredentials() {
        using namespace nuclearboat::sdk::application;
        const QByteArray secret(64, 's');
        ManagedRoutePlan plan{
            2,
            2,
            1,
            2,
            {{2, "localhost", 443, {10}, ManagedVlessOptions{true, true, false, true, false}}}};
        auto read = [](const auto&, const auto& sink) {
            sink({}, "e3ad4f94-d093-4f09-a89f-4a6ac2526ede");
            return true;
        };
        auto data = control::compilePlan(secret, plan, read);
        auto fields =
            QJsonDocument::fromJson(data).object().value("proxies").toArray().first().toObject();
        QVERIFY(fields.value("type") == "vless" && fields.contains("uuid") &&
                !fields.contains("password") && !fields.contains("username"));
        QVERIFY(fields.value("flow") == "xtls-rprx-vision" && !fields.contains("packet-encoding") &&
                !fields.contains("xudp"));
        QVERIFY(fields.value("tls").toBool() && fields.value("tfo").toBool() &&
                !fields.value("udp").toBool(true));
        plan.members[0].vless->tls = false;
        QVERIFY(control::compilePlan(secret, plan, read).isEmpty());
        plan.members[0].vless->vision = false;
        plan.members[0].authentication.clear();
        QVERIFY(control::compilePlan(secret, plan, read).isEmpty());
    }

    void onlyOneControlledUpstreamMayUseTheTestListener() {
        using namespace nuclearboat::sdk::application;
        ManagedRoutePlan plan{3, 3, 1, 2, {{2, "remote.test", 8080}}};
        QVERIFY(!ManagedControl::forRouting({}, plan, {}, 8011));
        plan.members.front().host = "127.0.0.1";
        QVERIFY(!ManagedControl::forRouting({}, plan, {}, 8080));
        QVERIFY(!ManagedControl::forRouting({}, plan, {}, 80));
        QVERIFY(ManagedControl::forRouting({}, plan, {}, 8011));
        plan.members.push_back({3, "127.0.0.1", 8081});
        QVERIFY(!ManagedControl::forRouting({}, plan, {}, 8011));
    }

    void planPinsStableNamesAndRejectsBrokenAuthentication() {
        using namespace nuclearboat::sdk::application;
        const QByteArray secret(64, 's');
        ManagedRoutePlan plan{7, 3, 1, 7, {{2, "::1", 8080}, {7, "localhost", 3128, {42}}}};
        QVERIFY(control::compilePlan(secret, plan, {}).isEmpty());
        QVERIFY(
            control::compilePlan(secret, plan, [](const auto&, auto&) { return true; }).isEmpty());
        QVERIFY(control::compilePlan(secret, plan, [](const auto&, const auto& sink) {
                    sink("a", "b");
                    sink("a", "b");
                    return true;
                }).isEmpty());
        auto read = [](const auto&, const auto& sink) {
            sink("a", "test-credential");
            return true;
        };
        const auto object =
            QJsonDocument::fromJson(control::compilePlan(secret, plan, read)).object();
        const auto entries = object.value("proxies").toArray();
        QCOMPARE(entries.size(), 2);
        QVERIFY(!entries[0].toObject().contains("username"));
        QVERIFY(entries[1].toObject().value("password") == "test-credential");
        auto group = object.value("proxy-groups").toArray().first().toObject();
        QCOMPARE(group.value("proxies").toArray(), (QJsonArray{"REJECT", "nb-2", "nb-7"}));
        QCOMPARE(group.value("default-selected").toString(), "nb-7");
        QCOMPARE(group.value("empty-fallback").toString(), "REJECT");
        QCOMPARE(object.value("rules").toArray(), QJsonArray{"MATCH,NB-SELECT"});
        QVERIFY(!object.value("profile").toObject().value("store-selected").toBool(true));
        plan.selectedId = 4;
        QVERIFY(control::compilePlan(secret, plan, read).isEmpty());
        plan.selectedId = 2;
        plan.members.back().id = 2;
        QVERIFY(control::compilePlan(secret, plan, read).isEmpty());
        plan.members.clear();
        QVERIFY(!ManagedControl::forRouting({}, plan, read));
    }

    void preflightAndReloadUseExplicitSeparableDefaults() {
        using namespace nuclearboat::sdk::application;
        for (const auto member : {ControlMember::Drop, ControlMember::Pass}) {
            auto plan = control::candidatePlan(QByteArray(64, 'a'), {member, 300});
            auto object = QJsonDocument::fromJson(plan).object();
            QCOMPARE(object["mixed-port"].toInt(-1), 0);
            QVERIFY(!object["allow-lan"].toBool(true));
            auto groups = object["proxy-groups"].toArray();
            QCOMPARE(groups.size(), 2);
            for (const auto& value : groups)
                QVERIFY(!value.toObject().contains("disable-udp"));
            auto selection = groups[0].toObject();
            QCOMPARE(selection["proxies"].toArray().first().toString(), "REJECT");
            QCOMPARE(selection["default-selected"].toString(),
                     member == ControlMember::Drop ? "REJECT-DROP" : "PASS");
            QCOMPARE(groups[1].toObject()["proxies"].toArray(), QJsonArray{"NB-SELECT"});
            QCOMPARE(object["rules"].toArray(), QJsonArray{"MATCH,NB-SELECT"});
        }
    }

    void advertisedAddressMustBeCompleteAndExactlyLoopback() {
        using control::advertisedPort;
        const std::string start = "RESTful API listening at: ";
        QCOMPARE(advertisedPort(start + "127.0.0.1:65535\n").value_or(0), 65535);
        for (auto* value : {"127.0.0.1:0\n", "127.0.0.1:42", "127.0.0.1:422x\n",
                            "127.0.0.1:65536\n", "0.0.0.0:42\n", "[::1]:42\n", "localhost:80\n"})
            QVERIFY(!advertisedPort(start + value));
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        ManagedControl service(std::filesystem::path(directory.path().toStdWString()));
        QCOMPARE(service.launch(0), nuclearboat::sdk::application::ControlResult::Rejected);
        QCOMPARE(service.launch(1), nuclearboat::sdk::application::ControlResult::Rejected);
        QVERIFY(!service.activeService() && !service.listenersAccountedFor({1, 1234}));
    }

    void unexpectedVersionOrParentEnvironmentFailsClosed() {
        const std::string version =
            "Mihomo Meta v1.19.32-halfclose.1 windows amd64 with go1.26.8 build\n";
        QVERIFY(inspection::validVersion(version + "Use tags: with_gvisor\n"));
        QVERIFY(!inspection::validVersion(version + "Use tags: with_gvisor_extra\n"));
        QVERIFY(!inspection::validVersion(version + "Use tags: with_gvisor, other\n"));
        QVERIFY(!inspection::validVersion("invalid" + version + "Use tags: with_gvisor\n"));
        using namespace std::string_literals;
        const auto allowed =
            L"APPDATA=a\0LOCALAPPDATA=a\0SystemRoot=b\0TEMP=a\0TMP=a\0USERPROFILE=a\0"s;
        QVERIFY(inspection::restrictedEnvironment(allowed));
        QVERIFY(!inspection::restrictedEnvironment(
            L"APPDATA=a\0DISABLE_SYSTEM_CA=1\0LOCALAPPDATA=a\0SystemRoot=b\0"
            L"TEMP=a\0TMP=a\0USERPROFILE=a\0"s));
        QVERIFY(!inspection::restrictedEnvironment(allowed + L"HTTP_PROXY=x\0"s));
        QVERIFY(!inspection::restrictedEnvironment(L"CLASH_HOME_DIR=x\0"s + allowed));
        QVERIFY(!inspection::restrictedEnvironment(allowed.substr(1)));
    }

    void invalidImagesUnexpectedOrderAndOccupiedDirectoriesLaunchNothing() {
        using namespace nuclearboat::sdk::application;
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto root = std::filesystem::path(directory.path().toStdWString());
        const auto file = root / L"other.exe";
        QVERIFY(!IsolatedCore::matchesPinnedImage(file));
        std::ofstream(file) << "unrelated";
        QVERIFY(!IsolatedCore::matchesPinnedImage(file));
        for (const auto& path : {root, file, root / L"missing", std::filesystem::path(L".")}) {
            IsolatedCore core(path);
            QCOMPARE(core.inspect(InspectionPurpose::IsolatedStartup),
                     InspectionResult::WrongOrder);
            QCOMPARE(core.inspect(InspectionPurpose::Preflight), InspectionResult::WrongOrder);
            QCOMPARE(core.inspect(InspectionPurpose::Version), InspectionResult::InvalidDirectory);
            QCOMPARE(core.inspect(InspectionPurpose::Version), InspectionResult::WrongOrder);
            QVERIFY(!core.active());
            QCOMPARE(core.metrics().created, 0u);
        }
    }

    void onlyManagedListenerInSameGenerationIsEligible() {
        ControlEndpoint endpoint{"127.0.0.1", 4321, 7, 6, true};
        QVERIFY(validateControlEndpoint(endpoint) == ErrorCode::Unconfirmed);
        endpoint.listenerGeneration = 7;
        QVERIFY(!validateControlEndpoint(endpoint));
        endpoint.host = "192.0.2.1";
        QVERIFY(validateControlEndpoint(endpoint) == ErrorCode::InvalidInput);
        endpoint.host = "127.0.0.1";
        endpoint.managedOwnerVerified = false;
        QVERIFY(validateControlEndpoint(endpoint) == ErrorCode::Unconfirmed);
    }

    void processExitCannotConfirmOutstandingWrites() {
        using nuclearboat::sdk::application::CoreState;
        CoreObservation observation{true, false, true};
        ProxyCoreInspection core(observation);
        QCOMPARE(core.inspectCore(), CoreState::Busy);
        observation.writesSettled = true;
        QCOMPARE(core.inspectCore(), CoreState::Idle);
    }
};

QTEST_GUILESS_MAIN(ProxyCoreTests)
#include "proxy-core.unit-tests.moc"
