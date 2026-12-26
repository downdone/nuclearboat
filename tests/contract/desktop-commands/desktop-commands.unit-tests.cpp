// U13-1 至 U13-6 · 验证写请求身份、版本与授权字段。仅检查消息，不执行写入。
#include "desktop-commands.hpp"

#include <QtTest/QTest>

#include <functional>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

using namespace nuclearboat::contract;

class DesktopCommandsTest : public QObject {
    Q_OBJECT

    static bool validPayload(CommandPayload payload) {
        return DesktopCommand{SdkInstanceId{1}, RequestId{7}, std::move(payload)}.validPayload();
    }

private slots:
    void earlyResumeRequiresTheIssuedPauseId() {
        const DesktopCommand request{SdkInstanceId{1}, RequestId{9}, ResumeConnection{18}};
        QVERIFY(request.validEnvelope() && request.validPayload() && !request.isStop());
        QVERIFY(!validPayload(ResumeConnection{}));
        QVERIFY(request.payload != CommandPayload{ResumeConnection{19}});
        QVERIFY(request.payload != CommandPayload{PauseConnection{RuntimeGeneration{18}}});
        QVERIFY(request.payload != CommandPayload{SetConnectionEnabled{false}});
    }

    void pauseBindsTheCurrentGenerationToFiveMinutesWithoutStoppingTheIntent() {
        const PauseConnection pause{RuntimeGeneration{7}};
        const DesktopCommand request{SdkInstanceId{1}, RequestId{6}, pause};
        QVERIFY(request.validEnvelope() && request.validPayload() && !request.isStop());
        QCOMPARE(pause.durationSeconds, 300u);
        QVERIFY(!validPayload(PauseConnection{RuntimeGeneration{}}));
        for (const auto duration : {0u, 1u, 299u, 301u, 3600u})
            QVERIFY(!validPayload(PauseConnection{RuntimeGeneration{7}, duration}));
        QVERIFY(request.payload != CommandPayload{PauseConnection{RuntimeGeneration{8}}});
        QVERIFY(request.payload != CommandPayload{SetConnectionEnabled{false}});
    }

    void selectingSceneRequiresAnExplicitKnownScene() {
        SetRouteMode choose{RouteMode::scene, CatalogRevision{5}, RuntimeRevision{2},
                            SceneId::publicNetwork};
        QVERIFY(validPayload(choose));
        choose.sceneId = static_cast<SceneId>(42);
        QVERIFY(!validPayload(choose));
        choose.sceneId = SceneId::office;
        choose.routeMode = RouteMode::proxy;
        QVERIFY(!validPayload(choose));
    }

    void modeTargetsAreVersionedAndSeparateFromScenes() {
        SetRouteMode mode{RouteMode::proxy, CatalogRevision{5}, RuntimeRevision{2}};
        QVERIFY(validPayload(mode));
        mode.routeMode = RouteMode::profile;
        QVERIFY(validPayload(mode));
        mode.routeMode = RouteMode::direct;
        QVERIFY(validPayload(mode));
        mode.routeMode = RouteMode::scene;
        QVERIFY(!validPayload(mode));
        mode.routeMode = RouteMode::proxy;
        mode.runtimeRevision = {};
        QVERIFY(!validPayload(mode));
    }

    void commitPurposeMustMatchBothTokenBits() {
        for (const auto bits : {0ull, 1ull, 2ull, 3ull}) {
            const PreviewToken token{(bits << 62) | 9};
            for (bool demo : {false, true}) {
                for (bool profile : {false, true}) {
                    for (bool subscription : {false, true}) {
                        const CommitImport command{
                            token,   CatalogRevision{1}, RuntimeRevision{1}, demo,
                            profile, subscription};
                        QCOMPARE(validPayload(command), subscription == (bits == 3) &&
                                                            demo == (bits == 2) &&
                                                            profile == (bits == 1));
                    }
                }
            }
            QVERIFY(validPayload(ReleaseImportPreview{token}));
            const ReplaceNodeSubscriptionSource change{SubscriptionId{1}, token, CatalogRevision{1},
                                                       RuntimeRevision{1}};
            QVERIFY(!validPayload(change));
        }
    }

