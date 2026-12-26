// B05-1～5、B05-7 · 仅经三个协议入口验证 SDK。内存目录替身，无真实系统写入。
#include "../support/session-commands.hpp"
#include "activity-journal.hpp"
#include "desktop-requests.hpp"
#include "offline-catalog.hpp"
#include "ports/import-source-port.hpp"

#include <QtTest/QTest>

#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>

using namespace nuclearboat::contract;
using namespace nuclearboat::sdk::application;
using namespace std::chrono_literals;

namespace session = nuclearboat::tests::session;

class ApplicationContractTest : public QObject {
    Q_OBJECT

    struct MemoryCatalog final : LocalCatalogStore {
        LocalCatalog data;
        std::atomic_int writes{};
        mutable std::atomic_int inspections{};
        bool loseReceipt{};
        std::function<void()> beforeProtection;
        std::optional<ProtectedAuthentication>
        protectSubscriptionSource(std::uint64_t id, std::string_view url,
                                  std::string_view userAgent, std::string_view filter,
                                  std::uint32_t limit) override {
            if (id < 2 || url != "https://fixture.invalid/feed?token=test" ||
                userAgent != "Fixture/1.0" || !filter.empty() || limit != 500)
                return {};
            return ProtectedAuthentication{88};
        }
        std::optional<ProtectedAuthentication>
        protectAuthentication(const LocalNode&, std::string_view user,
                              std::string_view password) override {
            if (user != "demo" || password != "example")
                return {};
            if (beforeProtection)
                beforeProtection();
            return ProtectedAuthentication{42};
        }
        std::optional<CatalogWrite> last;

        std::optional<LocalCatalog> readCatalog() override { return data; }
        CommitState saveCatalog(const CatalogWrite& write, const LocalCatalog& candidate) override {
            if (write.expected != data.versions) {
                return CommitState::NotCommitted;
            }
            ++writes;
            data = candidate;
            last = write;
            return loseReceipt ? CommitState::Unknown : CommitState::Committed;
        }
        std::optional<CommitReceipt> inspectCommit(std::string_view changeId) const override {
            if (last && last->changeId == changeId && ++inspections >= 2) {
                return CommitReceipt{*last, CommitState::Committed};
            }
            return std::nullopt;
        }
    };

    template <class Value> static std::optional<Value> receive(std::promise<Value>& promise) {
        auto result = promise.get_future();
        if (result.wait_for(3s) != std::future_status::ready) {
            return {};
        }
        return result.get();
    }

    template <class Value, class Query>
    static std::optional<Value> query(DesktopQueries& queries, Query input) {
        auto response = std::make_shared<std::promise<QueryReply<Value>>>();
        auto handle = queries.runQuery(std::move(input), [response](QueryReply<Value> value) {
            response->set_value(std::move(value));
        });
        if (auto reply = receive(*response)) {
            if (auto result = std::get_if<Value>(&reply->result)) {
                return std::move(*result);
            }
        }
        return {};
    }

    static std::optional<CommandReceipt> submit(DesktopCommands& commands, DesktopCommand command) {
        auto response = std::make_shared<std::promise<CommandReceipt>>();
        commands.submitCommand(std::move(command), [response](CommandReceipt receipt) {
            response->set_value(std::move(receipt));
        });
        return receive(*response);
    }

private slots:
    void clearIsScopedToTheQueryAndOnlyTheOriginalRequestCanRecoverTheReceipt() {
        struct Journal final : ActivityStore, ActivityLogSource {
            std::atomic_int calls{};
            bool available(ActivityCategory) const noexcept override { return true; }
            bool append(ActivityCategory, const ActivityEntry&) override { return false; }
            std::optional<std::vector<StoredActivity>> read(ActivityCategory, std::uint64_t,
                                                            std::size_t) override {
                return std::vector<StoredActivity>{{8, {345, ActivityOutcome::Direct, 30}}};
            }
            std::optional<std::uint64_t> eraseThrough(ActivityCategory category,
                                                      std::uint64_t bound) override {
                ++calls;
                if (category != ActivityCategory::Proxy || bound != 8)
                    return {};
                return 1;
            }
        };
        auto log = std::make_shared<Journal>();
        DesktopRequests sdk([] { return true; }, session::catalog(), {}, {}, {}, {},
                            SessionExecution::immediate, {}, {}, {}, {},
                            std::make_shared<ActivityJournal>(log, log, true));
        auto id = session::snapshot(sdk).sdkInstanceId;
        auto page = session::read<ActivityLogPage>(sdk, ListProxyLogs{QueryId{1}, id});
        QVERIFY(page.clearToken.has_value());
        const auto token = *page.clearToken;
        QVERIFY(session::submit(sdk, {id, RequestId{1}, ClearActivityLogs{LogCategory::dns, token}})
                    .accepted());
        QTRY_VERIFY(session::result(sdk, id, 1).status == RequestStatus::failed);
        QCOMPARE(log->calls.load(), 0);
        const DesktopCommand clear{id, RequestId{2}, ClearActivityLogs{LogCategory::proxy, token}};
        QVERIFY(session::submit(sdk, clear).accepted());
        QTRY_VERIFY(session::result(sdk, id, 2).status == RequestStatus::succeeded);
        QVERIFY(session::result(sdk, id, 2).clearedLogCount == 1);
        (void)session::submit(sdk, clear);
        QVERIFY(session::submit(sdk, {id, RequestId{3}, clear.payload}).accepted());
        QTRY_VERIFY(session::result(sdk, id, 3).status == RequestStatus::failed);
        QCOMPARE(log->calls.load(), 1);
    }

