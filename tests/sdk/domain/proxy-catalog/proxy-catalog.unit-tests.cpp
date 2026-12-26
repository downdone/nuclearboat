// U18 · 校验演示字段，按稳定 ID 判定真实目录差异，拒绝隐式替换选中或实际出口。
// 隔离输入，按同目录 unit-cases 分支核对，CTest 运行。
#include "proxy-catalog.hpp"
#include "demo-list-merge.hpp"
#include "demo-node-fields.hpp"
#include "subscription-nodes.hpp"

#include <QtTest/QTest>

#include <string>

using namespace nuclearboat::sdk::domain;

class ProxyCatalogTests : public QObject {
    Q_OBJECT
private slots:
    void subscriptionIdentityIgnoresNamesOrderAndPasswordButPreservesAccount() {
        using Protocol = SubscriptionProtocol;
        std::vector<SubscriptionMember> previous{
            {7, Protocol::Http, "EDGE.invalid", 80, "User"},
            {8, Protocol::Socks5, "edge.invalid", 80, "User"},
            {9, Protocol::Http, "edge.invalid", 80, "user"},
            {10, Protocol::Vless, "secure.invalid", 443, "E3AD4F94-D093-4F09-A89F-4A6AC2526EDE"}};
        std::vector<SubscriptionNode> incoming{
            {"Secure", Protocol::Vless, "secure.invalid", 443, "",
             "e3ad4f94-d093-4f09-a89f-4a6ac2526ede"},
            {"Renamed", Protocol::Http, "edge.invalid", 80, "user", "changed"},
            {"Renamed", Protocol::Http, "edge.invalid", 80, "User", "new"},
            {"New", Protocol::Http, "edge.invalid", 81, "User", "new"}};
        const auto ids = retainedSubscriptionIds(previous, incoming, 7, 10);
        QVERIFY(ids && *ids == (std::vector<std::uint64_t>{10, 9, 7, 0}));
        QVERIFY(!retainedSubscriptionIds(previous, incoming, 8, 10));
        QVERIFY(!retainedSubscriptionIds(previous, incoming, 7, 8));
        QVERIFY(!retainedSubscriptionIds(previous, {}, 7, 8));
        QVERIFY(retainedSubscriptionIds(previous, incoming, 42, 42));
        incoming.push_back(incoming.back());
        incoming.back().name = "Same endpoint";
        QVERIFY(!retainedSubscriptionIds(previous, incoming, 7, 10));
        incoming.pop_back();
        previous.push_back({11, Protocol::Http, "edge.invalid", 80, "User"});
        QVERIFY(!retainedSubscriptionIds(previous, incoming, 7, 10));
        previous.clear();
        incoming.clear();
        QVERIFY(*ids == (std::vector<std::uint64_t>{10, 9, 7, 0}));
    }