    void changingProbeMethodIsSeparateFromMeasurement() {
        using Method = DesktopProbeMethod;
        for (auto value : {Method::Tcp, Method::Http, Method::Icmp}) {
            const CommandPayload payload = UpdateDesktopPreferences{1, value};
            QVERIFY(validPayload(payload));
            QVERIFY(!std::holds_alternative<TestNodeLatency>(payload));
        }
        QVERIFY(!validPayload(UpdateDesktopPreferences{0, Method::Icmp}));
        QVERIFY(!validPayload(UpdateDesktopPreferences{1, static_cast<Method>(3)}));
        static_assert(!std::is_constructible_v<CommandPayload, Method>);
    }

    void retentionIsAPreferenceWithoutLogDeletionAuthority() {
        using Retention = DesktopLogRetention;
        for (auto value :
             {Retention::Off, Retention::Hours24, Retention::Days7, Retention::Days30}) {
            const CommandPayload payload = UpdateDesktopPreferences{5, value};
            QVERIFY(validPayload(payload));
            QVERIFY(!std::holds_alternative<ClearActivityLogs>(payload));
        }
        QVERIFY(!validPayload(UpdateDesktopPreferences{0, Retention::Days7}));
        QVERIFY(!validPayload(UpdateDesktopPreferences{1, static_cast<Retention>(4)}));
        static_assert(!std::is_constructible_v<CommandPayload, Retention>);
    }

    void preferenceSwitchRequiresKnownTargetAndExplicitValue() {
        for (auto option : {PreferenceSwitch::VpnReminder, PreferenceSwitch::GentlePolicy,
                            PreferenceSwitch::ExcludeRoute, PreferenceSwitch::LightMode}) {
            QVERIFY(validPayload(UpdateDesktopPreferences{8, SetPreferenceSwitch{option, true}}));
            QVERIFY(validPayload(UpdateDesktopPreferences{8, SetPreferenceSwitch{option, false}}));
        }
        QVERIFY(!validPayload(UpdateDesktopPreferences{
            0, SetPreferenceSwitch{PreferenceSwitch::ExcludeRoute, true}}));
        QVERIFY(!validPayload(UpdateDesktopPreferences{
            1, SetPreferenceSwitch{static_cast<PreferenceSwitch>(4), false}}));
    }

    void frequencyRequiresOneKnownTargetAndOneKnownInterval() {
        using Frequency = DesktopUpdateFrequency;
        for (const auto target :
             {UpdateTarget::Profiles, UpdateTarget::Subscriptions, UpdateTarget::RegionDatabase})
            for (const auto value :
                 {Frequency::Manual, Frequency::Hours6, Frequency::Daily, Frequency::Weekly})
                QVERIFY(
                    validPayload(UpdateDesktopPreferences{1, SetUpdateFrequency{target, value}}));
        QVERIFY(!validPayload(UpdateDesktopPreferences{
            0, SetUpdateFrequency{UpdateTarget::Profiles, Frequency::Daily}}));
        QVERIFY(!validPayload(UpdateDesktopPreferences{
            1, SetUpdateFrequency{static_cast<UpdateTarget>(3), Frequency::Daily}}));
        QVERIFY(!validPayload(UpdateDesktopPreferences{
            1, SetUpdateFrequency{UpdateTarget::Subscriptions, static_cast<Frequency>(-1)}}));
    }

