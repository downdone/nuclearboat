// U19 · 校验规则边界、启用引用和授权回退时的样本选择。
// 隔离输入，按同目录 unit-cases 分支核对，CTest 运行。
#include "route-policy.hpp"

#include <QtTest/QTest>

#include <string>
#include <string_view>
#include <vector>

using namespace nuclearboat::sdk::domain;

class RoutePolicyTests : public QObject {
    Q_OBJECT
private slots:
    void fallbackRequiresARealGenerationAndTarget() {
        const std::vector<NodeId> eligible{{"a"}};
        FallbackPolicy policy{true, "home", 0, 1, 100, 20};
        std::vector<FallbackSample> samples{
            {eligible[0], "home", 0, 1, 90, SamplePurpose::VerifiedFallback, 9}};
        QVERIFY(!chooseFallback(policy, eligible, samples));
        policy.runtimeGeneration = samples[0].runtimeGeneration = 2;
        policy.probeTargetId = samples[0].probeTargetId = 0;
        QVERIFY(!chooseFallback(policy, eligible, samples));
    }

    void simulatedNetworkUsesExactlyItsMapping() {
        std::array<RouteOverride, 3> modes{};
        for (std::size_t i = 0; i < 3; ++i) {
            for (auto mode :
                 {RouteOverride::proxy, RouteOverride::direct, RouteOverride::profile}) {
                modes[i] = mode;
                QVERIFY(sceneRoute(i, modes) == mode);
                QVERIFY(sceneRoute((i + 1) % 3, modes) == RouteOverride::profile);
            }
        }
        modes[1] = static_cast<RouteOverride>(3);
        QVERIFY(!sceneRoute(1, modes) && !sceneRoute(3, modes));
    }

    void predictionKeepsOnlyTheCanonicalHostOfAnUnambiguousDestination() {
        for (const auto* destination :
             {"Api.Office.Example", "api.office.example.", "http://api.office.example:1",
              "HTTPS://API.Office.Example:65535/path?next=other.invalid#fragment",
              "https://api.office.example?target=user@other.invalid"})
            QVERIFY(routingHost(destination) == "api.office.example");
        for (const auto* invalid : {"",
                                    " host.local",
                                    "host.local/path",
                                    "host.local:443",
                                    "https:///path",
                                    "ftp://host.local",
                                    "http://user:pass@host.local",
                                    "https://@host.local",
                                    "https://bad%2elocal",
                                    "https://host.local\\other",
                                    "http://host.local:",
                                    "https://host.local:0",
                                    "http://host.local:65536",
                                    "https://host.local:80x",
                                    "https://host.local:80:90",
                                    "127.0.0.1",
                                    "http://[::1]",
                                    "http://0x7f000001",
                                    "https://例子.local",
                                    "host..local",
                                    "-bad.local",
                                    "https://host.local\n"})
            QVERIFY(!routingHost(invalid));
        constexpr char embeddedNull[] = "api.local\0.other";
        QVERIFY(!routingHost(std::string_view{embeddedNull, sizeof(embeddedNull) - 1}));
        std::string destination = "https://api.local/";
        destination.resize(4096, 'x');
        QVERIFY(routingHost(destination) == "api.local");
        destination.push_back('x');
        QVERIFY(!routingHost(destination));
    }

    void routeOverridesAreSeparateFromTheFirstMatchingRule() {
        for (auto action : {RuleAction::proxy, RuleAction::direct, RuleAction::reject}) {
            QVERIFY(effectiveRoute(action, RouteOverride::profile) == action);
            QVERIFY(effectiveRoute(action, RouteOverride::proxy) == RuleAction::proxy);
            QVERIFY(effectiveRoute(action, RouteOverride::direct) == RuleAction::direct);
        }
        QVERIFY(!effectiveRoute(RuleAction::direct, static_cast<RouteOverride>(99)));
        QVERIFY(!effectiveRoute(static_cast<RuleAction>(99), RouteOverride::direct));
    }

