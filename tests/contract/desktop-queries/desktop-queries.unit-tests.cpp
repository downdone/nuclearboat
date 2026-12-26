// U30-1 至 U30-5 · 受控单次交付，按身份配对并验证统计范围，预览不回传输入。
#include "desktop-queries.hpp"

#include <QtTest/QTest>

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

using namespace nuclearboat::contract;

template <class T>
concept ContainsHost = requires(T input) { input.host; };

// U30-1、U30-2 · 显式交付模拟下一轮调度，无事件订阅。实际分派见 B05。
class DeferredQueries final : public DesktopQueries {
public:
    static constexpr SdkInstanceId instance{31};
    std::vector<RequestResult> results;

    QueryHandle runQuery(GetDesktopSnapshot query,
                         std::function<void(SnapshotReply)> receive) override {
        SnapshotReply reply{query.queryId, instance, DesktopSnapshot{instance, 12}};
        if (!query.validEnvelope()) {
            reply.result = invalidInput();
        }
        return defer(std::move(reply), std::move(receive));
    }

    QueryHandle runQuery(GetRequestResult query,
                         std::function<void(RequestResultReply)> receive) override {
        RequestResultReply reply{query.queryId, instance,
                                 RequestResult{query.requestId, RequestStatus::unknown}};
        if (!query.validEnvelope()) {
            reply.result = invalidInput();
        } else if (query.sdkInstanceId != instance) {
            reply.result = RequestResult{query.requestId, RequestStatus::instanceChanged};
        } else if (auto it = std::ranges::find(results, query.requestId, &RequestResult::requestId);
                   it != results.end()) {
            reply.result = *it;
        }
        return defer(std::move(reply), std::move(receive));
    }

    void deliver() {
        for (auto& entry : std::exchange(pending_, {})) {
            if (auto callback = std::exchange(*entry, {})) {
                callback();
            }
        }
    }

private:
    static PublicError invalidInput() {
        return {"INPUT.INVALID", "validate", false, "reload", OperationId{4}};
    }

    QueryHandle runQuery(GetNodeDetails query,
                         std::function<void(NodeDetailsReply)> receive) override {
        return defer(NodeDetailsReply{query.queryId, instance, invalidInput()}, std::move(receive));
    }
    QueryHandle runQuery(PreviewImport, std::function<void(PreviewReply)>) override {
        QTest::qFail("Unexpected import preview", __FILE__, __LINE__);
        return {};
    }

    template <class Reply> QueryHandle defer(Reply reply, std::function<void(Reply)> receive) {
        const auto id = reply.queryId;
        auto entry = std::make_shared<std::function<void()>>(
            [reply = std::move(reply), receive = std::move(receive)]() mutable {
                receive(std::move(reply));
            });
        pending_.push_back(entry);
        return {id, [entry] { *entry = {}; }};
    }

    std::vector<std::shared_ptr<std::function<void()>>> pending_;
};

class DesktopQueriesTest : public QObject {
    Q_OBJECT
private slots:
    void trafficQueriesBindTheInstanceAndDefaultToUnavailable() {
        static_assert(!std::is_same_v<TrafficStatsReply, ActivityLogReply>);
        static_assert(!std::is_same_v<TrafficStatsReply, QueryReply<DomainRoutePrediction>>);
        DeferredQueries fallback;
        DesktopQueries& queries = fallback;
        for (const auto range : {TrafficRange::today, TrafficRange::lastSevenDays}) {
            GetTrafficStats query{QueryId{8}, DeferredQueries::instance, range};
            QVERIFY(query.validEnvelope());
            unsigned calls{};
            auto handle = queries.runQuery(query, [&](TrafficStatsReply reply) {
                ++calls;
                QVERIFY(reply.protocolVersion.supported() && reply.queryId == query.queryId &&
                        reply.sdkInstanceId == query.sdkInstanceId);
                const auto* stats = std::get_if<TrafficStats>(&reply.result);
                QVERIFY(stats && stats->valid() && !stats->available && stats->range == range &&
                        stats->buckets.empty());
            });
            handle.cancel();
            QCOMPARE(calls, 1u);
            query.protocolVersion.major = 2;
            QVERIFY(!query.validEnvelope());
        }
        QVERIFY((!GetTrafficStats{QueryId{}, DeferredQueries::instance}.validEnvelope()));
        QVERIFY((!GetTrafficStats{QueryId{7}, SdkInstanceId{}}.validEnvelope()));
        const auto unknown = static_cast<TrafficRange>(2);
        QVERIFY((!GetTrafficStats{QueryId{8}, DeferredQueries::instance, unknown}.validEnvelope()));
        QVERIFY(!TrafficStats{unknown}.valid());
        TrafficStats unavailable{TrafficRange::today};
        unavailable.startUtcHour = 24;
        QVERIFY(!unavailable.valid());
        unavailable.startUtcHour = 0;
        unavailable.utcOffsetHours = 8;
        QVERIFY(!unavailable.valid());
        unavailable.utcOffsetHours = 0;
        unavailable.uploadBytes = 1;
        QVERIFY(!unavailable.valid());
        unavailable.uploadBytes = 0;
        unavailable.buckets.resize(24);
        QVERIFY(!unavailable.valid());
    }

