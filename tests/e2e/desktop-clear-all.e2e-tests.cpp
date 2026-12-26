// D25.2 · DATA-03、E2E-17。clearAll 从数据页确认清空，重开临时 SQLite 核对保留项。
// 使用受控会话和本地虚构节点，无外网、系统代理或真实守护进程。
#include "../support/controlled-session-runtime.hpp"
#include "../support/desktop-node-editor.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "desktop-routing-actions.hpp"
#include "sqlite-catalog-store.hpp"
#include "sqlite-preference-store.hpp"

#include <QDialog>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <memory>
#include <vector>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using namespace nuclearboat::contract;
using namespace nuclearboat::sdk::application;
using tests::nodeEditor::action;
using tests::nodeEditor::node;
using tests::routingActions::capture;
using tests::routingActions::control;
using tests::routingActions::feedback;
using tests::routingActions::routing;
namespace session = nuclearboat::tests::session;

namespace {
struct Commands final : DesktopCommands {
    explicit Commands(DesktopCommands& sink) : sink(sink) {}
    DesktopCommands& sink;
    std::vector<DesktopCommand> sent;
    void submitCommand(DesktopCommand command,
                       std::function<void(CommandReceipt)> receive) override {
        sent.push_back(command);
        sink.submitCommand(std::move(command), std::move(receive));
    }
};

struct Platform final : NetworkStatusMonitor {
    std::optional<NetworkSample> latest() const noexcept override {
        return NetworkSample{NetworkState::Online, 1};
    }
};

QDialog* confirmation() {
    auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
    return dialog && dialog->objectName() == "clearNodes" ? dialog : nullptr;
}
} // namespace

class DesktopClearAllTests final : public QObject {
    Q_OBJECT

private slots:
    void clearAll_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void clearAll() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = std::filesystem::path(directory.filePath("clear.sqlite").toStdWString());
        sdk::adapters::SqliteCatalogStore reader(path);
        QVERIFY(reader.readCatalog() == LocalCatalog{});
        sdk::adapters::SqlitePreferenceStore settings(path);
        auto preferences = settings.readPreferences();
        QVERIFY(preferences);
        preferences->values.language = english ? Language::English : Language::SimplifiedChinese;
        preferences->values.subscriptionUpdate = sdk::application::UpdateFrequency::Weekly;
        ++preferences->preferenceRevision;
        QVERIFY(settings.savePreferences(preferences->preferenceRevision - 1, *preferences) ==
                preferences);
        const auto river =
            reader.protectSubscriptionSource(3, "https://river.invalid/list", "", "", 500);
        const auto studio =
            reader.protectSubscriptionSource(4, "https://studio.invalid/list", "", "", 500);
        QVERIFY(river && studio);
        LocalCatalog data{{2, 2}, {{2, "edge.invalid", 8080, "Edge 01", true}}, 2};
        QCOMPARE(reader.saveCatalog({"seed", {1, 1}, data.versions}, data), CommitState::Committed);
        data.nodes.push_back({3, "river.invalid", 8081, "River 01"});
        data.nodes.back().subscriptionId = 3;
        data.subscriptions.push_back({3, "River", 1700000000, *river});
        ++data.versions.catalogRevision;
        QCOMPARE(reader.saveCatalog({"river", {2, 2}, data.versions}, data),
                 CommitState::Committed);
        // 批量新增使最高节点 ID 大于清空后的目录版本，重开时仍须保留这条水位。
        for (int i = 0; i < 5; ++i) {
            data.nodes.push_back({std::uint64_t(4 + i), "studio.invalid", 8082 + i,
                                  "Studio 0" + std::to_string(i + 1)});
            data.nodes.back().subscriptionId = 4;
        }
        data.subscriptions.push_back({4, "Studio", 1700100000, *studio});
        ++data.versions.catalogRevision;
        QCOMPARE(reader.saveCatalog({"studio", {3, 2}, data.versions}, data),
                 CommitState::Committed);
        data.profiles.push_back({5, "Work.conf", "MATCH,PROXY", 1700200000});
        ++data.versions.catalogRevision;
        QCOMPARE(reader.saveCatalog({"profile", {4, 2}, data.versions}, data),
                 CommitState::Committed);
        data.defaultProfileId = 5;
        ++data.versions.catalogRevision;
        QCOMPARE(reader.saveCatalog({"default", {5, 2}, data.versions}, data),
                 CommitState::Committed);
        data.fallbackEnabled = true;
        data.fallbackGroupId = 3;
        ++data.versions.runtimeRevision;
        QCOMPARE(reader.saveCatalog({"policy", {6, 2}, data.versions}, data),
                 CommitState::Committed);
        QVERIFY(reader.readCatalog() == data);
        auto empty = data;
        empty.highestRemovedNodeId = clearedNodeWatermark(data);
        QCOMPARE(empty.highestRemovedNodeId, 8u);
        empty.nodes.clear();
        empty.subscriptions.clear();
        empty.selected.reset();
        empty.fallbackEnabled = false;
        empty.fallbackGroupId.reset();
        ++empty.versions.catalogRevision;
        ++empty.versions.runtimeRevision;