    void certificateNameRequiresAnExplicitAsciiDnsIdentity() {
        QVERIFY(validCertificateName("edge-1.Example"));
        const auto prefix = std::string(63, 'a') + ".";
        const auto boundary = prefix + prefix + prefix + std::string(61, 'z');
        QVERIFY(validCertificateName(boundary));
        QVERIFY(!validCertificateName(boundary + "z"));
        QVERIFY(!validCertificateName(std::string(64, 'a') + ".test"));
        for (auto name : {"", "local", "edge..test", ".test", "a.test.", "a.-b", "a-.test",
                          "*.test", "例.test", "127.0.0.1", "a.test:443", "a.test\n"})
            QVERIFY(!validCertificateName(name));
    }
    void renamedSubscriptionRequiresANewCanonicalPublicName() {
        QVERIFY(renamedSubscriptionGroup("Office", "　新 组　") == "新 组");
        QVERIFY(renamedSubscriptionGroup("Office", "Off ice") == "Off ice");
        const auto maxName = std::string(125, 'n') + "字";
        QVERIFY(renamedSubscriptionGroup("Office", maxName) == maxName);
        QVERIFY(!renamedSubscriptionGroup("Office", maxName + 'x'));
        for (const auto* bad :
             {"", "　", "\u202f", "Office", " office ", "OFFICE", "Local", "local nodes", "本地",
              "本地节点", "本地组", "A\nB", "A\xff", "https://source.invalid/sub", "token=fixture",
              "user@host", "Bearer fixture", "e3ad4f94-d093-4f09-a89f-4a6ac2526ede"})
            QVERIFY(!renamedSubscriptionGroup("Office", bad));
        for (const auto* hidden : {"\u00ad", "\u061c", "本地\u061c", "Of\u00adfice", "Office\u061c",
                                   "Lo\u00adcal nodes"}) {
            QVERIFY(!renamedSubscriptionGroup("Office", hidden));
            QVERIFY(!validSubscriptionOptions(hidden, "", 500));
            QVERIFY(!subscriptionGroupName(hidden));
            QVERIFY(validStoredSubscriptionName(hidden));
            QVERIFY(renamedSubscriptionGroup(hidden, "Work") == "Work");
        }
        QVERIFY(subscriptionNameConflicts("\u061c　Of\u00adfice \u061c", "OFFICE"));
        QVERIFY(!subscriptionNameConflicts("\u061c", ""));
        QVERIFY(!subscriptionNameConflicts("Of\u00ad fice", "Office"));
        QVERIFY(!validStoredSubscriptionName(""));
        QVERIFY(!validStoredSubscriptionName(" Office "));
    }

    void subscriptionOptionsKeepLocalNamesAndSensitiveTextOutOfTheSummary() {
        QVERIFY(validSubscriptionOptions("", "", 500));
        QVERIFY(subscriptionGroupName("　Group A ") == "Group A");
        QVERIFY(sameSubscriptionName("Group A", "GROUP a"));
        QVERIFY(!sameSubscriptionName("节点 A", "节点A"));
        QVERIFY(validSubscriptionOptions(std::string(128, 'n'), std::string(128, 'f'), 1));
        QVERIFY(!validSubscriptionOptions(std::string(129, 'n'), "", 1));
        QVERIFY(!validSubscriptionOptions("", std::string(129, 'f'), 1));
        QVERIFY(!validSubscriptionOptions("", "", 0));
        QVERIFY(!validSubscriptionOptions("", "", 501));
        QVERIFY(!validSubscriptionOptions("A", "bad\nfilter", 1));
        for (const auto* bad :
             {"  ", " 本地 ", "本地节点", "LOCAL", "Local Nodes", "A\nB", "A\xff", "A\xe2\x80\xae",
              "https://fixture.invalid/key", "user@host", "token=fixture", "Bearer fixture",
              "key e3ad4f94-d093-4f09-a89f-4a6ac2526ede"})
            QVERIFY(!validSubscriptionOptions(bad, "", 500));
    }

    void subscriptionsAcceptOnlyValidatedFlatNodesAndKeepRawOrder() {
        const auto result = parseSubscriptionNodes(
            "proxies:\r\n"
            "  - name: 'A''s node'\r\n"
            "    type: http\r\n"
            "    server: fixture.invalid\r\n"
            "    port: 8080\r\n"
            "    username: 'user'\r\n"
            "    password: \"one, two\\\"!\"\r\n"
            "  - {name: '节点,二', type: socks5, server: '2001:db8::1', port: 1080, udp: false}\n"
            "  - {name: Secure, type: vless, server: host, port: 443, network: tcp, tls: true, "
            "flow: xtls-rprx-vision, tfo: true, uuid: e3ad4f94-d093-4f09-a89f-4a6ac2526ede}");
        QVERIFY(result && result->size() == 3);
        const auto& first = result->at(0);
        QVERIFY(first.name == "A's node" && first.protocol == SubscriptionProtocol::Http &&
                first.port == 8080 && first.username == "user" && first.password == "one, two\"!");
        const auto& second = result->at(1);
        QVERIFY(second.name == "节点,二" && second.protocol == SubscriptionProtocol::Socks5 &&
                second.host == "2001:db8::1" && second.username.empty() && second.password.empty());
        const auto& third = result->at(2);
        QVERIFY(third.protocol == SubscriptionProtocol::Vless && third.tls && third.vision &&
                third.tcpFastOpen && third.password == "e3ad4f94-d093-4f09-a89f-4a6ac2526ede");
        QVERIFY(
            parseSubscriptionNodes("proxies:\n- name: A\n  server: host\n  port: 1\n  type: http"));
    }