    void preferencesRequireKnownLanguageAndConfirmedVersion() {
        QVERIFY(validPayload(UpdateDesktopPreferences{1, DesktopLanguage::English}));
        QVERIFY(!validPayload(UpdateDesktopPreferences{0, DesktopLanguage::Default}));
        QVERIFY(!validPayload(UpdateDesktopPreferences{1, static_cast<DesktopLanguage>(3)}));
    }
    void importSelectionAndClearRequireDedicatedScope() {
        static_assert(!std::is_convertible_v<PreviewToken, RequestId>);
        static_assert(!std::is_constructible_v<ReleaseImportPreview, NodeId>);
        const CatalogRevision catalog{3};
        const RuntimeRevision runtime{2};
        DesktopCommand command{SdkInstanceId{3}, RequestId{7},
                               CommitImport{PreviewToken{42}, catalog, runtime}};
        QVERIFY(command.validPayload() && !command.isStop());
        command.payload = CommitImport{{}, catalog, runtime};
        QVERIFY(!command.validPayload());
        command.payload = CommitImport{PreviewToken{42}, {}, runtime};
        QVERIFY(!command.validPayload());
        const auto subscription = PreviewToken{3ull << 62};
        for (bool demoFlag : {false, true}) {
            command.payload = CommitImport{subscription, catalog, runtime, demoFlag};
            QVERIFY(!command.validPayload());
        }
        const auto demo = PreviewToken{1ull << 63};
        command.payload = CommitImport{demo, catalog, runtime};
        QVERIFY(!command.validPayload());
        command.payload = CommitImport{PreviewToken{42}, catalog, runtime, true};
        QVERIFY(!command.validPayload());
        command.payload = CommitImport{demo, catalog, runtime, true};
        QVERIFY(command.validPayload());
        command.payload = CommitImport{demo, catalog, {}, true};
        QVERIFY(!command.validPayload());
        command.payload = ReleaseImportPreview{demo};
        QVERIFY(command.validPayload());
        command.payload = ReleaseImportPreview{PreviewToken{42}};
        QVERIFY(command.validPayload());
        command.payload = ReleaseImportPreview{};
        QVERIFY(!command.validPayload());
        command.payload = SelectNode{NodeId{1}, catalog, {}};
        QVERIFY(!command.validPayload());
        command.payload = SetNodeFavorite{NodeId{1}, false, catalog, runtime};
        QVERIFY(command.validPayload());
        command.payload = SetNodeFavorite{{}, true, catalog, runtime};
        QVERIFY(!command.validPayload());
        command.payload = ClearAllNodes{catalog, runtime};
        QVERIFY(!command.validPayload());
        command.payload = ClearAllNodes{catalog, runtime, {{}, catalog, runtime}};
        QVERIFY(command.validPayload());
        command.payload = ClearAllNodes{{}, runtime};
        QVERIFY(!command.validPayload());
    }

    // U13-1 · 结构化绑定同时限制字段范围，受理回执不能添加实际出口或选择事实。
    void movingSelectionPreservesIdentityAndReceiptOnlyConfirmsAcceptance() {
        using Submit =
            void (DesktopCommands::*)(DesktopCommand, std::function<void(CommandReceipt)>);
        static_assert(std::is_same_v<decltype(&DesktopCommands::submitCommand), Submit>);
        static_assert(!std::is_convertible_v<QueryId, RequestId>);
        static_assert(!std::is_convertible_v<NodeId, RequestId>);
        static_assert(!std::is_convertible_v<CatalogRevision, RuntimeRevision>);
        DesktopCommand source{SdkInstanceId{2},
                              RequestId{3},
                              SelectNode{NodeId{9}, CatalogRevision{1}, RuntimeRevision{5}},
                              {1, 10}};
        const auto moved = std::move(source);
        QVERIFY(moved.validEnvelope() && moved.validPayload());
        const auto& [instance, request, payload, version] = moved;
        QVERIFY(instance == SdkInstanceId{2} && request == RequestId{3});
        QVERIFY(version.major == 1 && version.minor == 10);
        const auto* selection = std::get_if<SelectNode>(&payload);
        QVERIFY(selection && selection->nodeId == NodeId{9});
        QVERIFY(selection->catalogRevision == CatalogRevision{1});
        QVERIFY(selection->runtimeRevision == RuntimeRevision{5});

        const CommandReceipt receipt{instance, request};
        const auto& [sdkId, requestId, error, protocol] = receipt;
        QVERIFY(sdkId == instance && requestId == request && protocol.supported());
        QVERIFY(receipt.accepted() && !error);
        const CommandReceipt refused{
            instance, request,
            PublicError{"INPUT.INVALID", "validate", false, "reload", OperationId{7}, request}};
        QVERIFY(refused.validEnvelope() && !refused.accepted() && refused.error);
        QVERIFY(refused.error->requestId == request);
        auto mismatched = refused;
        mismatched.error->requestId = RequestId{42};
        QVERIFY(!mismatched.validEnvelope());
        auto invalid = receipt;
        invalid.protocolVersion = {2, 0};
        QVERIFY(!invalid.validEnvelope() && !invalid.accepted());
        invalid.protocolVersion = {1, 42};
        QVERIFY(invalid.accepted());
        invalid.requestId = {};
        QVERIFY(!invalid.accepted());
    }