        const QString folder = QApplication::platformName() == "windows" ? "native-clear-all/"
                                                                         : "offscreen-clear-all/";
        const QString title = english ? "Delete all nodes" : "删除所有节点";
        const QString question = english
                                     ? "Disconnect first, then delete all 7 nodes and all groups?"
                                     : "先断开连接，再删除全部 7 个节点和所有分组？";
        const QString fallback = english ? "Fallback · River 01" : "回退 · River 01";
        const auto retained = [&](const DesktopSnapshot& state) {
            return state.catalogAvailable && state.preferences &&
                   state.preferences->preferenceRevision == preferences->preferenceRevision &&
                   state.routingProfiles.size() == 2 && state.routingProfiles.back().id == 5 &&
                   state.routingProfiles.back().displayName == "Work.conf" &&
                   state.defaultRoutingProfileId == 5 && state.activeRoutingProfileId == 1 &&
                   settings.readPreferences() == preferences;
        };
        const auto cleared = [&](const DesktopSnapshot& state) {
            return retained(state) && state.nodeGroups.empty() && !state.selectedNodeId &&
                   !state.activeNodeId && !state.interruptedNodeId && !state.fallbackEnabled &&
                   !state.fallbackGroupId && !state.runtimeGeneration && !state.connectionEnabled &&
                   state.connectionState == ConnectionState::off &&
                   state.proxyLeaseState == ProxyLeaseState::none &&
                   state.pendingRequestIds.empty() &&
                   state.catalogRevision.value == empty.versions.catalogRevision &&
                   state.runtimeRevision.value == empty.versions.runtimeRevision &&
                   reader.readCatalog() == empty;
        };
        SdkInstanceId original{};
        for (const bool reopened : {false, true}) {
            foundation::DiagnosticBuffer log(8);
            tests::ControlledSessionRuntime runtime;
            runtime.initialMembers = {2, 3, 4, 5, 6, 7, 8};
            VerifiedSession verified{runtime};
            std::atomic_uint checks{}, candidates{}, returns{}, publications{};
            std::atomic_bool invalid{};
            ActiveExitCheck exit;
            exit.monitor = std::make_shared<Platform>();
            exit.inspect = [&] {
                return ActiveExitFacts{runtime.generation.load(), runtime.activeNode.load(),
                                       runtime.liveServices.load() == 1, runtime.held.load()};
            };
            exit.probe.execute = [&](const ProbeTask& task, std::stop_token) {
                if (task.target.nodeId != 2 || task.identity.purpose != ProbePurpose::ActiveExit)
                    invalid = true;
                ++checks;
                return LatencyResult{task.identity, LatencyStatus::Failed, {}};
            };
            exit.fallbackTargetId = 61;
            exit.fallbackProbe.execute = [&](const ProbeTask& task, std::stop_token) {
                if (task.target.nodeId != 3 || task.identity.purpose != ProbePurpose::Fallback)
                    invalid = true;
                ++candidates;
                return LatencyResult{task.identity, LatencyStatus::Success, 21u};
            };
            DesktopRequests sdk(
                [&] {
                    if (runtime.held.load()) {
                        ++returns;
                        if (runtime.activeNode.load() != 3 || reader.readCatalog() != data)
                            invalid = true;
                    }
                    return verified.stop();
                },
                std::make_unique<OfflineCatalog>(
                    std::make_unique<sdk::adapters::SqliteCatalogStore>(path), nullptr, nullptr,
                    nullptr, &runtime, &runtime),
                [&](const SessionStartRequest& request) { return verified.start(request); },
                [&](CatalogPublicationStage stage) {
                    if (stage == CatalogPublicationStage::beforePublish) {
                        ++publications;
                        if (!runtime.idle() || returns.load() != 1 || reader.readCatalog() != empty)
                            invalid = true;
                    }
                },
                {}, std::make_unique<sdk::adapters::SqlitePreferenceStore>(path),
                SessionExecution::worker, {}, {}, std::move(exit));
            Commands commands(sdk);
            bool released{};
            DesktopBinding binding(
                {commands, sdk, sdk}, log,
                [&](DesktopLifecycle::Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
                [&] { released = true; });
            binding.show();
            auto* window = binding.window();
            window->resize(996, 662);
            window->activateWindow();
            const auto photo = [&](const QString& phase) {
                return capture(window, english, phase, folder);
            };
            const auto power = [&] { return control(window, english ? "Connect" : "连接"); };
            const auto emptyHome = [&] {
                for (auto* tree : window->findChildren<QTreeView*>()) {
                    if (tree->isVisible() &&
                        tree->accessibleName() == (english ? "Import nodes" : "节点导入")) {
                        return tree->model()->rowCount() == 4 &&
                               tree->model()->index(0, 0).data().toString() ==
                                   (english ? "Add subscription" : "添加订阅") &&
                               action(window, english ? "Add node" : "添加节点") &&
                               !node(window, 0).isValid() && !power() && feedback(window).isEmpty();
                    }
                }
                return false;
            };
            QTRY_VERIFY(binding.synchronized());
            const auto initial = session::snapshot(sdk);
            QVERIFY(retained(initial) && !initial.connectionEnabled && runtime.idle() &&
                    commands.sent.empty());
            if (reopened) {
                QVERIFY(initial.sdkInstanceId != original && cleared(initial));
                QTRY_VERIFY(emptyHome());
                QVERIFY(photo("reopened"));
                auto* profiles = action(window, english ? "Profiles" : "配置");
                QVERIFY(profiles);
                QTest::mouseClick(profiles, Qt::LeftButton);
                QTRY_VERIFY(routing(window, "profileList"));
                const auto profile = [&](const QString& name) {
                    auto* model = routing(window, "profileList")->model();
                    for (int i = 0; i < model->rowCount(); ++i) {
                        const auto item = model->index(i, 0);
                        if (item.data().toString() == name)
                            return item.data(Qt::AccessibleTextRole).toString();
                    }
                    return QString{};
                };
                QVERIFY(profile("Work.conf").contains(english ? "Default" : "默认"));
                QVERIFY(profile("default.conf").contains(english ? "Active" : "已启用"));
                QVERIFY(photo("profiles") && commands.sent.empty() && !runtime.plans.load());
            } else {
                original = initial.sdkInstanceId;
                QVERIFY(initial.nodeGroups.size() == 3 && initial.nodeGroups[0].nodes.size() == 1 &&
                        initial.nodeGroups[1].nodes.size() == 1 &&
                        initial.nodeGroups[2].nodes.size() == 5 &&
                        initial.selectedNodeId == NodeId{2} && initial.fallbackEnabled &&
                        initial.fallbackGroupId == GroupId{3});
                QTRY_VERIFY(power() && power()->isEnabled() && node(window, 0).isValid());
                QTest::mouseClick(power(), Qt::LeftButton);
                QTRY_VERIFY(power() && power()->isChecked() && power()->isEnabled());
                const auto live = session::snapshot(sdk);
                QVERIFY(live.runtimeGeneration && live.activeNodeId == NodeId{2});
                sdk.reportExitConcern(*live.runtimeGeneration, NodeId{2});
                QTRY_VERIFY(control(window, fallback) && control(window, fallback)->isEnabled());
                const auto before = session::snapshot(sdk);
                QVERIFY(before.runtimeGeneration == live.runtimeGeneration &&
                        before.selectedNodeId == NodeId{2} && before.activeNodeId == NodeId{3} &&
                        before.catalogRevision == initial.catalogRevision &&
                        before.runtimeRevision == initial.runtimeRevision && checks.load() == 2 &&
                        candidates.load() == 1 && runtime.request() == 3 &&
                        commands.sent.size() == 1 && !invalid.load());
                const auto old = runtime.openRequest();
                QVERIFY(photo("fallback"));
                auto* page = action(window, english ? "Data" : "数据");
                QVERIFY(page);
                QTest::mouseClick(page, Qt::LeftButton);
                const auto row = [&](int i) {
                    auto* tree = routing(window, "dataActions");
                    return tree ? tree->model()->index(i, 0) : QModelIndex{};
                };
                const auto open = [&](bool keyboard) {
                    QTRY_VERIFY(row(7).data().toString() == title &&
                                row(7).flags().testFlag(Qt::ItemIsEnabled));
                    auto* tree = routing(window, "dataActions");
                    if (keyboard) {
                        tree->setCurrentIndex(row(7));
                        tree->setFocus();
                        QTest::keyClick(tree, Qt::Key_Return);
                    } else {
                        const auto point = tree->visualRect(row(7)).center();
                        QVERIFY(tree->indexAt(point) == row(7));
                        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, point);
                    }
                    QTRY_VERIFY(confirmation());
                    auto* sheet = confirmation();
                    QCOMPARE(sheet->windowTitle(), title);
                    QVERIFY(std::ranges::any_of(sheet->findChildren<QLabel*>(), [&](auto* label) {
                        return label->isVisible() && label->text() == question;
                    }));
                    auto* cancel = sheet->findChild<QAbstractButton*>("cancelAction");
                    auto* confirm = sheet->findChild<QAbstractButton*>("confirmAction");
                    QVERIFY(cancel && cancel->isEnabled() && confirm && confirm->isEnabled());
                    QCOMPARE(confirm->accessibleName(),
                             english ? "Disconnect and delete" : "断开并删除");
                    QTRY_COMPARE(sheet->focusWidget(), cancel);
                };
                open(true);
                if (QTest::currentTestFailed())
                    return;
                QVERIFY(capture(confirmation(), english, "confirm", folder));
                QTest::keyClick(confirmation(), Qt::Key_Escape);
                QTRY_VERIFY(!QApplication::activeModalWidget() &&
                            row(7).flags().testFlag(Qt::ItemIsEnabled));
                const auto cancelled = session::snapshot(sdk);
                QVERIFY(cancelled.eventSequence == before.eventSequence &&
                        commands.sent.size() == 1 && !returns.load() && !publications.load() &&
                        runtime.held.load() && old.request() == 3 && runtime.request() == 3 &&
                        reader.readCatalog() == data && retained(cancelled));
                QVERIFY(photo("cancelled"));
                open(false);
                if (QTest::currentTestFailed())
                    return;
                QTest::mouseClick(confirmation()->findChild<QAbstractButton*>("confirmAction"),
                                  Qt::LeftButton);
                QTRY_VERIFY(!QApplication::activeModalWidget() && commands.sent.size() == 2);
                const auto& command = commands.sent.back();
                const auto* clear = std::get_if<ClearAllNodes>(&command.payload);
                const NodeRemovalConfirmation scope{{},
                                                    before.catalogRevision,
                                                    before.runtimeRevision,
                                                    before.runtimeGeneration,
                                                    before.selectedNodeId,
                                                    before.activeNodeId};
                QVERIFY(command.validPayload() && command.sdkInstanceId == original && clear &&
                        clear->confirmation == scope &&
                        clear->catalogRevision == before.catalogRevision &&
                        clear->runtimeRevision == before.runtimeRevision);
                const auto result = [&] {
                    return session::result(sdk, original, command.requestId.value);
                };
                QTRY_VERIFY(result().validTerminal());
                const auto done = result();
                QVERIFY(done.operationKind == OperationKind::clearAllNodes &&
                        done.status == RequestStatus::succeeded && !done.error);
                const auto after = session::snapshot(sdk);
                QVERIFY(cleared(after) && after.preferences == initial.preferences &&
                        after.routingProfiles == initial.routingProfiles && !invalid.load() &&
                        returns.load() == 1 && publications.load() == 1 && runtime.idle() &&
                        !old.request() && !runtime.request() && runtime.restores.load() == 1 &&
                        runtime.permitDeliveries.load() == 1 && runtime.stops.load() == 1 &&
                        runtime.guardChecks.load() == 1);
                QTRY_VERIFY(row(7).isValid() && !row(7).flags().testFlag(Qt::ItemIsEnabled) &&
                            row(6).isValid() && !row(6).flags().testFlag(Qt::ItemIsEnabled) &&
                            feedback(window).isEmpty());
                QVERIFY(photo("cleared"));
                auto* home = action(window, english ? "Home" : "首页");
                QVERIFY(home);
                QTest::mouseClick(home, Qt::LeftButton);
                QTRY_VERIFY(emptyHome());
                QVERIFY(photo("empty"));
            }
            QVERIFY(!window->close());
            QTRY_VERIFY(released && runtime.idle());
            QVERIFY(reader.readCatalog() == empty && settings.readPreferences() == preferences);
        }
    }
};

QTEST_MAIN(DesktopClearAllTests)
#include "desktop-clear-all.e2e-tests.moc"