    void feedExtractsOnlyAnUnambiguousProxyList(){
        const std::string feed="mixed-port: 9080\n# test\nproxies:\n  - {name: A, server: host, type: http, port: 80}\n"
            "proxy-groups:\n  - name: ignored\nrules:\n  - MATCH,DIRECT\n";
        const auto nodes=parseSubscriptionFeed(feed);
        QVERIFY(nodes && nodes->size()==1 && nodes->front().port==80);
        QVERIFY(!parseSubscriptionFeed(feed+feed));
        QVERIFY(!parseSubscriptionFeed("providers:\n  proxies:\n    - {name: A, server: host, type: http, port: 80}"));
        QVERIFY(!parseSubscriptionFeed(feed+"---\nproxies:\n"));
    }
    void subscriptionsRejectAliasesNestedStructuresAmbiguousKeysAndMalformedValues() {
        const std::string good = "  - {name: A, type: http, server: host, port: 80}\n";
        for (const auto* bad :
             {"", "proxies:", "proxies: []", "proxy-groups:\n  - {}\n", "proxies:\n  - *alias\n",
              "proxies:\n  - &anchor\n",
              "proxies:\n  - name: A\n    server: [x]\n    port: 1\n    type: http",
              "proxies:\n  - name: A\n   server: host\n    type: http\n    port: 1",
              "proxies:\n\t- {name: a, type: http, server: host, port: 1}"})
            QVERIFY(!parseSubscriptionNodes(bad));
        for (const auto* row :
             {"proxies:",
              "rules: []",
              "  - {name: a, type: http, port: 1}",
              "  - {name: A, type: http, server: x, port: 1, port: 2}",
              "  - {name: *x, type: http, server: x, port: 1}",
              "  - {name: !tag X, type: http, server: x, port: 1}",
              "  - {name: 'x, type: http, server: x, port: 1}",
              "  - {name: [x], type: http, server: x, port: 1}",
              "  - {name: '\u202f　', type: http, server: x, port: 1}",
              "  - {name: '\xff', type: http, server: x, port: 1}",
              "  - {name: a-secret, type: http, server: x, port: 1, username: u, password: secret}",
              "  - {name: e3ad4f94-d093-4f09-a89f-4a6ac2526ede, type: http, server: x, port: 1}",
              "  - {name: A, type: http, server: x, port: 1, opts: {x: 1}}",
              "  - {name: a, type: http, server: x, port: 0}",
              "  - {name: a, type: http, server: x, port: 65536}",
              "  - {name: a, type: http, server: x, port: 80x}",
              "  - {name: a, type: http, server: https://x, port: 80}",
              "  - {name: a, type: trojan, server: x, port: 443}",
              "  - {name: a, type: http, server: x, port: 80,}",
              "    extra: value"})
            QVERIFY(!parseSubscriptionNodes("proxies:\n" + good + row));
    }

    void subscriptionsNeverSilentlyDropAuthenticationOrChangeTransport() {
        const auto node = [](std::string fields) {
            return parseSubscriptionNodes("proxies:\n- {name: A, server: host, port: 443, " +
                                          fields + "}");
        };
        const std::string vless = "type: vless, uuid: e3ad4f94-d093-4f09-a89f-4a6ac2526ede";
        QVERIFY(node(vless));
        QVERIFY(node("type: socks5, username: user, password: pass"));
        for (const auto* bad :
             {"type: http, username: user", "type: http, password: pass",
              "type: http, username: '', password: ''", "type: http, tls: true",
              "type: http, username: 'x:y', password: pass", "type: socks5, udp: true",
              "type: socks5, uuid: id", "type: socks5, skip-cert-verify: true", "type: vless",
              "type: vless, uuid: 00000000-0000-0000-0000-000000000000"})
            QVERIFY(!node(bad));
        for (const auto* bad : {", network: ws", ", flow: xtls-rprx-vision", ", tls: yes",
                                ", tls: true, flow: unknown", ", xudp: true", ", udp: true",
                                ", username: user, password: pass"})
            QVERIFY(!node(vless + bad));
    }