    void activeProfileMatchesOrderedDomainsAndSuffixBoundaries() {
        constexpr auto rules =
            "DOMAIN,api.demo.invalid,REJECT\r\nDOMAIN-SUFFIX,Demo.invalid,DIRECT\nMATCH,PROXY\n";
        QCOMPARE(evaluateProfile(rules, "API.demo.invalid"),
                 (RouteDecision{1, RuleAction::reject}));
        QCOMPARE(evaluateProfile(rules, "demo.invalid"), (RouteDecision{2, RuleAction::direct}));
        QCOMPARE(evaluateProfile(rules, "a.b.demo.invalid"),
                 (RouteDecision{2, RuleAction::direct}));
        QCOMPARE(evaluateProfile(rules, "baddemo.invalid"), (RouteDecision{3, RuleAction::proxy}));
        QVERIFY(!evaluateProfile("DOMAIN,a.test,DIRECT\nbad", "a.test"));
        QVERIFY(!evaluateProfile(rules, "https://a.test"));
    }
    void orderedRulesEndInExactlyOneMatchAndAcceptOnlyKnownActions() {
        QVERIFY(parseRoutingRules(builtinRoutingRules) == 1);
        QVERIFY(parseRoutingRules("MATCH,DIRECT") == 1);
        QVERIFY(parseRoutingRules("DOMAIN,gw.example,DIRECT\r\nDOMAIN-SUFFIX,example,PROXY\r\n"
                                  "MATCH,REJECT\r\n") == 3);
        for (const auto* bad :
             {"", "\n", "MATCH,REJECT\r", "MATCH, DIRECT", "MATCH,x,PROXY", "MATCH,PROXY\n\n",
              "MATCH,DIRECT\nMATCH,PROXY", "match,DIRECT", "MATCH,UNKNOWN",
              "DOMAIN,a.example,DIRECT", "MATCH,PROXY\nDOMAIN,example,DIRECT"})
            QVERIFY(!parseRoutingRules(bad));
        for (const auto* bad :
             {"DOMAIN,,DIRECT", "DOMAIN,-host,PROXY", "DOMAIN,host..a,REJECT", "DOMAIN,a,b,DIRECT",
              "DOMAIN,https://host,PROXY", "DOMAIN,a,proxy", "DOMAIN,127.0.0.1,DIRECT",
              "DOMAIN,2001:db8::1,DIRECT", "DOMAIN-SUFFIX,*.example,PROXY", "IP-CIDR,host,REJECT",
              "# comment"})
            QVERIFY(!parseRoutingRules(std::string{bad} + "\nMATCH,PROXY"));
    }

    void ruleBudgetIncludesMatchAndAllLineEndings() {
        std::string rules;
        const auto row = "DOMAIN," + std::string(49, 'a') + ",DIRECT\n";
        for (int i = 0; i < 510; ++i)
            rules += row;
        rules += "DOMAIN," + std::string(50, 'a') + "." + std::string(50, 'b') + ",DIRECT\n";
        rules += builtinRoutingRules;
        QCOMPARE(rules.size(), 32768u);
        QVERIFY(parseRoutingRules(rules) == 512);
        rules.insert(7, "a");
        QVERIFY(!parseRoutingRules(rules));
        rules.clear();
        for (int i = 0; i < 512; ++i)
            rules += "DOMAIN,a,DIRECT\n";
        rules += builtinRoutingRules;
        QVERIFY(!parseRoutingRules(rules));
    }

    void activeRuleIsIndependentOfDefaultAndMustBeKnown() {
        RoutingReferences refs;
        refs.defaultId = "other";
        QVERIFY(builtinFinalRoute(refs, 1) == FinalRoute::SelectedProxy);
        refs.enabledId = "other";
        QVERIFY(!builtinFinalRoute(refs, 1));
        refs.enabledId = "builtin";
        refs.revision = 2;
        QVERIFY(!builtinFinalRoute(refs, 2));
    }

    void tiesRespectAuthorizedOrderAndFreshness() {
        const std::vector<NodeId> eligible{{"a"}, {"b"}, {"c"}};
        FallbackPolicy policy{true, "home", 1, 4, 100, 20};
        const std::vector<FallbackSample> samples{
            {eligible[2], "office", 1, 4, 90, SamplePurpose::VerifiedFallback, 1},
            {eligible[1], "home", 1, 4, 90, SamplePurpose::VerifiedFallback, 20},
            {eligible[0], "home", 1, 4, 80, SamplePurpose::VerifiedFallback, 20}};
        QVERIFY(chooseFallback(policy, eligible, samples) == eligible[0]);
        policy.nowMs = 101;
        QVERIFY(chooseFallback(policy, eligible, samples) == eligible[1]);
        policy.nowMs = 111;
        QVERIFY(!chooseFallback(policy, eligible, samples));
    }

    void latestTimeoutSupersedesEarlierSuccess() {
        const std::vector<NodeId> eligible{{"a"}};
        const FallbackPolicy policy{true, "home", 1, 4, 100, 20};
        const std::vector<FallbackSample> samples{
            {eligible[0], "home", 1, 4, 95, SamplePurpose::VerifiedFallback, {}},
            {eligible[0], "home", 1, 4, 80, SamplePurpose::VerifiedFallback, 20}};
        QVERIFY(!chooseFallback(policy, eligible, samples));
    }
};

QTEST_APPLESS_MAIN(RoutePolicyTests)
#include "route-policy.unit-tests.moc"