    // U13-2 · 载荷本身就是命令标记。未知操作及 URL 在构造时即不可表达。
    void selectionRejectsUnknownActionsIncompleteIdentityAndUnsupportedMajor() {
        static_assert(
            std::is_same_v<
                CommandPayload,
                std::variant<SetConnectionEnabled, SelectNode, CancelRequest, CommitImport,
                             ReleaseImportPreview, SetNodeFavorite, ClearAllNodes, TestNodeLatency,
                             RefreshNodeSubscription, RefreshAllNodeSubscriptions,
                             RenameNodeSubscription, DeleteNodeSubscription,
                             ReplaceNodeSubscriptionSource, SetSceneRouteMode, SetFallbackPolicy,
                             ClearActivityLogs, ExportNodeList, UpdateDesktopPreferences,
                             RetryProxyRelease, ActivateRoutingProfile, SetDefaultRoutingProfile,
                             SetRouteMode, PauseConnection, ResumeConnection>>);
        static_assert(std::is_empty_v<RetryProxyRelease>);
        const DesktopCommand retry{SdkInstanceId{1}, RequestId{2}, RetryProxyRelease{}};
        QVERIFY(retry.isStop() && retry.validPayload() && retry.validEnvelope());
        QVERIFY(retry.payload != CommandPayload{SetConnectionEnabled{false}});
        static_assert(!std::is_constructible_v<CommandPayload, std::string>);
        static_assert(!std::is_constructible_v<CommandPayload, OperationKind>);
        static_assert(!std::is_constructible_v<CommandPayload, const char*>);
        const SelectNode select{NodeId{3}, CatalogRevision{4}, RuntimeRevision{5}};
        DesktopCommand command{SdkInstanceId{1}, RequestId{2}, select};
        QVERIFY(command.validEnvelope() && command.validPayload());
        command.sdkInstanceId = {};
        QVERIFY(!command.validEnvelope());
        command.sdkInstanceId = SdkInstanceId{1};
        command.requestId = {};
        QVERIFY(!command.validEnvelope());
        command.requestId = RequestId{2};
        command.protocolVersion = {2, 0};
        QVERIFY(!command.validEnvelope());
        command.protocolVersion = {1, 10};
        QVERIFY(command.validEnvelope());
        command.payload = SelectNode{{}, select.catalogRevision, select.runtimeRevision};
        QVERIFY(!command.validPayload());
        command.payload = SelectNode{select.nodeId, {}, select.runtimeRevision};
        QVERIFY(!command.validPayload());
        command.payload = SelectNode{select.nodeId, select.catalogRevision, {}};
        QVERIFY(!command.validPayload());
    }