    void subscriptionsBoundEverySourceBeforeFiltering() {
        const std::string row = "- {name: node, type: http, server: host, port: 80}\n";
        std::string input = "proxies:\n";
        for (int i = 0; i < 500; ++i)
            input += row;
        const auto full = parseSubscriptionNodes(input);
        QVERIFY(full && full->size() == 500);
        QVERIFY(!parseSubscriptionNodes(input + row));
        input.resize(1024 * 1024, ' ');
        QVERIFY(parseSubscriptionNodes(input));
        QVERIFY(!parseSubscriptionNodes(input + ' '));
        std::stop_source cancel;
        cancel.request_stop();
        QVERIFY(!parseSubscriptionNodes(input, cancel.get_token()));
    }

    void profileNameIsLocalCanonicalAndBoundedIncludingTheExtension() {
        QVERIFY(newProfileName("　工作 A ") == "工作 A.conf");
        QVERIFY(newProfileName("工作 A  .CONF") == "工作 A.conf");
        QVERIFY(sameProfileName("工作 a.conf", "工作 A.conf"));
        QVERIFY(!sameProfileName("工作 A.conf", "工作A.conf"));
        const auto stem = std::string(120, 'a') + "字";
        QVERIFY(newProfileName(stem) == stem + ".conf");
        QVERIFY(!newProfileName(stem + "x"));
        QVERIFY(!newProfileName(std::string{"A\0B", 3}));
        for (const auto* invalid :
             {"", "　", ".conf", ".", "..", "a.", "Default", "default.conf", "DEFAULT　.CoNf",
              "dir/a", "..\\a", "C:a", "a*", "a|b", "a?", "A\n", "A\x80", "A\xe2\x80\xae"})
            QVERIFY(!newProfileName(invalid));
    }

    void demoNameMatchingTrimsUnicodeSpacesPreservesCaseAndIgnoresSource() {
        const DemoNodeList original{{"甲 乙", "HTTP", ""}};
        const DemoNodeList incoming{{"　甲 乙 ", "Trojan", "来源"},
                                    {"A", "VLESS", "组"},
                                    {"a", "HTTP", "组"},
                                    {" A　", "SOCKS5", "不同来源"}};
        const auto skipped = mergeDemoList(original, incoming);
        const DemoNodeList expected{{"甲 乙", "HTTP", ""}, {"A", "VLESS", ""}, {"a", "HTTP", ""}};
        QVERIFY(skipped && skipped->nodes == expected && skipped->added == 2 &&
                skipped->skipped == 2 && !skipped->overwritten && !skipped->renamed);
        const auto replaced = mergeDemoList(original, incoming, DemoPolicy::Overwrite);
        const DemoNodeList lastWins{
            {"甲 乙", "Trojan", ""}, {"A", "SOCKS5", ""}, {"a", "HTTP", ""}};
        QVERIFY(replaced && replaced->nodes == lastWins && replaced->added == 2 &&
                replaced->overwritten == 2 && !replaced->skipped && !replaced->renamed);
        QVERIFY(original.front().protocol == "HTTP" && incoming.front().group == "来源");
    }