    void trafficPointsMustStartAtLocalMidnightAndMatchTheRange() {
        for (const auto range : {TrafficRange::today, TrafficRange::lastSevenDays}) {
            TrafficStats stats{range, true};
            const auto count = range == TrafficRange::today ? 24u : 7u;
            stats.buckets.resize(count);
            for (const auto offset : {-13, -12, -8, 0, 8, 14, 15}) {
                stats.utcOffsetHours = offset;
                stats.startUtcHour = static_cast<std::uint64_t>(2400 - offset);
                QCOMPARE(stats.valid(), offset >= -12 && offset <= 14);
                ++stats.startUtcHour;
                QVERIFY(!stats.valid());
            }
            stats.utcOffsetHours = 0;
            stats.startUtcHour = UINT64_MAX - UINT64_MAX % 24;
            QVERIFY(!stats.valid());
            stats.startUtcHour = 0;
            QVERIFY(stats.valid());
            stats.buckets.resize(count - 1);
            QVERIFY(!stats.valid());
            stats.buckets.resize(count + 1);
            QVERIFY(!stats.valid());
        }
    }

    void trafficTotalsDistinguishUnknownMeasuredZeroAndPartialGaps() {
        TrafficStats stats{TrafficRange::lastSevenDays, true, 2392, 8};
        stats.buckets.resize(7);
        stats.buckets[1] = {0, 0, false, true};
        stats.buckets[2] = {0, 0, true, false};
        stats.buckets[3] = {3, 4, true, true};
        stats.buckets[4] = {5, 9, true, false};
        stats.uploadBytes = 8;
        stats.downloadBytes = 13;
        QVERIFY(stats.valid());
        ++stats.downloadBytes;
        QVERIFY(!stats.valid());
        --stats.downloadBytes;
        --stats.uploadBytes;
        QVERIFY(!stats.valid());
        ++stats.uploadBytes;
        stats.buckets[3].measured = false;
        QVERIFY(!stats.valid());
        stats.buckets[3].gap = false;
        QVERIFY(!stats.valid());
        stats.buckets[3] = {UINT64_MAX, 0, true, false};
        stats.buckets[4] = {0, UINT64_MAX, true, false};
        stats.uploadBytes = stats.downloadBytes = UINT64_MAX;
        QVERIFY(stats.valid());
        stats.buckets.back() = {1, 0, true, false};
        stats.uploadBytes = 0;
        QVERIFY(!stats.valid());
        stats.buckets.back() = {0, 1, true, false};
        stats.uploadBytes = UINT64_MAX;
        stats.downloadBytes = 0;
        QVERIFY(!stats.valid());
    }

    void typedActivityPagesHaveSeparateCategoryBounds() {
        ListProxyLogs proxy{QueryId{2}, SdkInstanceId{1}};
        QVERIFY(proxy.validEnvelope());
        proxy.protocolVersion.major = 2;
        QVERIFY(!proxy.validEnvelope());
        ListDnsLogs dns{QueryId{1}, SdkInstanceId{2}, 0, 101};
        QVERIFY(!dns.validEnvelope());
        ActivityLogPage page{LogCategory::dns, false};
        QVERIFY(page.valid());
        page.available = true;
        page.clearToken = ClearToken{1};
        QVERIFY(!page.valid());
        page.available = false;
        page.rows.push_back({123, ActivityResult::resolved, 1});
        QVERIFY(!page.valid());
        page.available = true;
        QVERIFY(page.valid());
        page.category = LogCategory::proxy;
        QVERIFY(!page.valid());
        page.rows.front().result = ActivityResult::direct;
        QVERIFY(page.valid());
        const GetRequestResult query{QueryId{1}, SdkInstanceId{2}, RequestId{4}};
        RequestResult missing{query.requestId, RequestStatus::unknown};
        missing.clearedLogCount = 0;
        QVERIFY(!validRequestResultReply(query, {query.queryId, query.sdkInstanceId, missing}));
        page.rows.front().durationMs = 3600001;
        QVERIFY(!page.valid());
    }

    void predictionsBindBothVersionsAndNeverEchoTheInput() {
        PredictDomainRoute query{
            QueryId{3},         SdkInstanceId{8},   1,
            CatalogRevision{2}, RuntimeRevision{3}, "https://demo.invalid/path"};
        QVERIFY(query.validEnvelope());
        query.destination = std::string(4097, 'a');
        QVERIFY(!query.validEnvelope());
        query.destination = "demo.invalid";
        query.runtimeRevision = {};
        QVERIFY(!query.validEnvelope());
        DomainRoutePrediction result{
            1, CatalogRevision{2},     RuntimeRevision{3},    RouteMode::proxy,
            1, PredictedRoute::direct, PredictedRoute::proxy, "demo.invalid"};
        QVERIFY(result.valid());
        result.routeMode = RouteMode::profile;
        QVERIFY(!result.valid());
        result.host = "demo.invalid/path";
        result.routeMode = RouteMode::proxy;
        QVERIFY(!result.valid());
        result.host.clear();
        result.ruleLine = 0;
        result.effective = result.matched = PredictedRoute::unknown;
        QVERIFY(result.valid());
    }