    // U13-3 · 丢弃回执接收方与显式提交取消是两个独立动作。
    void droppingReceiverDoesNotCancelAndExplicitCancelKeepsBothIds() {
        static_assert(!std::is_constructible_v<CancelRequest, QueryId>);
        struct Recorder final : DesktopCommands {
            std::vector<DesktopCommand> submitted;
            std::function<void(CommandReceipt)> receiver;
            void submitCommand(DesktopCommand command,
                               std::function<void(CommandReceipt)> receive) override {
                submitted.push_back(std::move(command));
                receiver = std::move(receive);
            }
        } port;
        const auto instance = SdkInstanceId{1};
        port.submitCommand(
            {instance, RequestId{8},
             RefreshAllNodeSubscriptions{BatchId{3}, CatalogRevision{4}, RuntimeRevision{5}}},
            [](CommandReceipt) {});
        port.receiver = {};
        QCOMPARE(port.submitted.size(), 1u);
        DesktopCommand command{SdkInstanceId{1}, RequestId{3}, CancelRequest{RequestId{3}}};
        QVERIFY(!command.validPayload());
        command.payload = CancelRequest{};
        QVERIFY(!command.validPayload());
        command.payload = CancelRequest{RequestId{8}};
        port.submitCommand(std::move(command), [](CommandReceipt) {});
        QCOMPARE(port.submitted.size(), 2u);
        const auto& cancel = port.submitted.back();
        QVERIFY(cancel.validEnvelope() && cancel.validPayload() && !cancel.isStop());
        QVERIFY(cancel.sdkInstanceId == instance && cancel.requestId == RequestId{3});
        const auto* target = std::get_if<CancelRequest>(&cancel.payload);
        QVERIFY(target && target->targetRequestId == port.submitted.front().requestId);
    }

    void stopNeedsNoTargetButStartRequiresBothVersions() {
        QVERIFY(!validPayload(SetConnectionEnabled{true}));
        QVERIFY(validPayload(
            SetConnectionEnabled{true, NodeId{2}, CatalogRevision{4}, RuntimeRevision{5}}));
        const DesktopCommand stop{SdkInstanceId{1}, RequestId{3}, SetConnectionEnabled{false}};
        QVERIFY(stop.validPayload() && stop.isStop());
    }

    void latencyAndSubscriptionBatchesRequireTheirOwnTargets() {
        static_assert(!std::is_constructible_v<RefreshNodeSubscription, GroupId>);
        static_assert(!std::is_constructible_v<RefreshAllNodeSubscriptions, SubscriptionId>);
        const CatalogRevision catalog{3};
        const RuntimeRevision runtime{4};
        const BatchId batch{5};
        QVERIFY(validPayload(TestNodeLatency{{NodeId{1}, NodeId{2}}, batch, catalog}));
        QVERIFY(!validPayload(TestNodeLatency{{}, batch, catalog}));
        QVERIFY(!validPayload(TestNodeLatency{{NodeId{1}, {}}, batch, catalog}));
        QVERIFY(!validPayload(TestNodeLatency{{NodeId{1}}, {}, catalog}));
        QVERIFY(!validPayload(TestNodeLatency{{NodeId{1}}, batch, {}}));
        QVERIFY(validPayload(RefreshNodeSubscription{SubscriptionId{7}, catalog, runtime}));
        QVERIFY(!validPayload(RefreshNodeSubscription{{}, catalog, runtime}));
        QVERIFY(validPayload(RefreshAllNodeSubscriptions{batch, catalog, runtime}));
        QVERIFY(!validPayload(RefreshAllNodeSubscriptions{{}, catalog, runtime}));
        QVERIFY(!validPayload(RefreshAllNodeSubscriptions{batch, {}, runtime}));
        QVERIFY(!validPayload(RefreshAllNodeSubscriptions{batch, catalog, {}}));
    }