    void demoRenameSearchesEarlierRowsAndPreservesUtf8Boundaries() {
        const auto base = std::string(123, 'a');
        const auto longName = base + "🚢x";
        const DemoNodeList current{{"A (2)", "HTTP", ""}, {"A", "VLESS", ""}};
        const DemoNodeList input{{" A ", "Trojan", "组"},
                                 {"A", "HTTP", "组"},
                                 {longName, "SOCKS5", "组"},
                                 {longName, "Shadowsocks", "组"}};
        const auto result = mergeDemoList(current, input, DemoPolicy::Rename);
        QVERIFY(result && result->added == 4 && result->renamed == 3);
        QVERIFY(result->nodes.size() == 6 && result->nodes[2].name == "A (3)" &&
                result->nodes[3].name == "A (4)" && result->nodes[4].name == longName &&
                result->nodes[5].name == base + " (2)");
        for (const auto& node : result->nodes)
            QVERIFY(node.group.empty() && validDemoNodeFields(node.name, node.protocol, {}));
    }

    void demoMergeRejectsInvalidPoliciesFieldsAndUnboundedLists() {
        const DemoNodeList one{{"A", "HTTP", ""}};
        QVERIFY(!mergeDemoList(one, {}));
        QVERIFY(!mergeDemoList({}, one, static_cast<DemoPolicy>(99)));
        QVERIFY(!mergeDemoList(one, {{"A", "invalid", ""}}));
        QVERIFY(!mergeDemoList(one, {{"   ", "VLESS", ""}}));
        QVERIFY(!mergeDemoList(one, {{"A", "HTTP", std::string(129, 'x')}}));
        QVERIFY(!mergeDemoList({}, DemoNodeList(501, one.front())));
        QVERIFY(!mergeDemoList(DemoNodeList(2, one.front()), one));
        const auto full = mergeDemoList({}, DemoNodeList(500, one.front()), DemoPolicy::Rename);
        QVERIFY(full && full->added == 500 && full->renamed == 499);
        QVERIFY(full->nodes.back().name == "A (500)");
        QVERIFY(!mergeDemoList(full->nodes, one, DemoPolicy::Rename));
        const auto overwrite = mergeDemoList(full->nodes, one, DemoPolicy::Overwrite);
        QVERIFY(overwrite && overwrite->overwritten == 1 && overwrite->nodes == full->nodes);
    }

    void demoProtocolsRequireExactSpellingWithoutEndpointChecks() {
        for (auto protocol : {"HTTP", "SOCKS5", "Trojan", "Shadowsocks", "VLESS"})
            QVERIFY(validDemoNodeFields("名称", protocol, {}));
        for (auto protocol : {"", "Subscribe", "http", "HTTPS", "SOCKS", "Trojan ", "vless"})
            QVERIFY(!validDemoNodeFields("名称", protocol, "来源"));
    }