    void profileQueryBindsInstanceVersionAndTarget() {
        GetRoutingProfile request{QueryId{8}, SdkInstanceId{3}, 4, CatalogRevision{9}};
        QVERIFY(request.validEnvelope());
        request.profileId = 0;
        QVERIFY(!request.validEnvelope());
        request.profileId = 4;
        request.catalogRevision = {};
        QVERIFY(!request.validEnvelope());
    }

    void connectionDetailsRequireGeneration() {
        GetConnectionDetails input{QueryId{1}, SdkInstanceId{2}, {}};
        QVERIFY(!input.validEnvelope());
        input.runtimeGeneration = RuntimeGeneration{3};
        QVERIFY(input.validEnvelope());
        ConnectionDetails current{NodeId{7}, NodeId{7}, input.runtimeGeneration};
        ConnectionDetails direct{NodeId{8}, {}, input.runtimeGeneration, RouteMode::direct};
        QVERIFY(!direct.activeNodeId && direct.selectedNodeId.valid());
        QVERIFY(!current.previousNodeId);
        current.previousNodeId = NodeId{4};
        const auto captured = current;
        current.previousNodeId.reset();
        QVERIFY(captured.previousNodeId == NodeId{4});
        input.sdkInstanceId = {};
        QVERIFY(!input.validEnvelope());
    }
    void subscriptionPreviewInputHasOnlyBoundedOptionsAndOneHttpsAddress() {
        static_assert(
            std::is_same_v<std::variant_alternative_t<9, ImportSource>, SubscriptionSource>);
        PreviewImport request{QueryId{1}, SdkInstanceId{8}};
        request.source = SubscriptionSource{"", "https://fixture.invalid/feed", "", ""};
        auto& [name, url, agent, filter, limit] = std::get<SubscriptionSource>(*request.source);
        QVERIFY(request.validPayload() && !request.isManualHttp() && !request.passwordFields() &&
                !request.demoConflictPolicy() && limit == 500);
        request.host = "another.invalid";
        QVERIFY(!request.validPayload());
        request.host.clear();
        request.remark = "second name";
        QVERIFY(!request.validPayload());
        request.remark.clear();
        name.assign(128, 'N');
        agent.assign(256, '~');
        filter.assign(128, 'F');
        limit = 1;
        QVERIFY(request.validPayload());
        for (auto* field : {&name, &agent, &filter}) {
            *field += 'x';
            QVERIFY(!request.validPayload());
            field->pop_back();
            field->front() = '\0';
            QVERIFY(!request.validPayload());
            field->front() = 'A';
        }
        for (auto invalid : {0u, 501u}) {
            limit = invalid;
            QVERIFY(!request.validPayload());
        }
        limit = 500;
        agent = "非 ASCII";
        QVERIFY(!request.validPayload());
        agent = "Fixture/1.0";
        filter = "东京";
        name = "Local";
        QVERIFY(request.validPayload());
        for (const auto* bad :
             {"", "http://fixture.invalid/", "https://u@fixture.invalid",
              "https://fixture.invalid/#fragment", "https://fixture.invalid/%0d"}) {
            url = bad;
            QVERIFY(!request.validPayload());
        }
    }

    void subscriptionSummaryNeverSharesTheDemoOrProfileTokenSpace() {
        ImportPreview value{};
        value.subscription = SubscriptionPreview{PreviewToken{3ull << 62}, "Fixture", 1};
        auto& [token, name, count] = *value.subscription;
        QVERIFY(value.validSubscription() && !value.validDemoNodeList() &&
                !value.validRoutingProfile());
        count = 500;
        QVERIFY(value.validSubscription());
        for (auto size : {0u, 501u}) {
            count = size;
            QVERIFY(!value.validSubscription());
        }
        count = 1;
        for (auto id : {0ull, 1ull, 1ull << 62, 2ull << 62}) {
            token = PreviewToken{id};
            QVERIFY(!value.validSubscription());
        }
        token = PreviewToken{3ull << 62};
        for (const auto* bad : {"", " ", "a\nb", "https://fixture.invalid/"}) {
            name = bad;
            QVERIFY(!value.validSubscription());
        }
        name = "Fixture";
        value.token = PreviewToken{1};
        QVERIFY(!value.validSubscription());
        value.token = {};
        value.routingProfile = RoutingProfilePreview{PreviewToken{1ull << 62}, "A.conf", 1, 12};
        QVERIFY(!value.validSubscription() && !value.validRoutingProfile());
        value.routingProfile.reset();
        value.demoNodeCount = 1;
        value.demoList = DemoListSummary{PreviewToken{2ull << 62}, 1, 0, 0, 0};
        QVERIFY(!value.validSubscription() && !value.validDemoNodeList());
        value.demoList->token = token;
        value.subscription.reset();
        QVERIFY(!value.validDemoNodeList());
    }

