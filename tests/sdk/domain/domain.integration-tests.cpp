// I7-1、I7-3 · 同名新身份不继承旧样本。域名按有序规则和显式模式判定。
// CTest 使用受控观察值，不启动外部进程或访问系统设置。
#include "proxy-catalog.hpp"
#include "route-policy.hpp"

#include <QtTest/QTest>

#include <string_view>
#include <vector>

using namespace nuclearboat::sdk::domain;

class DomainTests : public QObject {
    Q_OBJECT
private slots:
    void normalizedHostsMatchOnlyTheOrderedRulesOfTheGivenProfile() {
        constexpr auto home = "DOMAIN-SUFFIX,local,DIRECT\nDOMAIN-SUFFIX,cn,DIRECT\nMATCH,PROXY";
        constexpr auto work = "DOMAIN-SUFFIX,local,DIRECT\nDOMAIN,blocked.office.example,REJECT\n"
                              "DOMAIN-SUFFIX,office.example,DIRECT\nMATCH,PROXY";
        const auto check = [](std::string_view source, std::string_view input,
                              RouteDecision expected) {
            const auto host = routingHost(input);
            QVERIFY(host && validRoutingDomain(*host));
            const auto hit = evaluateProfile(source, *host);
            QVERIFY(hit && *hit == expected);
            QVERIFY(effectiveRoute(hit->action, RouteOverride::profile) == expected.action);
        };
        for (auto rules : {home, work})
            check(rules, "http://Printer.Local:8080/", {1, RuleAction::direct});
        check(home, "https://Portal.CN/path", {2, RuleAction::direct});
        check(home, "api.office.example", {3, RuleAction::proxy});
        check(work, "portal.cn", {4, RuleAction::proxy});
        check(work, "blocked.office.example", {2, RuleAction::reject});
        check(work, "https://api.office.example", {3, RuleAction::direct});
        check(work, "notoffice.example", {4, RuleAction::proxy});
        check(builtinRoutingRules, "printer.local", {1, RuleAction::proxy});
        QVERIFY(!evaluateProfile("IP-CIDR,invalid,DIRECT\nMATCH,PROXY", "api.office.example"));
    }

    void retainedIdentitiesOutliveCandidateBuffer() {
        const std::vector<NodeId> original{{"old"}, {"stable"}};
        const auto diff = [&] {
            const std::vector<NodeId> candidate{{"stable"}, {"new"}};
            return compareCatalog({CatalogAction::Refresh, false, original, candidate, {}, {}});
        }();
        QCOMPARE(diff.requirement, ChangeRequirement::Ready);
        const FallbackPolicy policy{true, "home", 1, 4, 100, 20};
        const std::vector<FallbackSample> samples{
            {original[0], "home", 1, 4, 90, SamplePurpose::VerifiedFallback, 1},
            {original[1], "home", 1, 4, 90, SamplePurpose::VerifiedFallback, 20}};
        QVERIFY(chooseFallback(policy, diff.retained, samples) == original[1]);
    }
};

QTEST_APPLESS_MAIN(DomainTests)
#include "domain.integration-tests.moc"