    void activationRequiresBothVersionsAndAProfile() {
        ActivateRoutingProfile command{2, CatalogRevision{3}, RuntimeRevision{4}};
        QVERIFY(validPayload(command));
        QVERIFY(validPayload(
            SetDefaultRoutingProfile{2, command.catalogRevision, command.runtimeRevision}));
        QVERIFY(!validPayload(
            SetDefaultRoutingProfile{0, command.catalogRevision, command.runtimeRevision}));
        QVERIFY(!validPayload(
            ActivateRoutingProfile{0, command.catalogRevision, command.runtimeRevision}));
        QVERIFY(!validPayload(ActivateRoutingProfile{2, {}, command.runtimeRevision}));
        QVERIFY(!validPayload(ActivateRoutingProfile{2, command.catalogRevision, {}}));
    }
    void subscriptionWritesBindSourceAndReplacementPreview() {
        static_assert(!std::is_constructible_v<DeleteNodeSubscription, ClearAllNodes>);
        static_assert(!std::is_constructible_v<ClearAllNodes, DeleteNodeSubscription>);
        static_assert(
            !std::is_constructible_v<ReplaceNodeSubscriptionSource, SubscriptionId, FileToken>);
        const SubscriptionId source{6};
        const PreviewToken token{(7ull << 61) | 9};
        const CatalogRevision catalog{3};
        const RuntimeRevision runtime{4};
        QVERIFY(validPayload(RenameNodeSubscription{source, "办公", catalog, runtime}));
        QVERIFY(!validPayload(RenameNodeSubscription{SubscriptionId{1}, "办公", catalog, runtime}));
        QVERIFY(
            !validPayload(RenameNodeSubscription{source, std::string(129, 'x'), catalog, runtime}));
        QVERIFY(!validPayload(
            RenameNodeSubscription{source, "https://test.invalid", catalog, runtime}));
        QVERIFY(!validPayload(RenameNodeSubscription{{}, "办公", catalog, runtime}));
        QVERIFY(!validPayload(RenameNodeSubscription{source, "", catalog, runtime}));
        QVERIFY(!validPayload(RenameNodeSubscription{source, "  ", catalog, runtime}));
        QVERIFY(!validPayload(RenameNodeSubscription{source, "A\nB", catalog, runtime}));
        NodeRemovalConfirmation group{source,    catalog,  runtime, RuntimeGeneration{7},
                                      NodeId{3}, NodeId{4}};
        QVERIFY(!validPayload(DeleteNodeSubscription{source, catalog, runtime}));
        QVERIFY(validPayload(DeleteNodeSubscription{source, catalog, runtime, group}));
        QVERIFY(!validPayload(DeleteNodeSubscription{SubscriptionId{9}, catalog, runtime, group}));
        QVERIFY(!validPayload(ClearAllNodes{catalog, runtime, group}));
        group.subscriptionId.reset();
        QVERIFY(!validPayload(DeleteNodeSubscription{source, catalog, runtime, group}));
        QVERIFY(validPayload(ClearAllNodes{catalog, runtime, group}));
        group.generation.reset();
        QVERIFY(!validPayload(ClearAllNodes{catalog, runtime, group}));
        group.activeNodeId.reset();
        group.catalogRevision = CatalogRevision{7};
        QVERIFY(!validPayload(ClearAllNodes{catalog, runtime, group}));
        QVERIFY(!validPayload(DeleteNodeSubscription{{}, catalog, runtime}));
        QVERIFY(!validPayload(DeleteNodeSubscription{source, catalog, {}}));
        QVERIFY(validPayload(ReplaceNodeSubscriptionSource{source, token, catalog, runtime}));
        QVERIFY(!validPayload(CommitImport{token, catalog, runtime, false, false, true}));
        QVERIFY(!validPayload(
            ReplaceNodeSubscriptionSource{SubscriptionId{1}, token, catalog, runtime}));
        QVERIFY(!validPayload(
            ReplaceNodeSubscriptionSource{source, PreviewToken{3ull << 62}, catalog, runtime}));
        QVERIFY(!validPayload(ReplaceNodeSubscriptionSource{{}, token, catalog, runtime}));
        QVERIFY(!validPayload(ReplaceNodeSubscriptionSource{source, {}, catalog, runtime}));
    }