    void remoteProfileNameAndHttpsAddressAreExclusivePreviewInputs() {
        static_assert(
            std::is_same_v<std::variant_alternative_t<8, ImportSource>, RemoteRoutingProfile>);
        PreviewImport request{QueryId{1}, SdkInstanceId{8}};
        request.source = RemoteRoutingProfile{"Work", "https://fixture.invalid/rules"};
        auto& [name, url] = std::get<RemoteRoutingProfile>(*request.source);
        QVERIFY(request.validPayload() && !request.isManualHttp() && !request.passwordFields() &&
                !request.demoConflictPolicy());
        request.port = 443;
        QVERIFY(!request.validPayload());
        request.port = 0;
        request.host = "mixed.invalid";
        QVERIFY(!request.validPayload());
        request.host.clear();
        request.remark = "mixed";
        QVERIFY(!request.validPayload());
        request.remark.clear();
        for (auto text : {"", "   ", "dir/Work", "dir\\Work", "x:y", "x\t", "x\xff",
                          "https://fixture.invalid"}) {
            name = text;
            QVERIFY(!request.validPayload());
        }
        name.assign(123, 'W');
        name += ".conf";
        QVERIFY(request.validPayload());
        name += 'W';
        QVERIFY(!request.validPayload());
        name = "出差";
        for (auto text : {"",
                          "file:///fixture",
                          "http://fixture.invalid/",
                          "https://",
                          "https:///file",
                          "https://?key",
                          "https://user@fixture.invalid/list",
                          "https://fixture.invalid/#",
                          "https://fixture.invalid/bad path",
                          "https://fixture.invalid/\r\n",
                          "https://fixture.invalid/\\",
                          "https://fixture.invalid/%",
                          "https://fixture.invalid/%zz",
                          "https://fixture.invalid/%0D",
                          "https://fixture.invalid/%5c",
                          "https://fixture.invalid/\xed\xa0\x80",
                          "https://:443/file",
                          "https://fixture.invalid:",
                          "https://fixture.invalid:0/file",
                          "https://fixture.invalid:65536",
                          "https://fixture.invalid:p",
                          "https://[::1",
                          "https://[::1]extra"}) {
            url = text;
            QVERIFY(!request.validPayload());
        }
        url = "HTTPS://[::1]:443/配置?key=@value%20ok";
        QVERIFY(request.validPayload());
        url += '\0';
        QVERIFY(!request.validPayload());
        url = "https://fixture.invalid:65535/";
        url.resize(4096, 'x');
        QVERIFY(request.validPayload());
        url += 'x';
        QVERIFY(!request.validPayload());
    }

    void newRoutingProfileFieldsAreBoundedAndExclusive() {
        PreviewImport request{QueryId{1}, SdkInstanceId{8}};
        request.source = NewRoutingProfile{"Work", "MATCH,PROXY"};
        QVERIFY(request.validPayload() && !request.isManualHttp() && !request.passwordFields() &&
                !request.demoConflictPolicy());
        request.host = "host.invalid";
        QVERIFY(!request.validPayload());
        request.host.clear();
        auto& input = std::get<NewRoutingProfile>(*request.source);
        input.name.assign(128, 'x');
        input.rules.assign(32 * 1024, 'A');
        QVERIFY(request.validPayload());
        input.rules += 'A';
        QVERIFY(!request.validPayload());
        input.rules = "MATCH,DIRECT";
        input.name += 'x';
        QVERIFY(!request.validPayload());
        for (auto name : {"", "   ", "../a", "a\\b", "invalid\nname"}) {
            input.name = name;
            QVERIFY(!request.validPayload());
        }
        input.name = "Work";
        input.rules.clear();
        QVERIFY(!request.validPayload());
        input.rules = std::string("x\0y", 3);
        QVERIFY(!request.validPayload());
    }

    void routingProfilePreviewDoesNotExposeManualOrDemoCredentials() {
        ImportPreview value{};
        value.routingProfile =
            RoutingProfilePreview{PreviewToken{1ull << 62}, "Work.conf", 512, 32 * 1024};
        QVERIFY(value.validRoutingProfile() && !value.validDemoNodeList());
        auto& profile = *value.routingProfile;
        for (auto token : {1ull, 1ull << 63, 3ull << 62}) {
            profile.token = PreviewToken{token};
            QVERIFY(!value.validRoutingProfile());
        }
        profile.token = PreviewToken{1ull << 62};
        profile.ruleCount = 513;
        QVERIFY(!value.validRoutingProfile());
        profile.ruleCount = 1;
        ++profile.sizeBytes;
        QVERIFY(!value.validRoutingProfile());
        profile.sizeBytes = 11;
        value.token = PreviewToken{1};
        QVERIFY(!value.validRoutingProfile());
        value.token = {};
        value.demoNodeCount = 1;
        value.demoList = DemoListSummary{PreviewToken{1ull << 63}, 1, 0, 0, 0};
        QVERIFY(!value.validRoutingProfile() && !value.validDemoNodeList());
    }