    void demoNameAndOptionalSourceAreBoundedAfterUtf8Decoding() {
        const auto boundary = std::string(125, 'x') + "字";
        QVERIFY(validDemoNodeFields(boundary, "HTTP", boundary));
        QVERIFY(!validDemoNodeFields(boundary + 'x', "HTTP", {}));
        QVERIFY(!validDemoNodeFields("A", "HTTP", boundary + 'x'));
        for (auto blank : {"", "   ", "　", "\xc2\xa0", "\xe1\x9a\x80", "\xe2\x80\xaf",
                           "\xe2\x81\x9f", " \xe2\x80\x89　"})
            QVERIFY(!validDemoNodeFields(blank, "HTTP", {}));
        for (auto invalid : {"\n", "\x7f", "\xc2\x9f", "\xe2\x80\xae", "\xef\xbb\xbf", "\x80",
                             "\xc0\x80", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xf0\x9f"}) {
            const std::string text = std::string{"A"} + invalid;
            QVERIFY(!validDemoNodeFields(text, "HTTP", {}));
            QVERIFY(!validDemoNodeFields("A", "HTTP", text));
        }
        QVERIFY(!validDemoNodeFields("A", "HTTP", std::string("a\0b", 3)));
    }

    void passwordPairsAreBoundedInBytes() {
        QVERIFY(visibleManualRemark({}) && visibleManualRemark("Node 01") &&
                !visibleManualRemark("\u202f") && !visibleManualRemark("Ab\u061c") &&
                !visibleManualRemark("\u00ad"));
        QVERIFY(!validPasswordField({}) && !validPasswordField("\xe4\xb8") &&
                !validPasswordField(std::string(129, 'a')));
        QVERIFY(validPasswordField("临时 pass:word") && validPasswordField(std::string(128, 'a')));
        QVERIFY(validPasswordPair({}, {}));
        QVERIFY(validPasswordPair("name", std::string(125, 'a') + "字"));
        QVERIFY(!validPasswordPair("name", "\xe4\xb8"));
        QVERIFY(!validPasswordPair("\xef\xbb\xbfuser", "test"));
        QVERIFY(!validPasswordPair("name", "\xed\xa0\x80"));
        QVERIFY(validPasswordPair("代理", std::string(128, 'x')));
        QVERIFY(!validPasswordPair(std::string(126, 'a') + "字", "pass"));
        QVERIFY(!validPasswordPair("user", {}));
        QVERIFY(!validPasswordPair({}, "pass"));
        QVERIFY(!validPasswordPair("a:b", "pass"));
        QVERIFY(!validPasswordPair("user", std::string("x\0y", 3)));
    }

    void uuidRequiresCanonicalGroupsAndNonzeroIdentity() {
        QVERIFY(validVlessIdentity("e3ad4f94-d093-4f09-a89f-4a6ac2526ede"));
        for (auto value :
             {"", "00000000-0000-0000-0000-000000000000", "e3ad4f94_d093-4f09-a89f-4a6ac2526ede",
              "g3ad4f94-d093-4f09-a89f-4a6ac2526ede"})
            QVERIFY(!validVlessIdentity(value));
    }

    void httpRequiresBoundedHostsAndPortsWithoutAuthentication() {
        for (const auto* host : {"localhost", "gw-2.example.test", "192.0.2.5", "2001:db8::1",
                                 "::ffff:192.0.2.5", "::", "1:2:3:4:5:6:7:8"}) {
            QVERIFY2(validHttpNode(host, 1, ""), host);
            QVERIFY2(validHttpNode(host, 65535, "手动 HTTP 🔖"), host);
        }
        for (const auto* host : {"",
                                 "-",
                                 "host ",
                                 ".host",
                                 "host.",
                                 "host..test",
                                 "-host",
                                 "host-",
                                 "http://host",
                                 "user:password@host",
                                 "host:80",
                                 "127.1",
                                 "127.0.0.01",
                                 "1234",
                                 "0x7f000001",
                                 "255.256.1.1",
                                 "[::1]",
                                 ":1",
                                 "2001:db8::1::2",
                                 "1::2:3:4:5:6:7:8",
                                 "1:2:3:4:5:6:::",
                                 "2001:db8::abcde",
                                 "fe80::1%eth0"}) {
            QVERIFY2(!validHttpNode(host, 80, "test"), host);
        }
        QVERIFY(!validHttpNode(std::string(64, 'x'), 80, ""));
        QVERIFY(!validHttpNode("host", 0, ""));
        QVERIFY(!validHttpNode("host", 65536, ""));
    }

    void httpRemarkRejectsMalformedUtf8ControlsAndLinks() {
        QVERIFY(validHttpNode("host", 80, "新加坡 / A&B"));
        QVERIFY(validHttpNode("host", 80, std::string(128, 'x')));
        QVERIFY(!validHttpNode("host", 80, std::string(129, 'x')));
        QVERIFY(!validHttpNode("host", 80, std::string("a\0b", 3)));
        for (const auto* name :
             {"   ", "　", "\r\n", "\xc0\x80", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xf0\x9f",
              "a\xe2\x80\xae"
              "b",
              "https://example.test", "user:password@host", "<img>"}) {
            QVERIFY(!validHttpNode("host", 80, name));
        }
    }

    void refreshRejectsAmbiguousIdentityOrLostSelection() {
        const std::vector<NodeId> old{{"a"}, {"b"}};
        const std::vector<NodeId> duplicates{{"a"}, {"a"}};
        CatalogChange change{CatalogAction::Refresh, false, old, duplicates, old[0], {}};
        QCOMPARE(compareCatalog(change).requirement, ChangeRequirement::Conflict);
        change.candidate = std::span{old}.last(1);
        QCOMPARE(compareCatalog(change).requirement, ChangeRequirement::Conflict);
    }

    void deleteActiveNodeKeepsSelectionButRequiresDisconnect() {
        const std::vector<NodeId> old{{"a"}, {"b"}};
        CatalogChange change{CatalogAction::Delete,   false,  old,
                             std::span{old}.first(1), old[0], old[1]};
        QCOMPARE(compareCatalog(change).requirement, ChangeRequirement::NeedsConfirmation);
        change.confirmed = true;
        const auto diff = compareCatalog(change);
        QCOMPARE(diff.requirement, ChangeRequirement::DisconnectFirst);
        QVERIFY(diff.retained == std::vector<NodeId>{old[0]});
        QVERIFY(diff.removed == std::vector<NodeId>{old[1]});
    }

    void confirmedRemovalOnlyAffectsReferencesInItsOwnScope() {
        const std::vector<NodeId> group{{"17"}, {"33"}};
        const NodeId other{"40"};
        CatalogChange change{CatalogAction::Delete, false, group, {}, group[0], other};
        const auto pending = compareCatalog(change);
        QCOMPARE(pending.requirement, ChangeRequirement::NeedsConfirmation);
        QVERIFY(pending.removed.empty() && pending.retained.empty());
        change.confirmed = true;
        QCOMPARE(compareCatalog(change).requirement, ChangeRequirement::DisconnectFirst);
        change.selectedNodeId = other;
        change.activeNodeId.reset();
        QCOMPARE(compareCatalog(change).requirement, ChangeRequirement::Ready);
        change.activeNodeId = group[1];
        QCOMPARE(compareCatalog(change).requirement, ChangeRequirement::DisconnectFirst);
        const std::vector<NodeId> duplicate{{"17"}, {"17"}};
        change.previous = duplicate;
        QCOMPARE(compareCatalog(change).requirement, ChangeRequirement::Conflict);
    }

    void deletingInterleavedSubscriptionMembersKeepsUnrelatedIdentitiesInOrder() {
        const std::vector<NodeId> previous{{"2"}, {"5"}, {"7"}, {"12"}};
        const std::vector<NodeId> retained{previous[1], previous[2]};
        const std::vector<NodeId> removed{previous[0], previous[3]};
        CatalogChange change{CatalogAction::Delete, true,       previous, retained,
                             previous[1],           previous[2]};
        const auto diff = compareCatalog(change);
        QCOMPARE(diff.requirement, ChangeRequirement::Ready);
        QVERIFY(diff.retained == retained && diff.removed == removed);
        change.activeNodeId = previous.back();
        QCOMPARE(compareCatalog(change).requirement, ChangeRequirement::DisconnectFirst);
        change.activeNodeId.reset();
        change.selectedNodeId = previous.front();
        QCOMPARE(compareCatalog(change).requirement, ChangeRequirement::DisconnectFirst);
    }

    void confirmedClearRetainsNeitherSelectionNorActiveExit() {
        const std::vector<NodeId> all{{"17"}, {"33"}};
        CatalogChange change{CatalogAction::Clear, false, all, {}, all.front(), all.back()};
        QCOMPARE(compareCatalog(change).requirement, ChangeRequirement::NeedsConfirmation);
        change.confirmed = true;
        change.candidate = std::span{all}.first(1);
        QCOMPARE(compareCatalog(change).requirement, ChangeRequirement::Conflict);
        change.candidate = {};
        const auto diff = compareCatalog(change);
        QCOMPARE(diff.requirement, ChangeRequirement::DisconnectFirst);
        QVERIFY(diff.retained.empty() && diff.removed == all);
    }
};

QTEST_APPLESS_MAIN(ProxyCatalogTests)
#include "proxy-catalog.unit-tests.moc"