    void fallbackReceiptAndSnapshotAgreeAfterStorageReplyLoss() {
        auto store = std::make_unique<MemoryCatalog>();
        auto& memory = *store;
        memory.data = {{2, 2}, {{2, "server.invalid", 80, "A"}}, 2};
        memory.loseReceipt = true;
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::move(store)));
        auto state = session::snapshot(sdk);
        auto id = state.sdkInstanceId;
        SetFallbackPolicy edit{true, GroupId{1}, state.catalogRevision, state.runtimeRevision};
        QVERIFY(session::submit(sdk, {id, RequestId{1}, edit}).accepted());
        // 第一次核查没有回执，原终态不可改写。第二次查明提交只修复快照。
        QTRY_VERIFY(session::snapshot(sdk).fallbackEnabled);
        auto result = session::result(sdk, id, 1);
        auto saved = session::snapshot(sdk);
        QVERIFY(result.status == RequestStatus::failed && saved.catalogVerification &&
                saved.catalogVerification->status == CatalogCommitStatus::committed);
        QCOMPARE(memory.inspections.load(), 2);
        QVERIFY(result.validTerminal() && result.targetFallbackEnabled == true &&
                result.targetFallbackGroupId == GroupId{1} && saved.fallbackEnabled &&
                saved.fallbackGroupId == result.targetFallbackGroupId && !saved.activeNodeId &&
                saved.selectedNodeId == state.selectedNodeId);
        QVERIFY(!session::submit(sdk, {id, RequestId{2}, edit}).accepted());
        QCOMPARE(memory.writes.load(), 1);
    }

    void sceneResultBindsOneMappingWhileLeavingTheSelectedSceneUnchanged() {
        auto store = std::make_unique<MemoryCatalog>();
        auto& memory = *store;
        memory.data = {{2, 2}, {{2, "server.invalid", 80, "A"}}, 2};
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::move(store)));
        auto initial = session::snapshot(sdk);
        auto id = initial.sdkInstanceId;
        SetSceneRouteMode edit{SceneId::office, RouteMode::direct, initial.catalogRevision,
                               initial.runtimeRevision};
        QVERIFY(session::submit(sdk, {id, RequestId{1}, edit}).accepted());
        QTRY_VERIFY(session::result(sdk, id, 1).status == RequestStatus::succeeded);
        auto first = session::result(sdk, id, 1);
        QVERIFY(first.validTerminal() && first.targetSceneId == SceneId::office &&
                first.targetRouteMode == RouteMode::direct);
        auto edited = session::snapshot(sdk);
        QVERIFY(!edited.selectedScene && edited.sceneModes[1] == RouteMode::direct &&
                edited.routeMode == RouteMode::profile);
        SetRouteMode select{RouteMode::scene, edited.catalogRevision, edited.runtimeRevision,
                            SceneId::office};
        memory.loseReceipt = true;
        QVERIFY(session::submit(sdk, {id, RequestId{2}, select}).accepted());
        QTRY_VERIFY(session::snapshot(sdk).selectedScene == SceneId::office);
        auto after = session::snapshot(sdk);
        QVERIFY(after.catalogAvailable && after.routeMode == RouteMode::direct &&
                after.selectedNodeId == initial.selectedNodeId);
        QVERIFY(!session::submit(sdk, {id, RequestId{3}, edit}).accepted());
        QCOMPARE(memory.writes.load(), 2);
    }

    void subscriptionReleaseAndCommitCannotBeReplayed() {
        struct Reader final : RemoteSourceReader {
            std::atomic_int reads{};
            RemoteReadResult readRemote(const RemoteSource& source, std::stop_token) override {
                ++reads;
                if (source.url != "https://fixture.invalid/feed?token=test" ||
                    source.userAgent != "Fixture/1.0")
                    return RemoteReadFailure::Unauthorized;
                return std::string{
                    "proxies:\n"
                    "  - {name: Alpha, type: http, server: fixture.invalid, port: 8080, "
                    "username: demo, password: example}\n"
                    "  - {name: Beta, type: socks5, server: other.invalid, port: 1080}\n"};
            }
        };
        std::atomic_int protectedCalls{};
        auto store = std::make_unique<MemoryCatalog>();
        auto& memory = *store;
        memory.beforeProtection = [&] { ++protectedCalls; };
        auto remote = std::make_shared<Reader>();
        DesktopRequests sdk([] { return true; }, std::make_unique<OfflineCatalog>(
                                                     std::move(store), nullptr, nullptr, remote));
        const auto before = session::snapshot(sdk);
        const auto id = before.sdkInstanceId;
        auto preview = [&](std::uint64_t number, SdkInstanceId instance, std::string filter) {
            PreviewImport request{QueryId{number}, instance};
            request.source = SubscriptionSource{"", "https://fixture.invalid/feed?token=test",
                                                "Fixture/1.0", std::move(filter), 500};
            return query<ImportPreview>(sdk, std::move(request));
        };
        QVERIFY(!preview(1, SdkInstanceId{id.value == 1 ? 2u : 1u}, ""));
        QCOMPARE(remote->reads.load(), 0);
        QVERIFY(!preview(2, id, "Missing"));
        const auto first = preview(3, id, "");
        QVERIFY(first && first->validSubscription() && first->subscription->nodeCount == 2 &&
                first->subscription->name == "Subscription 1" && !first->token.valid() &&
                !first->routingProfile && !first->demoList);
        QCOMPARE(protectedCalls.load(), 1);
        auto release = [&](PreviewToken token, std::uint64_t number, RequestStatus expected) {
            QVERIFY(session::submit(sdk, {id, RequestId{number}, ReleaseImportPreview{token}})
                        .accepted());
            QTRY_VERIFY_WITH_TIMEOUT(session::result(sdk, id, number).status == expected, 3000);
        };
        release(first->subscription->token, 1, RequestStatus::succeeded);
        release(first->subscription->token, 2, RequestStatus::failed);
        const auto next = preview(4, id, "Beta");
        QVERIFY(next && next->validSubscription() && next->subscription->nodeCount == 1 &&
                next->subscription->name == "Subscription 1" &&
                next->subscription->token != first->subscription->token);
        release(next->subscription->token, 3, RequestStatus::succeeded);
        const auto after = session::snapshot(sdk);
        QVERIFY(remote->reads == 3 && protectedCalls == 1 && memory.writes == 0 &&
                after.nodeGroups.empty() && after.selectedNodeId == before.selectedNodeId &&
                after.catalogRevision == before.catalogRevision &&
                after.runtimeRevision == before.runtimeRevision && !after.connectionEnabled);
        const auto accepted = preview(5, id, "");
        QVERIFY(accepted && accepted->validSubscription());
        CommitImport save{accepted->subscription->token,
                          before.catalogRevision,
                          before.runtimeRevision,
                          false,
                          false,
                          true};
        QVERIFY(session::submit(sdk, {id, RequestId{4}, save}).accepted());
        QTRY_VERIFY_WITH_TIMEOUT(session::result(sdk, id, 4).status == RequestStatus::succeeded,
                                 3000);
        const auto saved = session::snapshot(sdk);
        QVERIFY(saved.nodeGroups.size() == 1 && saved.nodeGroups.front().nodes.size() == 2);
        const auto& group = saved.nodeGroups.front();
        QVERIFY(group.subscriptionId && group.updatedAtUtc > 0 &&
                saved.selectedNodeId == group.nodes.front().nodeId && !saved.connectionEnabled &&
                !saved.activeNodeId && memory.writes == 1);
        save.catalogRevision = saved.catalogRevision;
        save.runtimeRevision = saved.runtimeRevision;
        QVERIFY(session::submit(sdk, {id, RequestId{5}, save}).accepted());
        QTRY_VERIFY_WITH_TIMEOUT(session::result(sdk, id, 5).status == RequestStatus::failed, 3000);
        release(save.token, 6, RequestStatus::failed);
        QCOMPARE(memory.writes.load(), 1);
        RenameNodeSubscription rename{*group.subscriptionId, "Pacific", saved.catalogRevision,
                                      saved.runtimeRevision};
        QVERIFY(session::submit(sdk, {id, RequestId{7}, rename}).accepted());
        QTRY_VERIFY(session::result(sdk, id, 7).status == RequestStatus::succeeded);
        const auto result = session::result(sdk, id, 7);
        QVERIFY(result.operationKind == OperationKind::renameNodeSubscription &&
                result.targetSubscriptionId == group.subscriptionId);

        const auto renamed = session::snapshot(sdk);
        QVERIFY(renamed.nodeGroups.size() == 1 &&
                renamed.nodeGroups.front().displayName == "Pacific" &&
                renamed.nodeGroups.front().updatedAtUtc == group.updatedAtUtc &&
                renamed.nodeGroups.front().nodes.size() == 2 &&
                renamed.runtimeRevision == saved.runtimeRevision &&
                renamed.selectedNodeId == saved.selectedNodeId);
        QVERIFY(!session::submit(sdk, {id, RequestId{8}, rename}).accepted());
        QCOMPARE(memory.writes.load(), 2);
        DeleteNodeSubscription remove{*group.subscriptionId,
                                      renamed.catalogRevision,
                                      renamed.runtimeRevision,
                                      {group.subscriptionId,
                                       renamed.catalogRevision,
                                       renamed.runtimeRevision,
                                       {},
                                       renamed.selectedNodeId}};
        auto stale = remove;
        stale.confirmation.subscriptionId.reset();
        QVERIFY(!session::submit(sdk, {id, RequestId{9}, stale}).accepted());
        QVERIFY(session::submit(sdk, {id, RequestId{10}, remove}).accepted());
        QTRY_VERIFY(session::result(sdk, id, 10).status == RequestStatus::succeeded);
        const auto deleted = session::result(sdk, id, 10);
        QVERIFY(deleted.operationKind == OperationKind::deleteNodeSubscription &&
                deleted.targetSubscriptionId == group.subscriptionId);
        const auto empty = session::snapshot(sdk);
        QVERIFY(empty.nodeGroups.empty() && !empty.selectedNodeId && !empty.activeNodeId);
        QVERIFY(!session::submit(sdk, {id, RequestId{11}, remove}).accepted());
        QCOMPARE(memory.writes.load(), 3);
    }

    void routingProfileFilePreviewsOnlyItsOwnRulesAndSavesOnce() {
        struct Files final : LocalFileReader {
            std::set<std::uint64_t> consumed;
            std::uint64_t instance{};
            std::atomic_int attempts{};
            SourceContent readFile(AuthorizedFileRead, std::stop_token) override {
                return ReadFailure::Unsupported;
            }
            ProfileFileResult readProfileFile(AuthorizedFileRead read,
                                              std::stop_token stop) override {
                ++attempts;
                if (read.instance != instance ||
                    read.purpose != ImportFilePurpose::RoutingProfile ||
                    !consumed.insert(read.token.value).second)
                    return ReadFailure::Unauthorized;
                if (stop.stop_requested())
                    return ReadFailure::Cancelled;
                switch (read.token.value) {
                case 1:
                    return ProfileFileContent{"group/Work.conf", "MATCH,PROXY"};
                case 2:
                    return ProfileFileContent{"Other.conf", "[Proxy]\nA = HTTP\nMATCH,PROXY"};
                case 3:
                    return ProfileFileContent{"Old.conf", "MATCH,DIRECT"};
                case 4:
                    return ProfileFileContent{"Work.conf",
                                              "DOMAIN,office.invalid,DIRECT\nMATCH,PROXY"};
                }
                return ReadFailure::Unauthorized;
            }
        };
        auto files = std::make_shared<Files>();
        auto store = std::make_unique<MemoryCatalog>();
        auto& memory = *store;
        memory.data = {{2, 2}, {{2, "node.invalid", 80, "A"}}, 2};
        const auto original = memory.data;
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::move(store), files));
        const auto before = session::snapshot(sdk);
        const auto id = before.sdkInstanceId;
        files->instance = id.value;
        auto preview = [&](std::uint64_t queryId, std::uint64_t grant, SdkInstanceId instance) {
            PreviewImport input{QueryId{queryId}, instance};
            input.source = RoutingProfileFile{nuclearboat::contract::FileToken{grant}};
            return query<ImportPreview>(sdk, std::move(input));
        };
        QVERIFY(!preview(1, 4, SdkInstanceId{id.value == 1 ? 2u : 1u}));
        QVERIFY(!preview(2, 0, id));
        QCOMPARE(files->attempts.load(), 0);
        QVERIFY(!preview(3, 1, id));
        QVERIFY(!preview(4, 2, id));
        const auto stale = preview(5, 3, id);
        const auto candidate = preview(6, 4, id);
        QVERIFY(stale && stale->validRoutingProfile());
        QVERIFY(candidate && candidate->validRoutingProfile() && !preview(7, 4, id));
        QCOMPARE(files->attempts.load(), 5);
        const auto& summary = *candidate->routingProfile;
        const std::string rules = "DOMAIN,office.invalid,DIRECT\nMATCH,PROXY";
        QVERIFY(summary.name == "Work.conf" && summary.ruleCount == 2 &&
                summary.sizeBytes == rules.size());
        QVERIFY(memory.writes == 0 &&
                session::snapshot(sdk).routingProfiles == before.routingProfiles);
        CommitImport save{summary.token, before.catalogRevision, before.runtimeRevision, false,
                          true};
        QVERIFY(session::submit(sdk, {id, RequestId{1}, save}).accepted());
        QTRY_VERIFY_WITH_TIMEOUT(session::result(sdk, id, 1).status == RequestStatus::succeeded,
                                 3000);
        const auto after = session::snapshot(sdk);
        QVERIFY(after.routingProfiles.size() == 2 &&
                after.routingProfiles.back().displayName == summary.name &&
                after.catalogRevision.value == before.catalogRevision.value + 1 &&
                after.runtimeRevision == before.runtimeRevision &&
                after.selectedNodeId == before.selectedNodeId &&
                after.defaultRoutingProfileId == 1 && after.activeRoutingProfileId == 1);
        save.catalogRevision = after.catalogRevision;
        save.token = stale->routingProfile->token;
        QVERIFY(session::submit(sdk, {id, RequestId{2}, save}).accepted());
        QTRY_VERIFY_WITH_TIMEOUT(session::result(sdk, id, 2).status == RequestStatus::failed, 3000);
        QVERIFY(memory.writes == 1 && memory.data.nodes == original.nodes &&
                memory.data.selected == original.selected && memory.data.profiles.size() == 1 &&
                memory.data.profiles.front().rules == rules);
    }

    void creatingRoutingProfilePublishesOnlyTheConfirmedSummaryOnce() {
        auto store = std::make_unique<MemoryCatalog>();
        auto& memory = *store;
        memory.data = {{2, 2}, {{2, "node.invalid", 80, "A"}}, 2};
        const auto initialData = memory.data;
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::move(store)));
        const auto before = session::snapshot(sdk);
        const auto instance = before.sdkInstanceId;
        QVERIFY(before.catalogAvailable && before.routingProfiles.size() == 1);
        const auto& builtin = before.routingProfiles.front();
        QVERIFY(builtin.id == 1 && builtin.displayName == "default.conf" &&
                builtin.updatedAtUtc == 0 && builtin.sizeBytes > 0 &&
                before.defaultRoutingProfileId == 1 && before.activeRoutingProfileId == 1);
        const std::string rules = "DOMAIN,private.invalid,DIRECT\nMATCH,PROXY";
        auto preview = [&](std::uint64_t number, std::string name, std::string text) {
            PreviewImport request{QueryId{number}, instance};
            request.source = NewRoutingProfile{std::move(name), std::move(text)};
            return query<ImportPreview>(sdk, std::move(request));
        };
        QVERIFY(!preview(1, "Work", "MATCH,UNSUPPORTED"));
        QVERIFY(!preview(2, "default.conf", rules));
        const auto cancelled = preview(3, "Work", rules);
        QVERIFY(cancelled && cancelled->validRoutingProfile());
        const auto firstToken = cancelled->routingProfile->token;
        QVERIFY(session::submit(sdk, {instance, RequestId{1}, ReleaseImportPreview{firstToken}})
                    .accepted());
        QTRY_VERIFY_WITH_TIMEOUT(
            session::result(sdk, instance, 1).status == RequestStatus::succeeded, 3000);
        CommitImport save{firstToken, before.catalogRevision, before.runtimeRevision, false, true};
        QVERIFY(session::submit(sdk, {instance, RequestId{2}, save}).accepted());
        QTRY_VERIFY_WITH_TIMEOUT(session::result(sdk, instance, 2).status == RequestStatus::failed,
                                 3000);
        const auto prepared = preview(4, "Work", rules);
        const auto stale = preview(5, "Other", "MATCH,PROXY");
        QVERIFY(prepared && prepared->validRoutingProfile() && stale &&
                stale->validRoutingProfile());
        const auto& summary = *prepared->routingProfile;
        QVERIFY(!prepared->token.valid() && prepared->name.empty() && !prepared->demoList &&
                summary.name == "Work.conf" && summary.ruleCount == 2 &&
                summary.sizeBytes == rules.size() && summary.token != firstToken);
        save.token = summary.token;
        save.routingProfile = false;
        const auto wrong = session::submit(sdk, {instance, RequestId{3}, save});
        QVERIFY(!wrong.accepted() && wrong.error && wrong.error->code == "INPUT.INVALID");
        save.routingProfile = true;
        QVERIFY(memory.writes == 0 &&
                session::snapshot(sdk).routingProfiles == before.routingProfiles);
        const DesktopCommand original{instance, RequestId{4}, save};
        QVERIFY(session::submit(sdk, original).accepted());
        QTRY_VERIFY_WITH_TIMEOUT(
            session::result(sdk, instance, 4).status == RequestStatus::succeeded, 3000);
        QVERIFY(session::submit(sdk, original).accepted());
        const auto after = session::snapshot(sdk);
        QVERIFY(after.catalogRevision.value == before.catalogRevision.value + 1 &&
                after.runtimeRevision == before.runtimeRevision && !after.connectionEnabled &&
                after.selectedNodeId == before.selectedNodeId && !after.activeNodeId &&
                after.routingProfiles.size() == 2 && after.routingProfiles.front() == builtin &&
                after.defaultRoutingProfileId == 1 && after.activeRoutingProfileId == 1);
        const auto& added = after.routingProfiles.back();
        QVERIFY(added.id > 1 && added.displayName == summary.name && added.updatedAtUtc > 0 &&
                added.sizeBytes == rules.size());
        QVERIFY(!preview(6, "WORK.conf", rules));
        save.catalogRevision = after.catalogRevision;
        save.token = stale->routingProfile->token;
        QVERIFY(session::submit(sdk, {instance, RequestId{5}, save}).accepted());
        QTRY_VERIFY_WITH_TIMEOUT(session::result(sdk, instance, 5).status == RequestStatus::failed,
                                 3000);
        QVERIFY(memory.writes == 1 && memory.data.nodes == initialData.nodes &&
                memory.data.selected == initialData.selected && memory.data.profiles.size() == 1 &&
                memory.data.profiles.front().rules == rules);
        QVERIFY(session::snapshot(sdk).routingProfiles == after.routingProfiles);
    }

    void exportChecksAuthorizationAndVersionAndOnlyPublishesTheReceipt() {
        struct Writer final : NodeListExportWriter {
            std::atomic_int calls{};
            ExportOutcome writeNodeList(AuthorizedExport target,
                                        std::span<const PublicExportNode> nodes,
                                        std::stop_token) override {
                ++calls;
                if (nodes.size() != 1 || nodes.front() != PublicExportNode{"A", "VLESS", "Local"})
                    return ExportFailure::InvalidInput;
                switch (target.token.value) {
                case 1:
                    return ExportFailure::Unavailable;
                case 2:
                    throw std::runtime_error("secret.target.invalid");
                case 3:
                    return ExportReceipt{1, 58};
                default:
                    return ExportFailure::Unauthorized;
                }
            }
        };
        using ExportToken = nuclearboat::contract::WriteToken;
        auto writer = std::make_shared<Writer>();
        auto store = std::make_unique<MemoryCatalog>();
        auto& memory = *store;
        memory.data = {
            {2, 2},
            {{2, "private.invalid", 443, "A", true, {17}, LocalVlessOptions{true, true}}},
            2};
        auto catalog = std::make_unique<OfflineCatalog>(std::move(store), nullptr, writer);
        DesktopRequests sdk([] { return true; }, std::move(catalog));
        const auto before = session::snapshot(sdk);
        const auto id = before.sdkInstanceId;
        auto send = [&](std::uint64_t request, std::uint64_t grant) {
            return session::submit(sdk,
                                   {id, RequestId{request},
                                    ExportNodeList{ExportToken{grant}, before.catalogRevision}});
        };
        auto stale = session::submit(
            sdk, {id, RequestId{1}, ExportNodeList{ExportToken{1}, CatalogRevision{3}}});
        QVERIFY(!stale.accepted() && stale.error && stale.error->code == "CATALOG.STALE");
        auto wrong = session::submit(sdk, {SdkInstanceId{id.value == 1 ? 2u : 1u}, RequestId{2},
                                           ExportNodeList{ExportToken{1}, before.catalogRevision}});
        QVERIFY(!wrong.accepted() && wrong.error &&
                wrong.error->code == "REQUEST.INSTANCE_CHANGED");
        QVERIFY(!send(3, 0).accepted());
        QCOMPARE(writer->calls.load(), 0);
        for (std::uint64_t grant : {1u, 2u, 4u}) {
            const auto request = 10 + grant;
            QVERIFY(send(request, grant).accepted());
            QTRY_VERIFY_WITH_TIMEOUT(
                session::result(sdk, id, request).status == RequestStatus::failed, 3000);
            const auto failed = session::result(sdk, id, request);
            const auto expected = grant == 1   ? "SERVICE.UNAVAILABLE"
                                  : grant == 2 ? "RUNTIME.UNCONFIRMED"
                                               : "INPUT.INVALID";
            QVERIFY(failed.validTerminal() && failed.error && failed.error->code == expected &&
                    failed.error->stage == "export" && !failed.nodeListExport);
            QVERIFY(send(request, grant).accepted());
        }
        QCOMPARE(writer->calls.load(), 3);
        QVERIFY(send(13, 3).accepted());
        QTRY_VERIFY_WITH_TIMEOUT(session::result(sdk, id, 13).status == RequestStatus::succeeded,
                                 3000);
        const auto receipt = session::result(sdk, id, 13);
        const NodeListExportSummary summary{1, 58};
        QVERIFY(receipt.validTerminal() && receipt.nodeListExport == summary &&
                receipt.operationKind == OperationKind::exportNodeList);
        QVERIFY(send(13, 3).accepted());
        const auto conflict = send(13, 5);
        QVERIFY(!conflict.accepted() && conflict.error &&
                conflict.error->code == "REQUEST.CONFLICT");
        const auto after = session::snapshot(sdk);
        QCOMPARE(writer->calls.load(), 4);
        QCOMPARE(memory.writes.load(), 0);
        QCOMPARE(memory.inspections.load(), 0);
        QVERIFY(after.eventSequence == before.eventSequence + 4 && after.catalogAvailable &&
                !after.catalogVerification && after.pendingRequestIds.empty() &&
                after.catalogRevision == before.catalogRevision &&
                after.runtimeRevision == before.runtimeRevision &&
                after.selectedNodeId == before.selectedNodeId);
    }

    void onlyTheEditorReceivesLegacyUdpAndCannotResubmitIt() {
        auto store = std::make_unique<MemoryCatalog>();
        auto& memory = *store;
        LocalVlessOptions options{};
        options.xudp = true;
        memory.data = {{2, 2}, {{2, "old.invalid", 443, "Test", false, {1}, options}}, 2};
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::move(store)));
        auto first = session::snapshot(sdk);
        const auto id = first.sdkInstanceId;
        QVERIFY(first.nodeGroups.size() == 1 && first.nodeGroups.front().nodes.size() == 1);
        const auto& node = first.nodeGroups.front().nodes.front();
        QCOMPARE(node.protocolSummary, std::string{"VLESS / TLS"});
        GetNodeDetails details{QueryId{1}, id, first.catalogRevision, node.nodeId};
        auto read = query<NodeDetails>(sdk, details);
        QVERIFY(read && !read->editor && !read->udpForwarding);
        details.forEditing = true;
        details.queryId = QueryId{2};
        auto edit = query<NodeDetails>(sdk, details);
        QVERIFY(edit && !edit->udpForwarding && edit->editor && edit->editor->vless &&
                edit->editor->vless->xudp);
        PreviewImport change{QueryId{3}, id};
        change.source = ManualVless{edit->editor->host,
                                    443,
                                    "Test",
                                    {},
                                    *edit->editor->vless,
                                    ManualVless::Target{node.nodeId, first.catalogRevision, false}};
        QVERIFY(!query<ImportPreview>(sdk, change));
        QVERIFY(memory.writes == 0 &&
                session::snapshot(sdk).selectedNodeId == first.selectedNodeId);
    }

    void socks5PreviewCommitAndDetailsKeepTheExistingSelection() {
        auto store = std::make_unique<MemoryCatalog>();
        store->data = {{2, 2}, {{2, "old.invalid", 80, "A"}}, 2};
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::move(store)));
        const auto first = session::snapshot(sdk);
        const auto instance = first.sdkInstanceId;
        PreviewImport input{QueryId{1}, instance};
        input.source = ManualPasswordNode{"next.invalid", 1080,      "S",
                                          "demo",         "example", PasswordProtocol::Socks5};
        auto preview = query<ImportPreview>(sdk, input);
        QVERIFY(preview && preview->name == "S");
        CommitImport commit{preview->token, first.catalogRevision, first.runtimeRevision};
        QVERIFY(session::submit(sdk, {instance, RequestId{1}, commit}).accepted());
        QTRY_VERIFY(session::result(sdk, instance, 1).status == RequestStatus::succeeded);
        const auto next = session::snapshot(sdk);
        QVERIFY(next.selectedNodeId == NodeId{2} && !next.activeNodeId && !next.connectionEnabled);
        QVERIFY(next.nodeGroups.size() == 1 && next.nodeGroups.front().nodes.size() == 2);
        QVERIFY(next.nodeGroups.front().nodes.back().protocolSummary == "SOCKS5");
        auto details = query<NodeDetails>(
            sdk, GetNodeDetails{QueryId{2}, instance, next.catalogRevision, NodeId{3}, {}, true});
        QVERIFY(details && details->editor && details->editor->authenticated &&
                !details->editor->vless &&
                details->editor->passwordProtocol == PasswordProtocol::Socks5);
        input.queryId = QueryId{3};
        input.source = EditPasswordNode{
            NodeId{3}, next.catalogRevision, {"next.invalid", 1080, "changed", {}, {}}, false};
        QVERIFY(!query<ImportPreview>(sdk, input));
        QVERIFY(session::snapshot(sdk).catalogRevision == next.catalogRevision);
    }

    void cancelLatencyThenRetestDoesNotChangeTheSelectedNode() {
        std::atomic_int probes{};
        std::atomic_bool authorized{}, cancelled{};
        DesktopRequests sdk([] { return true; }, session::catalog(), {}, {},
                            {ProbeMethod::Http, [&](const ProbeTask& task, std::stop_token stop) {
                                 authorized = task.identity.purpose == ProbePurpose::Manual &&
                                              task.identity.method == ProbeMethod::Http &&
                                              !task.identity.generation &&
                                              task.target.nodeId == 2 && task.target.host.empty();
                                 if (++probes == 1) {
                                     while (!stop.stop_requested() &&
                                            std::chrono::steady_clock::now() < task.deadline)
                                         std::this_thread::sleep_for(1ms);
                                     cancelled = stop.stop_requested();
                                     return LatencyResult{task.identity, LatencyStatus::Success,
                                                          500};
                                 }
                                 return LatencyResult{task.identity, LatencyStatus::Success, 10};
                             }});
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        const TestNodeLatency test{{NodeId{2}}, BatchId{77}, CatalogRevision{2}};
        QVERIFY(session::submit(sdk, {instance, RequestId{1}, test}).accepted());
        QTRY_VERIFY_WITH_TIMEOUT(probes.load() == 1, 1500);
        QVERIFY(authorized.load());
        const auto pending = session::result(sdk, instance, 1);
        QVERIFY(pending.validPending() && pending.cancellable && pending.batchId == test.batchId &&
                pending.targetNodeIds == test.nodeIds);
        QVERIFY(!session::submit(sdk, {instance, RequestId{2}, test}).accepted());
        QVERIFY(
            session::submit(sdk, {instance, RequestId{3}, CancelRequest{RequestId{1}}}).accepted());
        QVERIFY(session::result(sdk, instance, 1).status == RequestStatus::cancelled);
        QVERIFY(session::result(sdk, instance, 3).status == RequestStatus::succeeded);
        QVERIFY(session::submit(sdk, {instance, RequestId{4}, test}).accepted());
        QTRY_VERIFY_WITH_TIMEOUT(
            session::result(sdk, instance, 4).status == RequestStatus::succeeded, 3000);
        QTRY_VERIFY_WITH_TIMEOUT(cancelled.load(), 1500);
        QVERIFY(!session::submit(sdk, {instance, RequestId{5}, CancelRequest{RequestId{4}}})
                     .accepted());
        const auto state = session::snapshot(sdk);
        QVERIFY(state.pendingRequestIds.empty() && state.eventSequence == 3 &&
                state.selectedNodeId == NodeId{2} && !state.activeNodeId);
        QVERIFY(state.nodeGroups.front().nodes.front().latencyMilliseconds == 10);
        QCOMPARE(probes.load(), 2);
    }

    void cancellationHasItsOwnOutcomeAndCannotRewriteAnExecutedStart() {
        std::atomic_int calls{};
        std::promise<CommandReceipt> startReceipt, cancelReceipt;
        DesktopRequests sdk([] { return true; }, session::catalog(),
                            [&](const auto&) {
                                ++calls;
                                return true;
                            });
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        sdk.submitCommand(session::start(instance, 1), [&](CommandReceipt receipt) {
            startReceipt.set_value(receipt);
            sdk.submitCommand(
                {instance, RequestId{2}, CancelRequest{RequestId{1}}},
                [&](CommandReceipt reply) { cancelReceipt.set_value(std::move(reply)); });
        });
        QVERIFY(session::await(startReceipt).accepted());
        QVERIFY(session::await(cancelReceipt).accepted());
        auto cancelled = session::afterStart(sdk);
        QVERIFY(cancelled.pendingRequestIds.empty() && cancelled.eventSequence == 2 &&
                !cancelled.connectionEnabled);
        QVERIFY(session::result(sdk, instance, 1).status == RequestStatus::cancelled);
        const auto cancellation = session::result(sdk, instance, 2);
        QVERIFY(cancellation.status == RequestStatus::succeeded &&
                cancellation.operationKind == OperationKind::cancelRequest);
        QCOMPARE(calls.load(), 0);
        QVERIFY(session::submit(sdk, session::start(instance, 3)).accepted());
        QVERIFY(session::afterStart(sdk).connectionEnabled);
        auto late = session::submit(sdk, {instance, RequestId{4}, CancelRequest{RequestId{3}}});
        QVERIFY(!late.accepted() && late.error && late.error->code == "STATE.CONFLICT");
        QVERIFY(session::result(sdk, instance, 4).status == RequestStatus::unknown);
        QVERIFY(session::result(sdk, instance, 3).status == RequestStatus::succeeded);
        auto changed = session::start(instance, 3);
        std::get<SetConnectionEnabled>(changed.payload).nodeId = NodeId{9};
        const auto rejected = session::submit(sdk, changed);
        QVERIFY(rejected.error && rejected.error->code == "REQUEST.CONFLICT");
        const auto state = session::snapshot(sdk);
        QVERIFY(state.eventSequence == 3 && state.activeNodeId == NodeId{2});
        QCOMPARE(calls.load(), 1);
    }

    void evictedUnknownAndForeignRequestsCannotRunAgain() {
        std::atomic_int calls{};
        DesktopRequests sdk([] { return true; }, session::catalog(),
                            [&](const auto&) {
                                ++calls;
                                return true;
                            });
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        QVERIFY(session::submit(sdk, session::start(instance, 1)).accepted());
        QVERIFY(session::afterStart(sdk).connectionEnabled);
        for (std::uint64_t request = 2; request <= 17; ++request) {
            QVERIFY(session::submit(sdk, session::stop(instance, request)).accepted());
        }
        QVERIFY(session::result(sdk, instance, 1).status == RequestStatus::expired);
        QVERIFY(session::result(sdk, instance, 99).status == RequestStatus::unknown);
        const SdkInstanceId other{instance.value + 1};
        QVERIFY(session::result(sdk, other, 17).status == RequestStatus::instanceChanged);
        auto replay = session::submit(sdk, session::start(instance, 1));
        QVERIFY(replay.error && replay.error->code == "REQUEST.EXPIRED");
        QVERIFY(!session::submit(sdk, session::start(other, 1)).accepted());
        const auto state = session::snapshot(sdk);
        QVERIFY(!state.connectionEnabled && state.eventSequence == 17 &&
                state.pendingRequestIds.empty());
        QCOMPARE(calls.load(), 1);
    }

    // D00.3 · B05-1、B05-4。先暂停决策队列，验证提交和放弃等待都无需等到回复。
    void snapshotReturnsBeforeDeliveryAndRepliesOnceWithoutSubscription() {
        std::promise<SdkInstanceId> entered;
        std::promise<void> resume;
        std::promise<SnapshotReply> delivered;
        std::atomic_bool timedOut{};
        std::atomic_int replies{};
        std::atomic_int abandonedReplies{};
        std::atomic_int stops{};
        auto store = std::make_unique<MemoryCatalog>();
        auto& memory = *store;
        DesktopRequests sdk(
            [&] {
                ++stops;
                return true;
            },
            std::make_unique<OfflineCatalog>(std::move(store)));
        DesktopQueries& queries = sdk;
        auto barrier =
            queries.runQuery(GetDesktopSnapshot{QueryId{1}},
                             [&, gate = resume.get_future().share()](SnapshotReply value) {
                                 entered.set_value(value.sdkInstanceId);
                                 timedOut = gate.wait_for(5s) != std::future_status::ready;
                             });
        const auto instance = receive(entered);
        QVERIFY(instance && instance->valid());

        const GetDesktopSnapshot read{QueryId{2}, {1, 9}};
        auto kept = queries.runQuery(read, [&](SnapshotReply value) {
            // M26 隔离接收方异常，不能依赖第二次 set_value 抛错来发现重复回复。
            if (++replies == 1) {
                delivered.set_value(std::move(value));
            }
        });
        auto cancelled = queries.runQuery(GetRequestResult{QueryId{3}, *instance, RequestId{7}},
                                          [&](RequestResultReply) { ++abandonedReplies; });
        cancelled.cancel();
        cancelled.cancel();
        {
            auto released = queries.runQuery(GetDesktopSnapshot{QueryId{4}},
                                             [&](SnapshotReply) { ++abandonedReplies; });
        }
        const bool waiting = replies.load() == 0 && abandonedReplies.load() == 0;
        resume.set_value();
        auto reply = receive(delivered);
        QVERIFY(waiting && !timedOut.load());
        QVERIFY(reply && kept.queryId() == read.queryId && reply->queryId == read.queryId);
        QVERIFY(reply->sdkInstanceId == *instance && reply->protocolVersion.supported());
        const auto* snapshot = std::get_if<DesktopSnapshot>(&reply->result);
        QVERIFY(snapshot && snapshot->catalogAvailable && snapshot->sdkInstanceId == *instance);
        kept.cancel();

        // 后续快照排在已放弃的两个查询之后，检查真实 M27 发布点与端口副作用。
        auto after = query<DesktopSnapshot>(queries, GetDesktopSnapshot{QueryId{5}});
        QVERIFY(after && after->sdkInstanceId == *instance && after->eventSequence == 0);
        QVERIFY(after->pendingRequestIds.empty() && after->recentRequestResults.empty());
        QCOMPARE(replies.load(), 1);
        QCOMPARE(abandonedReplies.load(), 0);
        QCOMPARE(memory.writes.load(), 0);
        QCOMPARE(stops.load(), 0);
    }

    // D00.3 · B05-1、B05-2。未知主版本不能建立订阅、读取快照或登记写入。
    void publicPortsRejectUnknownMajorAndAcceptNewerMinor() {
        constexpr ProtocolVersion incompatible{2, 0};
        constexpr ProtocolVersion compatible{1, 9};
        std::promise<SnapshotReply> rejectedRead;
        std::promise<DesktopEvent> rejectedStream;
        std::promise<DesktopEvent> delivered;
        std::atomic_int readErrors{};
        std::atomic_int streamErrors{};
        std::atomic_int stops{};
        DesktopRequests sdk([&] {
            ++stops;
            return true;
        });
        DesktopQueries& queries = sdk;
        DesktopEvents& events = sdk;
        auto read = queries.runQuery(GetDesktopSnapshot{QueryId{1}, incompatible},
                                     [&](SnapshotReply value) {
                                         if (++readErrors == 1) {
                                             rejectedRead.set_value(std::move(value));
                                         }
                                     });
        auto reply = receive(rejectedRead);
        QVERIFY(reply && reply->queryId == read.queryId() && reply->protocolVersion.supported());
        const auto* error = std::get_if<PublicError>(&reply->result);
        QVERIFY(error && error->valid() && error->code == "INPUT.INVALID" && !error->requestId);
        auto initial = query<DesktopSnapshot>(queries, GetDesktopSnapshot{QueryId{2}, compatible});
        QVERIFY(initial && initial->sdkInstanceId == reply->sdkInstanceId);
        const auto instance = initial->sdkInstanceId;
        auto rejected =
            events.subscribeToDesktopEvents({instance, 0, incompatible}, [&](DesktopEvent value) {
                if (++streamErrors == 1) {
                    rejectedStream.set_value(std::move(value));
                }
            });
        auto failure = receive(rejectedStream);
        QVERIFY(failure && failure->sdkInstanceId == instance && failure->eventSequence == 0);
        const auto* reason = std::get_if<PublicError>(&failure->payload);
        QVERIFY(reason && reason->valid() && reason->code == "INPUT.INVALID" && !reason->requestId);
        auto denied =
            submit(sdk, {instance, RequestId{1}, SetConnectionEnabled{false}, incompatible});
        QVERIFY(denied && !denied->accepted() && denied->error && denied->error->valid());
        QVERIFY(denied->error->code == "INPUT.INVALID" && denied->error->requestId == RequestId{1});
        auto missing = query<RequestResult>(
            queries, GetRequestResult{QueryId{3}, instance, RequestId{1}, compatible});
        QVERIFY(missing && missing->status == RequestStatus::unknown);
        QCOMPARE(stops.load(), 0);

        auto stream =
            events.subscribeToDesktopEvents({instance, 0, compatible}, [&](DesktopEvent value) {
                delivered.set_value(std::move(value));
            });
        auto accepted =
            submit(sdk, {instance, RequestId{2}, SetConnectionEnabled{false}, compatible});
        QVERIFY(accepted && accepted->accepted());
        auto event = receive(delivered);
        QVERIFY(event && event->sdkInstanceId == instance && event->eventSequence == 1);
        const auto* result = std::get_if<RequestResult>(&event->payload);
        QVERIFY(result && result->requestId == RequestId{2} &&
                result->status == RequestStatus::succeeded);
        QCOMPARE(stops.load(), 1);
        QCOMPARE(readErrors.load(), 1);
        QCOMPARE(streamErrors.load(), 1);
    }

    void cancelledCommitCannotLeaveAnAuthenticatedPreviewReusable() {
        // 用第二项准备工作暂停目录线程，保证第一项确认已受理但尚未交给存储。
        std::promise<void> entered, resume;
        auto gate = resume.get_future();
        std::atomic_int protectedCount{}, replies{};
        auto store = std::make_unique<MemoryCatalog>();
        auto& memory = *store;
        memory.beforeProtection = [&] {
            if (++protectedCount == 2) {
                entered.set_value();
                (void)gate.wait_for(5s);
            }
        };
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::move(store)));
        auto initial = session::snapshot(sdk);
        const auto instance = initial.sdkInstanceId;
        PreviewImport input{QueryId{1}, instance};
        input.source = AuthenticatedHttp{"demo.invalid", 8080, "A", "demo", "example"};
        auto first = query<ImportPreview>(sdk, input);
        QVERIFY(first && first->name == "A" && memory.writes == 0);
        input.queryId = QueryId{2};
        auto waiting = sdk.runQuery(std::move(input), [&](PreviewReply) { ++replies; });
        QVERIFY(entered.get_future().wait_for(3s) == std::future_status::ready);
        waiting.cancel();
        const CommitImport commit{first->token, initial.catalogRevision, initial.runtimeRevision};
        QVERIFY(session::submit(sdk, {instance, RequestId{1}, commit}).accepted());
        QVERIFY(session::result(sdk, instance, 1).cancellable);
        QVERIFY(
            session::submit(sdk, {instance, RequestId{2}, CancelRequest{RequestId{1}}}).accepted());
        resume.set_value();
        QTRY_VERIFY(session::result(sdk, instance, 1).status == RequestStatus::cancelled);
        QTRY_VERIFY(session::result(sdk, instance, 2).status == RequestStatus::succeeded);
        QVERIFY(session::submit(sdk, {instance, RequestId{3}, commit}).accepted());
        QTRY_VERIFY(session::result(sdk, instance, 3).status != RequestStatus::pending);
        QCOMPARE(memory.writes.load(), 0);
        QCOMPARE(replies.load(), 0);
        auto retry = session::result(sdk, instance, 3);
        QVERIFY(retry.status == RequestStatus::failed && retry.error &&
                retry.error->code == "CATALOG.STALE");
        QVERIFY(session::snapshot(sdk).nodeGroups.empty());
    }

    void offlineCatalogHonorsPreviewScopeVersionsReplayAndSelection() {
        std::array<std::promise<DesktopEvent>, 8> events;
        auto store = std::make_unique<MemoryCatalog>();
        auto& memory = *store;
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::move(store)));
        auto initial = query<DesktopSnapshot>(sdk, GetDesktopSnapshot{QueryId{1}});
        QVERIFY(initial && initial->catalogAvailable && initial->nodeGroups.empty());
        const auto instance = initial->sdkInstanceId;
        auto stream = sdk.subscribeToDesktopEvents({instance, 0}, [&](DesktopEvent event) {
            events.at(event.eventSequence).set_value(std::move(event));
        });
        auto preview = [&](std::uint64_t queryId, std::string name) {
            return query<ImportPreview>(sdk,
                                        PreviewImport{QueryId{queryId}, instance,
                                                      "sensitive.invalid", 8080, std::move(name)});
        };
        auto action = [&](std::uint64_t requestId, CommandPayload operation) {
            return submit(sdk, {instance, RequestId{requestId}, std::move(operation)});
        };
        const auto catalog = initial->catalogRevision;
        const auto runtime = initial->runtimeRevision;
        auto cancelled = preview(2, "");
        QVERIFY(cancelled && cancelled->name.find("sensitive.invalid") == std::string::npos);
        QCOMPARE(memory.writes.load(), 0);
        auto release = action(1, ReleaseImportPreview{cancelled->token});
        auto revoked = action(2, CommitImport{cancelled->token, catalog, runtime});
        QVERIFY(release && release->accepted() && revoked && revoked->accepted());
        auto released = receive(events.at(1));
        auto expired = receive(events.at(2));
        QVERIFY(released && expired && !released->catalogSnapshot && !expired->catalogSnapshot);
        QVERIFY(std::get<RequestResult>(released->payload).status == RequestStatus::succeeded);
        const auto failure = std::get<RequestResult>(expired->payload);
        QVERIFY(failure.status == RequestStatus::failed && failure.error->code == "CATALOG.STALE");
        QCOMPARE(memory.writes.load(), 0);

        auto first = preview(3, "A");
        QVERIFY(first);
        auto oldCatalog =
            action(11, CommitImport{first->token, CatalogRevision{catalog.value + 1}, runtime});
        auto oldRuntime =
            action(12, CommitImport{first->token, catalog, RuntimeRevision{runtime.value + 1}});
        QVERIFY(oldCatalog && oldCatalog->error && oldCatalog->error->code == "CATALOG.STALE");
        QVERIFY(oldRuntime && oldRuntime->error && oldRuntime->error->code == "RUNTIME.STALE");
        QCOMPARE(memory.writes.load(), 0);
        const CommitImport addA{first->token, catalog, runtime};
        auto accepted = action(3, addA);
        QVERIFY(accepted && accepted->accepted());
        auto firstEvent = receive(events.at(3));
        QVERIFY(firstEvent && firstEvent->catalogSnapshot);
        auto a = firstEvent->catalogSnapshot;
        QVERIFY(a->selectedNodeId && !a->activeNodeId && !a->connectionEnabled);
        QCOMPARE(a->nodeGroups.at(0).nodes.at(0).displayName, std::string{"A"});
        QVERIFY(a->eventSequence == firstEvent->eventSequence && a->pendingRequestIds.empty());
        auto replay = action(3, addA);
        auto conflict = action(3, ReleaseImportPreview{first->token});
        auto stale = action(8, ClearAllNodes{catalog, runtime, {{}, catalog, runtime}});
        QVERIFY(replay && replay->accepted());
        QVERIFY(conflict && conflict->error && conflict->error->code == "REQUEST.CONFLICT");
        QVERIFY(stale && stale->error && stale->error->code == "CATALOG.STALE");
        QCOMPARE(memory.writes.load(), 1);
        // 核销先到，晚到取消不能篡改原请求。
        const auto late = action(10, CancelRequest{RequestId{3}});
        QVERIFY(late && !late->accepted());
        QVERIFY(session::result(sdk, instance, 3).status == RequestStatus::succeeded);
        auto second = preview(4, "B");
        QVERIFY(second);
        accepted = action(4, CommitImport{second->token, a->catalogRevision, a->runtimeRevision});
        QVERIFY(accepted && accepted->accepted());
        auto secondEvent = receive(events.at(4));
        QVERIFY(secondEvent && secondEvent->catalogSnapshot);
        auto b = secondEvent->catalogSnapshot;
        const auto id = b->nodeGroups.at(0).nodes.at(1).nodeId;
        QVERIFY(id != a->selectedNodeId && b->selectedNodeId == a->selectedNodeId);
        accepted = action(5, SelectNode{id, b->catalogRevision, b->runtimeRevision});
        QVERIFY(accepted && accepted->accepted());
        auto selection = receive(events.at(5));
        QVERIFY(selection && selection->catalogSnapshot &&
                selection->catalogSnapshot->selectedNodeId == id);
        auto selected = selection->catalogSnapshot;
        const auto firstId = selected->nodeGroups.at(0).nodes.at(0).nodeId;
        auto details = query<NodeDetails>(
            sdk, GetNodeDetails{QueryId{21}, instance, selected->catalogRevision, firstId});
        QVERIFY(details && details->node.nodeId == firstId && details->node.displayName == "A");
        QVERIFY(!details->editor);
        auto editing = query<NodeDetails>(
            sdk,
            GetNodeDetails{QueryId{61}, instance, selected->catalogRevision, firstId, {}, true});
        QVERIFY(editing && editing->editor && !editing->editor->host.empty() &&
                editing->editor->port > 0);
        QVERIFY(details->groupName == "本地" && details->node.protocolSummary == "HTTP");
        QVERIFY(!details->udpForwarding && details->tcpFastOpen == false &&
                !details->node.latencyMilliseconds);
        const auto unchanged = session::snapshot(sdk);
        QVERIFY(unchanged.selectedNodeId == id &&
                unchanged.eventSequence == selected->eventSequence);
        QVERIFY(!query<NodeDetails>(sdk, GetNodeDetails{QueryId{22}, instance, catalog, firstId}));
        QVERIFY(!query<NodeDetails>(
            sdk, GetNodeDetails{QueryId{23}, instance, selected->catalogRevision, NodeId{900}}));
        QVERIFY(
            !query<NodeDetails>(sdk, GetNodeDetails{QueryId{24}, SdkInstanceId{instance.value + 1},
                                                    selected->catalogRevision, firstId}));
        QVERIFY(selected->catalogRevision == b->catalogRevision &&
                selected->runtimeRevision != b->runtimeRevision);
        stale = action(9, SetNodeFavorite{id, true, b->catalogRevision, b->runtimeRevision});
        QVERIFY(stale && stale->error && stale->error->code == "RUNTIME.STALE");
        accepted = action(
            6, SetNodeFavorite{id, true, selected->catalogRevision, selected->runtimeRevision});
        QVERIFY(accepted && accepted->accepted());
        auto favorite = receive(events.at(6));
        QVERIFY(favorite && favorite->catalogSnapshot);
        auto marked = favorite->catalogSnapshot;
        QVERIFY(marked->selectedNodeId == id && marked->nodeGroups.at(0).nodes.at(1).favorite);
        QVERIFY(!selected->nodeGroups.at(0).nodes.at(1).favorite);
        NodeRemovalConfirmation confirmation{
            {}, marked->catalogRevision, marked->runtimeRevision, {}, id};
        auto wrong = confirmation;
        wrong.selectedNodeId = NodeId{999};
        auto refused =
            action(41, ClearAllNodes{marked->catalogRevision, marked->runtimeRevision, wrong});
        QVERIFY(refused && !refused->accepted());
        QCOMPARE(memory.writes.load(), 4);
        accepted = action(
            7, ClearAllNodes{marked->catalogRevision, marked->runtimeRevision, confirmation});
        QVERIFY(accepted && accepted->accepted());
        auto cleared = receive(events.at(7));
        QVERIFY(cleared && cleared->catalogSnapshot && !cleared->catalogSnapshot->selectedNodeId);
        QVERIFY(cleared->catalogSnapshot->nodeGroups.empty());
        QCOMPARE(memory.writes.load(), 5);
        auto stored =
            query<RequestResult>(sdk, GetRequestResult{QueryId{5}, instance, RequestId{5}});
        QVERIFY(stored && stored->status == RequestStatus::succeeded && stored->targetNodeId == id);
        QCOMPARE(*stored->eventSequence, selection->eventSequence);
    }

    void uncertainCommitPublishesOneFailureThenOnlyReconcilesFacts() {
        std::promise<DesktopEvent> first;
        std::promise<DesktopEvent> second;
        auto store = std::make_unique<MemoryCatalog>();
        auto& memory = *store;
        memory.loseReceipt = true;
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::move(store)));
        auto before = query<DesktopSnapshot>(sdk, GetDesktopSnapshot{QueryId{1}});
        QVERIFY(before && before->catalogAvailable);
        auto instance = before->sdkInstanceId;
        auto stream = sdk.subscribeToDesktopEvents({instance, 0}, [&](DesktopEvent event) {
            (event.eventSequence == 1 ? first : second).set_value(std::move(event));
        });
        auto preview = query<ImportPreview>(
            sdk, PreviewImport{QueryId{2}, instance, "server.invalid", 8080, "A"});
        QVERIFY(preview);
        const DesktopCommand write{
            instance, RequestId{1},
            CommitImport{preview->token, before->catalogRevision, before->runtimeRevision}};
        auto receipt = submit(sdk, write);
        QVERIFY(receipt && receipt->accepted());
        auto failed = receive(first);
        auto verified = receive(second);
        QVERIFY(failed && verified && failed->catalogSnapshot && verified->catalogSnapshot);
        QVERIFY(!failed->catalogSnapshot->catalogAvailable &&
                failed->catalogSnapshot->nodeGroups.empty());
        QVERIFY(verified->catalogSnapshot->catalogAvailable &&
                verified->catalogSnapshot->selectedNodeId);
        QVERIFY(std::holds_alternative<RuntimeStateReconciled>(verified->payload));
        const auto verification = verified->catalogSnapshot->catalogVerification;
        QVERIFY(verification && verification->requestId == write.requestId);
        QCOMPARE(verification->status, CatalogCommitStatus::committed);
        QCOMPARE(verified->catalogSnapshot->recentRequestResults.size(), 1u);
        auto result =
            query<RequestResult>(sdk, GetRequestResult{QueryId{3}, instance, RequestId{1}});
        QVERIFY(result && result->status == RequestStatus::failed && result->error);
        QVERIFY(result->error->code == "RUNTIME.UNCONFIRMED" && result->eventSequence == 1);
        auto repeated = submit(sdk, write);
        QVERIFY(repeated && repeated->accepted());
        QCOMPARE(memory.writes.load(), 1);
        QCOMPARE(memory.inspections.load(), 2);
    }

    void fullQueueResolvesReplayAndConflictBeforeRefusingNewRequest() {
        std::promise<SdkInstanceId> entered;
        std::promise<void> resume;
        std::promise<SnapshotReply> drained;
        std::promise<SnapshotReply> afterRetry;
        std::atomic_int stops{};
        std::atomic_int accepted{};
        std::atomic_int conflict{};
        std::atomic_int busy{};
        DesktopRequests sdk([&] {
            ++stops;
            return true;
        });
        DesktopCommands& commands = sdk;
        DesktopQueries& queries = sdk;
        auto barrier =
            queries.runQuery(GetDesktopSnapshot{QueryId{1}},
                             [&, gate = resume.get_future().share()](SnapshotReply value) {
                                 entered.set_value(value.sdkInstanceId);
                                 gate.wait_for(5s);
                             });
        auto started = entered.get_future();
        QVERIFY(started.wait_for(3s) == std::future_status::ready);
        const auto instance = started.get();
        const auto receive = [&](CommandReceipt reply) {
            if (reply.accepted()) {
                ++accepted;
            } else if (reply.error->code == "REQUEST.CONFLICT") {
                ++conflict;
            } else if (reply.error->code == "REQUEST.BUSY") {
                ++busy;
            }
        };
        for (std::uint64_t id = 1; id <= 64; ++id) {
            commands.submitCommand({instance, RequestId{id}, SetConnectionEnabled{false}}, receive);
        }
        commands.submitCommand({instance, RequestId{1}, SetConnectionEnabled{false}}, receive);
        commands.submitCommand({instance, RequestId{1}, SetConnectionEnabled{false, NodeId{2}}},
                               receive);
        DesktopCommand overflow{instance, RequestId{65}, SetConnectionEnabled{false}};
        commands.submitCommand(overflow, receive);
        auto end = queries.runQuery(GetDesktopSnapshot{QueryId{2}}, [&](SnapshotReply value) {
            drained.set_value(std::move(value));
        });
        resume.set_value();
        auto snapshot = drained.get_future();
        QVERIFY(snapshot.wait_for(3s) == std::future_status::ready);
        QCOMPARE(std::get<DesktopSnapshot>(snapshot.get().result).eventSequence, 64u);
        QCOMPARE(accepted.load(), 65);
        QCOMPARE(conflict.load(), 1);
        QCOMPARE(busy.load(), 1);
        commands.submitCommand(overflow, receive);
        auto last = queries.runQuery(GetDesktopSnapshot{QueryId{3}}, [&](SnapshotReply value) {
            afterRetry.set_value(std::move(value));
        });
        auto retried = afterRetry.get_future();
        QVERIFY(retried.wait_for(3s) == std::future_status::ready);
        QCOMPARE(std::get<DesktopSnapshot>(retried.get().result).eventSequence, 65u);
        QCOMPARE(stops.load(), 65);
        QCOMPARE(accepted.load(), 66);
    }

    void replayAcrossReadAndSubscribeAndReenterQuery() {
        std::promise<SnapshotReply> before;
        std::promise<RequestResultReply> recovered;
        std::promise<DesktopEvent> delivered;
        std::promise<CommandReceipt> first;
        std::promise<CommandReceipt> second;
        std::promise<CommandReceipt> conflict;
        std::promise<CommandReceipt> unsupported;
        std::atomic_int stops{};
        QueryHandle lookup;
        DesktopRequests sdk([&] {
            ++stops;
            return true;
        });
        DesktopCommands& commands = sdk;
        DesktopQueries& queries = sdk;
        DesktopEvents& events = sdk;
        auto initial = queries.runQuery(GetDesktopSnapshot{QueryId{1}}, [&](SnapshotReply reply) {
            before.set_value(std::move(reply));
        });
        auto initialReply = before.get_future();
        QVERIFY(initialReply.wait_for(3s) == std::future_status::ready);
        auto snapshot = std::get<DesktopSnapshot>(initialReply.get().result);
        QVERIFY(snapshot.nodeGroups.empty() && snapshot.connectionState == ConnectionState::off);
        DesktopCommand stop{snapshot.sdkInstanceId, RequestId{10}, SetConnectionEnabled{false}};
        std::jthread one([&] {
            commands.submitCommand(stop, [&](CommandReceipt value) { first.set_value(value); });
        });
        std::jthread two([&] {
            commands.submitCommand(stop, [&](CommandReceipt value) { second.set_value(value); });
        });
        one.join();
        two.join();
        auto firstReply = first.get_future();
        auto secondReply = second.get_future();
        QVERIFY(firstReply.wait_for(3s) == std::future_status::ready);
        QVERIFY(secondReply.wait_for(3s) == std::future_status::ready);
        QVERIFY(firstReply.get().accepted() && secondReply.get().accepted());

        auto subscription = events.subscribeToDesktopEvents(
            {snapshot.sdkInstanceId, snapshot.eventSequence}, [&](DesktopEvent event) {
                lookup = queries.runQuery(
                    GetRequestResult{QueryId{2}, snapshot.sdkInstanceId, stop.requestId},
                    [&](RequestResultReply reply) { recovered.set_value(std::move(reply)); });
                delivered.set_value(std::move(event));
            });
        auto event = delivered.get_future();
        auto read = recovered.get_future();
        QVERIFY(event.wait_for(3s) == std::future_status::ready);
        QVERIFY(read.wait_for(3s) == std::future_status::ready);
        auto terminal = std::get<RequestResult>(event.get().payload);
        auto stored = std::get<RequestResult>(read.get().result);
        QVERIFY(terminal.status == RequestStatus::succeeded);
        QVERIFY(stored.requestId == terminal.requestId && stored.status == terminal.status);
        QCOMPARE(*stored.eventSequence, 1u);
        subscription.release();
        SetConnectionEnabled start{true, NodeId{4}, CatalogRevision{1}, RuntimeRevision{1}};
        commands.submitCommand({snapshot.sdkInstanceId, stop.requestId, start},
                               [&](CommandReceipt value) { conflict.set_value(value); });
        commands.submitCommand({snapshot.sdkInstanceId, RequestId{11}, start},
                               [&](CommandReceipt value) { unsupported.set_value(value); });
        auto changed = conflict.get_future();
        auto refused = unsupported.get_future();
        QVERIFY(changed.wait_for(3s) == std::future_status::ready);
        QVERIFY(refused.wait_for(3s) == std::future_status::ready);
        const auto changedReceipt = changed.get();
        const auto refusedReceipt = refused.get();
        QVERIFY(changedReceipt.error && changedReceipt.error->code == "REQUEST.CONFLICT");
        QVERIFY(refusedReceipt.error && refusedReceipt.error->code == "FEATURE.UNSUPPORTED");
        QCOMPARE(stops.load(), 1);
    }
};

QTEST_APPLESS_MAIN(ApplicationContractTest)
#include "B05-sdk-application-to-contract.integration-tests.moc"