    void anonymousHttpWithFastOpenUsesAnExplicitTransportField() {
        PreviewImport request{QueryId{5}, SdkInstanceId{42}};
        request.source = ManualPasswordNode{"test.invalid", 8080, {}, {}, {}};
        QVERIFY(!request.validPayload());
        auto& input = std::get<ManualPasswordNode>(*request.source);
        input.tcpFastOpen = true;
        QVERIFY(request.validPayload() && request.isManualHttp());
        input.username = "demo";
        QVERIFY(!request.validPayload());
        input.password = "fixture";
        QVERIFY(request.validPayload());
    }
    void passwordProtocolCannotBeInferredFromMissingFields() {
        PreviewImport request{QueryId{5}, SdkInstanceId{42}};
        request.source =
            ManualPasswordNode{"test.invalid", 1080, {}, {}, {}, PasswordProtocol::Socks5};
        QVERIFY(request.validPayload() && !request.isManualHttp());
        auto& input = std::get<ManualPasswordNode>(*request.source);
        input.username = "demo";
        QVERIFY(!request.validPayload());
        input.password = "fixture";
        QVERIFY(request.validPayload());
        input.passwordProtocol = PasswordProtocol::ShadowsocksAes128Gcm;
        QVERIFY(!request.validPayload());
        input.username.clear();
        QVERIFY(request.validPayload() && !request.isManualHttp());
        input.password.clear();
        QVERIFY(!request.validPayload());
        input.password = "fixture";
        input.certificateName = "edge.example";
        QVERIFY(!request.validPayload());
        input.passwordProtocol = PasswordProtocol::TrojanTls;
        QVERIFY(request.validPayload() && !request.isManualHttp());
        input.username = "unsupported";
        QVERIFY(!request.validPayload());
        input.username.clear();
        input.password.clear();
        QVERIFY(!request.validPayload());
        input.password = "fixture";
        input.passwordProtocol = static_cast<PasswordProtocol>(7);
        QVERIFY(!request.validPayload());
    }

    void vlessIsSeparateFromHttpAndRequiresARealTargetForReuse() {
        PreviewImport query{QueryId{1}, SdkInstanceId{2}};
        ManualVless manual{"demo.invalid", 443, "A", {}, {}};
        query.source = manual;
        QVERIFY(!query.isManualHttp() && !query.validPayload());
        manual.edit = ManualVless::Target{NodeId{1}, CatalogRevision{3}, false};
        query.source = manual;
        QVERIFY(query.validPayload());
        manual.options.tls = false;
        manual.certificateName = "edge.example";
        query.source = manual;
        QVERIFY(!query.validPayload());
        manual.options.tls = true;
        query.source = manual;
        QVERIFY(query.validPayload());
        manual.options.xudp = true;
        query.source = manual;
        QVERIFY(!query.validPayload());
        manual.options = {false, true};
        query.source = manual;
        QVERIFY(!query.validPayload());
    }
    void anEditNeverFallsBackToAnAppend() {
        PreviewImport query{QueryId{1}, SdkInstanceId{2}};
        EditHttpNode edit{NodeId{3}, CatalogRevision{4}, {"demo.invalid", 8080, "A", {}, {}}, true};
        query.source = edit;
        QVERIFY(query.isManualHttp() && query.validPayload());
        query.host = "demo.invalid";
        QVERIFY(!query.validPayload());
        query.host.clear();
        edit.fields.password = "only-one";
        query.source = edit;
        QVERIFY(!query.validPayload());
        edit.fields.username = "user";
        edit.revision = CatalogRevision{};
        query.source = edit;
        QVERIFY(!query.validPayload());
    }

    void detailsRequireRevisionAndStableIdentity() {
        static_assert(!ContainsHost<NodeDetails>);
        GetNodeDetails input{QueryId{2}, SdkInstanceId{4}, CatalogRevision{7}, NodeId{8}};
        QVERIFY(input.validEnvelope());
        input.nodeId = {};
        QVERIFY(!input.validEnvelope());
        input.nodeId = NodeId{8};
        input.catalogRevision = {};
        QVERIFY(!input.validEnvelope());
    }
    void authenticatedHttpCannotFallBackToOldEndpoint() {
        PreviewImport query{QueryId{1}, SdkInstanceId{3}};
        query.source = AuthenticatedHttp{"proxy.invalid", 65535, "A", "demo", "sample"};
        QVERIFY(query.validPayload() && query.isManualHttp());
        query.host = "other.invalid";
        QVERIFY(!query.validPayload());
        query.host.clear();
        auto& input = std::get<AuthenticatedHttp>(*query.source);
        input.username = "test:user";
        QVERIFY(!query.validPayload());
        input.username = "test";
        for (auto password :
             {std::string{}, std::string(129, 'p'), std::string("a\0b", 3), std::string("a\rb")}) {
            input.password = password;
            QVERIFY(!query.validPayload());
        }
        input.password = std::string(128, 'p');
        QVERIFY(query.validPayload());
        input.port = 0;
        QVERIFY(!query.validPayload());
    }
    void firstSnapshotDeliversOneTypedReplyWithoutSubscription() {
        static_assert(std::is_same_v<decltype(SnapshotReply::result),
                                     std::variant<DesktopSnapshot, PublicError>>);
        for (const auto version : {ProtocolVersion{1, 0}, ProtocolVersion{2, 0}}) {
            DeferredQueries fixture;
            DesktopQueries& queries = fixture;
            std::vector<SnapshotReply> replies;
            const GetDesktopSnapshot query{QueryId{7}, version};
            auto handle = queries.runQuery(
                query, [&](SnapshotReply reply) { replies.push_back(std::move(reply)); });
            QVERIFY(handle.queryId() == query.queryId && replies.empty());
            fixture.deliver();
            fixture.deliver();
            QCOMPARE(replies.size(), 1u);
            const auto& reply = replies.front();
            QVERIFY(reply.queryId == query.queryId && reply.sdkInstanceId == SdkInstanceId{31});
            QVERIFY(reply.protocolVersion.supported());
            if (version.major == 1) {
                const auto* snapshot = std::get_if<DesktopSnapshot>(&reply.result);
                QVERIFY(snapshot && snapshot->sdkInstanceId == reply.sdkInstanceId);
                QCOMPARE(snapshot->eventSequence, 12u);
            } else {
                const auto* error = std::get_if<PublicError>(&reply.result);
                QVERIFY(error && error->valid() && !error->requestId);
            }
        }
    }