    void sceneCannotNestAndFallbackCannotExpandScope() {
        const CatalogRevision catalog{3};
        const RuntimeRevision runtime{4};
        for (auto scene : {SceneId::home, SceneId::office, SceneId::publicNetwork}) {
            for (auto mode : {RouteMode::profile, RouteMode::proxy, RouteMode::direct}) {
                QVERIFY(validPayload(SetSceneRouteMode{scene, mode, catalog, runtime}));
            }
            QVERIFY(!validPayload(SetSceneRouteMode{scene, RouteMode::scene, catalog, runtime}));
        }
        QVERIFY(!validPayload(
            SetSceneRouteMode{static_cast<SceneId>(99), RouteMode::direct, catalog, runtime}));
        QVERIFY(!validPayload(
            SetSceneRouteMode{SceneId::home, static_cast<RouteMode>(99), catalog, runtime}));
        QVERIFY(validPayload(SetFallbackPolicy{false, std::nullopt, catalog, runtime}));
        QVERIFY(validPayload(SetFallbackPolicy{true, std::nullopt, catalog, runtime}));
        QVERIFY(validPayload(SetFallbackPolicy{true, GroupId{7}, catalog, runtime}));
        QVERIFY(!validPayload(SetFallbackPolicy{true, GroupId{}, catalog, runtime}));
        QVERIFY(!validPayload(SetFallbackPolicy{false, GroupId{7}, catalog, runtime}));
    }

    void logsAndExportRequireDedicatedTokens() {
        static_assert(!std::is_constructible_v<CommitImport, FileToken>);
        static_assert(!std::is_constructible_v<ReleaseImportPreview, WriteToken>);
        static_assert(!std::is_constructible_v<ExportNodeList, FileToken>);
        static_assert(!std::is_constructible_v<ExportNodeList, PreviewToken>);
        static_assert(!std::is_constructible_v<ExportNodeList, ClearToken>);
        static_assert(!std::is_constructible_v<ExportNodeList, std::string>);
        static_assert(!std::is_constructible_v<ClearActivityLogs, LogCategory, WriteToken>);
        static_assert(!std::is_constructible_v<ClearActivityLogs, LogCategory, PreviewToken>);
        static_assert(!std::is_constructible_v<ClearActivityLogs, LogCategory, FileToken>);
        const ClearActivityLogs request{LogCategory::proxy, ClearToken{2}};
        const auto [category, grant] = request;
        QVERIFY(category == LogCategory::proxy && grant == ClearToken{2});
        QVERIFY((request != ClearActivityLogs{LogCategory::dns, grant}));
        QVERIFY((request != ClearActivityLogs{category, ClearToken{3}}));
        QVERIFY(validPayload(ClearActivityLogs{LogCategory::proxy, ClearToken{2}}));
        QVERIFY(validPayload(ClearActivityLogs{LogCategory::dns, ClearToken{3}}));
        QVERIFY(!validPayload(ClearActivityLogs{LogCategory::proxy, {}}));
        QVERIFY(!validPayload(ClearActivityLogs{static_cast<LogCategory>(99), ClearToken{2}}));
        QVERIFY(validPayload(ExportNodeList{WriteToken{6}, CatalogRevision{3}}));
        QVERIFY(!validPayload(ExportNodeList{{}, CatalogRevision{3}}));
        QVERIFY(!validPayload(ExportNodeList{WriteToken{6}, {}}));
    }
};

QTEST_APPLESS_MAIN(DesktopCommandsTest)
#include "desktop-commands.unit-tests.moc"