    void concurrentLookupsKeepTheirTargetsAndOnlyCancelTheirOwnWait() {
        DeferredQueries fixture;
        RequestResult measure{RequestId{1}, RequestStatus::pending, OperationKind::testNodeLatency,
                              true};
        measure.batchId = BatchId{7};
        measure.targetNodeIds = {NodeId{41}, NodeId{42}};
        RequestResult refresh{RequestId{2}, RequestStatus::pending,
                              OperationKind::refreshAllNodeSubscriptions, false};
        refresh.batchId = BatchId{8};
        fixture.results = {refresh, measure};
        const GetRequestResult first{QueryId{51}, fixture.instance, measure.requestId};
        const GetRequestResult second{QueryId{52}, fixture.instance, refresh.requestId};
        std::vector<RequestResultReply> replies;
        auto receive = [&](RequestResultReply reply) { replies.push_back(std::move(reply)); };
        auto firstHandle = fixture.runQuery(first, receive);
        auto secondHandle = fixture.runQuery(second, receive);
        auto abandoned = fixture.runQuery(
            GetRequestResult{QueryId{53}, fixture.instance, measure.requestId}, receive);
        abandoned.cancel();
        abandoned.cancel();
        QVERIFY(replies.empty());
        fixture.results.clear();
        fixture.deliver();
        firstHandle.cancel();
        secondHandle.cancel();
        fixture.deliver();
        QCOMPARE(replies.size(), 2u);
        auto testReply = std::ranges::find(replies, first.queryId, &RequestResultReply::queryId);
        auto updateReply = std::ranges::find(replies, second.queryId, &RequestResultReply::queryId);
        QVERIFY(testReply != replies.end() && validRequestResultReply(first, *testReply));
        QVERIFY(updateReply != replies.end() && validRequestResultReply(second, *updateReply));
        auto& measured = std::get<RequestResult>(testReply->result);
        auto& refreshed = std::get<RequestResult>(updateReply->result);
        QVERIFY(measured.operationKind == OperationKind::testNodeLatency &&
                measured.batchId == measure.batchId && measured.cancellable &&
                measured.targetNodeIds == measure.targetNodeIds);
        QVERIFY(refreshed.operationKind == OperationKind::refreshAllNodeSubscriptions &&
                refreshed.batchId == refresh.batchId && !refreshed.cancellable &&
                refreshed.targetNodeIds.empty() && !refreshed.targetSubscriptionId);
        measured.targetNodeIds.clear();
        refreshed.batchId.reset();
        QVERIFY(!validRequestResultReply(first, *testReply));
        QVERIFY(!validRequestResultReply(second, *updateReply));
    }

    void lookupSeparatesExecutionFromUnavailableHistoryAndInstanceChanges() {
        const GetRequestResult query{QueryId{21}, DeferredQueries::instance, RequestId{9}};
        const PublicError failure{"RUNTIME.UNCONFIRMED", "apply",        false, "reload",
                                  OperationId{61},       query.requestId};
        for (const auto status :
             {RequestStatus::pending, RequestStatus::succeeded, RequestStatus::failed,
              RequestStatus::cancelled, RequestStatus::expired, RequestStatus::unknown,
              RequestStatus::instanceChanged}) {
            RequestResult result{query.requestId, status};
            if (status == RequestStatus::pending) {
                result.operationKind = OperationKind::refreshNodeSubscription;
                result.targetSubscriptionId = SubscriptionId{12};
            } else if (status == RequestStatus::failed) {
                result.error = failure;
            }
            const auto actual =
                status == RequestStatus::instanceChanged ? SdkInstanceId{99} : query.sdkInstanceId;
            RequestResultReply reply{query.queryId, actual, result};
            QVERIFY(validRequestResultReply(query, reply));
            const bool terminal = status == RequestStatus::succeeded ||
                                  status == RequestStatus::failed ||
                                  status == RequestStatus::cancelled;
            QCOMPARE(result.validTerminal(), terminal);
            auto& malformed = std::get<RequestResult>(reply.result);
            if (status == RequestStatus::failed) {
                malformed.error.reset();
            } else {
                malformed.error = failure;
            }
            QVERIFY(!validRequestResultReply(query, reply));
            reply.result = result;
            reply.sdkInstanceId =
                actual == query.sdkInstanceId ? SdkInstanceId{99} : query.sdkInstanceId;
            QVERIFY(!validRequestResultReply(query, reply));
        }
    }

    void lookupNeverInfersAnExportFromAStaleOrPendingReply() {
        const GetRequestResult query{QueryId{2}, SdkInstanceId{3}, RequestId{4}};
        RequestResult result{query.requestId};
        result.nodeListExport = NodeListExportSummary{3, 124};
        for (auto status :
             {RequestStatus::unknown, RequestStatus::expired, RequestStatus::instanceChanged}) {
            result.status = status;
            const auto instance =
                status == RequestStatus::instanceChanged ? SdkInstanceId{7} : query.sdkInstanceId;
            QVERIFY(!validRequestResultReply(query, {query.queryId, instance, result}));
        }
        result.operationKind = OperationKind::exportNodeList;
        result.status = RequestStatus::pending;
        QVERIFY(!validRequestResultReply(query, {query.queryId, query.sdkInstanceId, result}));
        result.status = RequestStatus::succeeded;
        QVERIFY(validRequestResultReply(query, {query.queryId, query.sdkInstanceId, result}));
        result.nodeListExport.reset();
        QVERIFY(!validRequestResultReply(query, {query.queryId, query.sdkInstanceId, result}));
    }

    void lookupRequiresValidQueryInstanceRequestAndReplyIdentities() {
        static_assert(!std::is_convertible_v<RequestId, QueryId>);
        const GetRequestResult query{QueryId{5}, SdkInstanceId{6}, RequestId{7}, {1, 20}};
        QVERIFY(query.validEnvelope());
        RequestResultReply reply{query.queryId,
                                 query.sdkInstanceId,
                                 RequestResult{query.requestId, RequestStatus::unknown},
                                 {1, 50}};
        QVERIFY(validRequestResultReply(query, reply));
        for (const auto invalid :
             {GetRequestResult{{}, query.sdkInstanceId, query.requestId},
              GetRequestResult{query.queryId, {}, query.requestId},
              GetRequestResult{query.queryId, query.sdkInstanceId, {}},
              GetRequestResult{query.queryId, query.sdkInstanceId, query.requestId, {2, 0}}}) {
            QVERIFY(!invalid.validEnvelope());
            QVERIFY(!validRequestResultReply(invalid, reply));
        }
        reply.queryId = QueryId{8};
        QVERIFY(!validRequestResultReply(query, reply));
        reply.queryId = query.queryId;
        reply.protocolVersion = {2, 0};
        QVERIFY(!validRequestResultReply(query, reply));
        reply.protocolVersion = {};
        std::get<RequestResult>(reply.result).requestId = RequestId{8};
        QVERIFY(!validRequestResultReply(query, reply));
        reply.result = PublicError{"INPUT.INVALID", "query", false, "reload", OperationId{3}};
        QVERIFY(validRequestResultReply(query, reply));
        std::get<PublicError>(reply.result).requestId = query.requestId;
        QVERIFY(!validRequestResultReply(query, reply));
    }

    void previewResponseIsIndependentAndOmitsEndpoint() {
        static_assert(ContainsHost<PreviewImport> && !ContainsHost<ImportPreview>);
        static_assert(!std::is_convertible_v<PreviewReply, SnapshotReply>);
        PreviewImport query{QueryId{2}, SdkInstanceId{1}, "local.invalid", 8080, "节点 A"};
        QVERIFY(query.validEnvelope() && query.validPayload() && query.isManualHttp());
        PreviewReply reply{query.queryId, query.sdkInstanceId,
                           ImportPreview{PreviewToken{6}, query.remark}};
        query.remark.clear();
        QVERIFY(reply.queryId == QueryId{2} && reply.sdkInstanceId == SdkInstanceId{1});
        const auto& preview = std::get<ImportPreview>(reply.result);
        QVERIFY(preview.token == PreviewToken{6} && preview.name == "节点 A");
        QVERIFY(!preview.demoNodeCount && !preview.demoList && !preview.validDemoNodeList());
    }

    void demoListSampleAcceptsOnlyAConflictPolicy() {
        static_assert(!std::is_constructible_v<DemoListSample, FileToken>);
        static_assert(!std::is_constructible_v<DemoListSample, std::string>);
        const auto [policy] = DemoListSample{};
        QCOMPARE(policy, NodeListConflictPolicy::skip);
        PreviewImport query{QueryId{3}, SdkInstanceId{7}};
        for (const auto selected :
             {NodeListConflictPolicy::skip, NodeListConflictPolicy::overwriteProtocol,
              NodeListConflictPolicy::autoRename}) {
            query.source = DemoListSample{selected};
            QVERIFY(query.validPayload() && !query.isManualHttp() && !query.passwordFields());
            QVERIFY(query.demoConflictPolicy() == selected);
        }
        query.source = DemoListSample{static_cast<NodeListConflictPolicy>(99)};
        QVERIFY(!query.validPayload());
        query.source = DemoListSample{};
        query.host = "device.invalid";
        QVERIFY(!query.validPayload());
        query.host.clear();
        query.remark = "file.json";
        QVERIFY(!query.validPayload());
    }

    void demoNodeListCannotCarryManualCandidateOrRawName() {
        ImportPreview value{{}, {}, 1};
        QVERIFY(!value.validDemoNodeList());
        value.demoList = DemoListSummary{PreviewToken{9}, 1, 0, 0, 0};
        QVERIFY(!value.validDemoNodeList());
        value.demoList->token = PreviewToken{1ull << 63};
        QVERIFY(value.validDemoNodeList());
        value.demoNodeCount = 500;
        QVERIFY(!value.validDemoNodeList());
        value.demoList->skipped = 499;
        QVERIFY(value.validDemoNodeList());
        value.demoList->renamed = 2;
        QVERIFY(!value.validDemoNodeList());
        value.demoList->renamed = 1;
        QVERIFY(value.validDemoNodeList());
        value.demoList->added = 0xffffffffu;
        value.demoList->overwritten = 2;
        QVERIFY(!value.validDemoNodeList());
        value.demoList->added = 1;
        value.demoList->overwritten = 0;
        value.token = PreviewToken{2};
        QVERIFY(!value.validDemoNodeList());
        value.token = {};
        value.name = "file-name";
        QVERIFY(!value.validDemoNodeList());
        value.name.clear();
        value.demoNodeCount = 501;
        value.demoList->skipped = 500;
        QVERIFY(!value.validDemoNodeList());
        value.demoNodeCount = 0;
        value.demoList = DemoListSummary{PreviewToken{1ull << 63}, 0, 0, 0, 0};
        QVERIFY(!value.validDemoNodeList());
        value.demoNodeCount.reset();
        QVERIFY(!value.validDemoNodeList());
    }

    void previewRequiresOneSourceWithItsOwnAuthorization() {
        static_assert(!std::is_constructible_v<NodeListFile, WriteToken>);
        static_assert(!std::is_constructible_v<RoutingProfileFile, PreviewToken>);
        static_assert(!std::is_constructible_v<NodeListFile, ClearToken>);
        static_assert(!std::is_constructible_v<ImportSource, std::string>);
        PreviewImport query{QueryId{2}, SdkInstanceId{1}};
        QVERIFY(!query.validPayload());
        query.source = RoutingProfileFile{FileToken{4}};
        QVERIFY(query.validPayload() && !query.isManualHttp());
        query.source = RoutingProfileFile{};
        QVERIFY(!query.validPayload());
        query.source = NodeListFile{FileToken{5}};
        QVERIFY(query.validPayload() && !query.isManualHttp());
        query.remark = "manual";
        QVERIFY(!query.validPayload());
        query.remark.clear();
        auto& list = std::get<NodeListFile>(*query.source);
        QVERIFY(list.conflictPolicy == NodeListConflictPolicy::skip);
        list.conflictPolicy = NodeListConflictPolicy::autoRename;
        QVERIFY(query.validPayload());
        list.conflictPolicy = NodeListConflictPolicy::overwriteProtocol;
        QVERIFY(query.validPayload());
        list.fileToken = {};
        QVERIFY(!query.validPayload());
        query.source = SubscriptionReplacement{SubscriptionId{9}, "https://example.invalid/sub"};
        QVERIFY(query.validPayload() && !query.isManualHttp());
        query.host = "local.invalid";
        query.port = 8080;
        QVERIFY(!query.validPayload() && !query.isManualHttp());
        query.host.clear();
        query.port = 0;
        query.source = SubscriptionReplacement{{}, "https://example.invalid/sub"};
        QVERIFY(!query.validPayload());
        query.source = SubscriptionReplacement{SubscriptionId{1}, "https://example.invalid/sub"};
        QVERIFY(!query.validPayload());
        for (auto url : {"", "http://example.invalid/sub", "https://account@example.invalid/",
                         "file:///local", "https://", "https:///missing-host"}) {
            query.source = SubscriptionReplacement{SubscriptionId{9}, url};
            QVERIFY(!query.validPayload());
        }
    }

    void queryHandleOwnsOneCancellation() {
        static_assert(!std::is_copy_constructible_v<QueryHandle>);
        int count = 0;
        QueryHandle original{QueryId{3}, [&] { ++count; }};
        QueryHandle transferred = std::move(original);
        original.cancel();
        QCOMPARE(count, 0);
        QCOMPARE(transferred.queryId().value, 3u);
        transferred.cancel();
        transferred.cancel();
        QCOMPARE(count, 1);
    }

    void queryAndRequestAreIndependent() {
        GetRequestResult request{QueryId{4}, SdkInstanceId{5}, RequestId{6}};
        RequestResultReply reply{request.queryId, request.sdkInstanceId,
                                 RequestResult{request.requestId, RequestStatus::expired}};
        request.requestId = RequestId{9};
        const auto& result = std::get<RequestResult>(reply.result);
        QCOMPARE(reply.queryId.value, 4u);
        QCOMPARE(result.requestId.value, 6u);
        QVERIFY(result.status == RequestStatus::expired && !result.error);
        static_assert(!std::is_convertible_v<RequestResultReply, SnapshotReply>);
    }
};

QTEST_APPLESS_MAIN(DesktopQueriesTest)
#include "desktop-queries.unit-tests.moc"
