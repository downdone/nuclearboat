// D12.4 · CONF-02。activateProfile 从临时文件导入，经配置行和只读详情启用。
// 对照真实 SQLite、SDK 投影和受控运行端。规则匹配只在内存进行，不发起系统或网络请求。
#include "../support/controlled-session-runtime.hpp"
#include "../support/desktop-node-editor.hpp"
#include "../support/desktop-screenshot.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "import-file-picker.hpp"
#include "sqlite-catalog-store.hpp"

#include <QApplication>
#include <QDialog>
#include <QFile>
#include <QLabel>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPointer>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <filesystem>
#include <memory>
#include <utility>
#include <vector>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using namespace nuclearboat::sdk::application;
using tests::nodeEditor::endpointPreferences;
namespace session = nuclearboat::tests::session;

namespace {
struct ObservedCommands final : contract::DesktopCommands {
    explicit ObservedCommands(DesktopRequests& sdk) : sdk(sdk) {}
    DesktopRequests& sdk;
    std::vector<contract::DesktopCommand> activations;
    void submitCommand(contract::DesktopCommand command,
                       std::function<void(contract::CommandReceipt)> receive) override {
        if (std::holds_alternative<contract::ActivateRoutingProfile>(command.payload))
            activations.push_back(command);
        sdk.submitCommand(std::move(command), std::move(receive));
    }
};

QAbstractButton* button(QWidget* root, const QString& id) {
    if (root)
        for (auto* item : root->findChildren<QAbstractButton*>())
            if (item->isVisible() && item->isEnabled() &&
                (item->objectName() == id || item->accessibleName() == id))
                return item;
    return nullptr;
}

QDialog* dialog(const QString& name) {
    auto* current = qobject_cast<QDialog*>(QApplication::activeModalWidget());
    return current && current->objectName() == name ? current : nullptr;
}

QTreeView* profiles(QWidget* window) {
    for (auto* tree : window->findChildren<QTreeView*>("profileList"))
        if (tree->isVisible())
            return tree;
    return nullptr;
}

QModelIndex profile(QWidget* window, const QString& name, int column = 0) {
    auto* tree = profiles(window);
    if (tree)
        for (int row = 0; row < tree->model()->rowCount(); ++row) {
            const auto index = tree->model()->index(row, 0);
            if (index.data().toString() == name)
                return index.siblingAtColumn(column);
        }
    return {};
}

bool markers(QWidget* window, bool english, bool custom) {
    const auto builtin = profile(window, "default.conf").data(Qt::AccessibleTextRole).toString();
    const auto added = profile(window, "Studio.conf").data(Qt::AccessibleTextRole).toString();
    const QString active = english ? "Active" : "已启用";
    const QString primary = english ? "Default" : "默认";
    return !QApplication::activeModalWidget() && builtin.contains(primary) &&
           !added.contains(primary) && added.contains(english ? "Updated" : "更新于") &&
           builtin.contains(active) == !custom && added.contains(active) == custom;
}

bool choose(QWidget* window, const QString& name, int column, bool keyboard = false) {
    auto* tree = profiles(window);
    const auto index = profile(window, name, column);
    if (!tree || !index.isValid() || !index.flags().testFlag(Qt::ItemIsEnabled))
        return false;
    if (keyboard) {
        tree->setCurrentIndex(index);
        tree->setFocus();
        QTest::keyClick(tree, Qt::Key_Return);
    } else {
        // 组标题与实际行共用首项的模型索引，点击行主体而非标题。
        const auto box = tree->visualRect(index);
        const QPoint position(box.center().x(), box.bottom() - 19);
        if (!box.contains(position) || tree->indexAt(position) != index)
            return false;
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, position);
    }
    return true;
}

QString feedback(QWidget* window) {
    for (auto* label : window->findChildren<QLabel*>("catalogFeedback"))
        if (label->isVisible())
            return label->text();
    return {};
}

bool capture(QWidget* widget, bool english, const QString& phase) {
    const QPointer<QWidget> target(widget);
    QCoreApplication::processEvents();
    if (!target || !target->isVisible())
        return false;
    const QString folder = QApplication::platformName() == "windows"
                               ? "native-activate-profile/"
                               : "offscreen-activate-profile/";
    return tests::recordScreenshot(folder + (english ? "en-" : "zh-") + phase + ".png",
                                   target->grab().toImage().convertToFormat(QImage::Format_ARGB32));
}
} // namespace

class DesktopActivateProfileTests final : public QObject {
    Q_OBJECT

    static void importFile(QWidget* window, bool english) {
        QTRY_VERIFY(button(window, "titleAdd"));
        QTest::mouseClick(button(window, "titleAdd"), Qt::LeftButton);
        QTRY_VERIFY(qobject_cast<QMenu*>(QApplication::activePopupWidget()));
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        QCOMPARE(menu->objectName(), "profileAddMenu");
        auto* item = menu->findChild<QAction*>("importProfileFile");
        QVERIFY(item && item->isEnabled());
        QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier,
                          menu->actionGeometry(item).center());
        QTRY_VERIFY(dialog("profilePreview"));
        auto* preview = dialog("profilePreview");
        auto* title = preview->findChild<QLabel*>("detailName");
        QVERIFY(title && title->text() == "Studio.conf");
        const auto values = preview->findChildren<QLabel*>("detailValue");
        QVERIFY(values.size() == 2 && values.front()->text() == "3");
        QVERIFY(capture(preview, english, "import"));
        QVERIFY(button(preview, "confirmAction"));
        QTest::mouseClick(button(preview, "confirmAction"), Qt::LeftButton);
        QTRY_VERIFY(markers(window, english, false));
    }

private slots:
    void activateProfile_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void activateProfile() {
        using namespace contract;
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path =
            std::filesystem::path(directory.filePath("profiles.sqlite").toStdWString());
        sdk::adapters::SqliteCatalogStore reader(path);
        QVERIFY(reader.readCatalog() == LocalCatalog{});
        LocalCatalog data{{2, 2}, {{2, "one.invalid", 8080, "Pacific"}}, 2};
        QCOMPARE(reader.saveCatalog({"seed", {1, 1}, data.versions}, data), CommitState::Committed);
        const QByteArray rules = "DOMAIN,profile-probe.invalid,DIRECT\nDOMAIN-SUFFIX,guard.invalid,"
                                 "REJECT\nMATCH,PROXY\n";
        const std::vector<std::string> ordered{"DOMAIN,profile-probe.invalid,DIRECT",
                                               "DOMAIN-SUFFIX,guard.invalid,REJECT", "MATCH,PROXY"};
        const QString fileName = directory.filePath("Studio.conf");
        QFile file(fileName);
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write(rules) == rules.size() &&
                file.flush());
        file.close();
        auto files = std::make_shared<sdk::adapters::SelectedImportFiles>();
        ImportFileGrants grants(files);
        unsigned picks{};
        auto selection = std::make_shared<ui::presentation::ImportFileSelection>(
            bindImportPicker(grants,
                             [&](ui::presentation::ImportFileKind kind) {
                                 if (++picks != 1 ||
                                     kind != ui::presentation::ImportFileKind::RoutingProfile)
                                     return std::filesystem::path{};
                                 return std::filesystem::path(fileName.toStdWString());
                             }),
            [grants](nuclearboat::contract::FileToken token) { grants.revoke(token); });
        const QString config = english ? "Profiles" : "配置";
        const QString home = english ? "Home" : "首页";
        const QString connectName = english ? "Connect" : "连接";
        const QString activate = english ? "Activate" : "启用";
        const QString failed =
            english ? "Could not activate profile. Try again." : "无法启用配置，请重试";
        const QString pending = english ? "Activating profile" : "正在启用配置";
        SdkInstanceId previous;
        for (bool restart : {false, true}) {
            foundation::DiagnosticBuffer diagnostics(8);
            tests::ControlledSessionRuntime runtime;
            VerifiedSession verified{runtime};
            DesktopRequests sdk(
                [&] { return verified.stop(); },
                std::make_unique<OfflineCatalog>(
                    std::make_unique<sdk::adapters::SqliteCatalogStore>(path), files, nullptr,
                    nullptr, &runtime, &runtime),
                [&](const SessionStartRequest& request) { return verified.start(request); }, {}, {},
                endpointPreferences(english, ProbeMethod::Tcp), SessionExecution::worker);
            ObservedCommands commands(sdk);
            bool released{};
            DesktopBinding binding(
                {commands, sdk, sdk}, diagnostics,
                [&](DesktopLifecycle::Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
                [&] { released = true; }, selection);
            const auto unblock = qScopeGuard([&] { runtime.resumeReload(); });
            binding.show();
            auto* window = binding.window();
            window->resize(996, 662);
            const auto navigate = [&](const QString& page) {
                auto* tab = button(window, page);
                if (tab)
                    QTest::mouseClick(tab, Qt::LeftButton);
                return tab != nullptr;
            };
            QTRY_VERIFY(binding.synchronized() && button(window, config));
            QVERIFY(navigate(config));
            QTRY_VERIFY(profile(window, "default.conf").isValid());
            const auto initial = session::snapshot(sdk);
            const auto instance = initial.sdkInstanceId;
            QVERIFY(initial.defaultRoutingProfileId == 1 &&
                    initial.activeRoutingProfileId == data.activeProfileId &&
                    initial.selectedNodeId == NodeId{2} && !initial.connectionEnabled &&
                    runtime.idle());
            if (!restart) {
                QVERIFY(!profile(window, "Studio.conf").isValid());
                importFile(window, english);
                if (QTest::currentTestFailed())
                    return;
                const auto saved = reader.readCatalog();
                QVERIFY(saved && saved->profiles.size() == 1);
                const auto& added = saved->profiles.front();
                QVERIFY(added.id > 1 && added.name == "Studio.conf" && added.updatedAtUtc &&
                        added.rules == rules.toStdString());
                data.profiles.push_back(added);
                ++data.versions.catalogRevision;
                QVERIFY(reader.readCatalog() == data && runtime.idle());
                QVERIFY(capture(window, english, "imported"));
            }
            QCOMPARE(picks, 1u);
            const auto custom = data.profiles.front().id;
            const CatalogRevision revision{data.versions.catalogRevision};
            const auto matches = [&](bool online) {
                const auto state = session::snapshot(sdk);
                return state.sdkInstanceId == instance && state.catalogAvailable &&
                       state.pendingRequestIds.empty() && state.catalogRevision == revision &&
                       state.runtimeRevision.value == data.versions.runtimeRevision &&
                       state.routingProfiles.size() == 2 && state.routingProfiles.front().id == 1 &&
                       state.routingProfiles.back().id == custom &&
                       state.defaultRoutingProfileId == 1 &&
                       state.activeRoutingProfileId == data.activeProfileId &&
                       state.selectedNodeId == NodeId{2} && state.connectionEnabled == online &&
                       state.runtimeGeneration.has_value() == online &&
                       (online ? state.activeNodeId == NodeId{2} : !state.activeNodeId) &&
                       reader.readCatalog() == data;
            };
            const auto details = session::read<RoutingProfileDetails>(
                sdk, GetRoutingProfile{QueryId{801}, instance, custom, revision});
            QVERIFY(details.profileId == custom && details.name == "Studio.conf" &&
                    details.catalogRevision == revision && details.rules == ordered);
            const auto builtin = session::read<RoutingProfileDetails>(
                sdk, GetRoutingProfile{QueryId{802}, instance, 1, revision});
            QVERIFY(builtin.name == "default.conf" && builtin.profileId == 1 &&
                    builtin.rules.size() == 1 && builtin.rules.front() == "MATCH,PROXY");
            if (restart) {
                QTRY_VERIFY(markers(window, english, true));
                QVERIFY(instance != previous && matches(false) && runtime.idle() &&
                        commands.activations.empty());
                QVERIFY(capture(window, english, "reopened"));
                QVERIFY(!window->close());
                QTRY_VERIFY(released && runtime.idle());
                continue;
            }
            previous = instance;
            const auto open = [&](bool customRow, bool screenshot) {
                QVERIFY(choose(window, customRow ? "Studio.conf" : "default.conf", 1, customRow));
                QTRY_VERIFY(dialog("profileDetails"));
                auto* sheet = dialog("profileDetails");
                auto* text = sheet->findChild<QPlainTextEdit*>("profileRules");
                QVERIFY(text && text->isVisible() && text->isReadOnly());
                QCOMPARE(text->toPlainText().trimmed(), customRow
                                                            ? QString::fromUtf8(rules).trimmed()
                                                            : QStringLiteral("MATCH,PROXY"));
                if (screenshot)
                    QVERIFY(capture(sheet, english, customRow ? "details" : "builtin"));
                if (customRow) {
                    auto* confirm = button(sheet, "confirmAction");
                    QVERIFY(confirm && confirm->accessibleName() == activate);
                    QTest::mouseClick(confirm, Qt::LeftButton);
                } else {
                    QVERIFY(!button(sheet, activate));
                    QTest::keyClick(sheet, Qt::Key_Escape);
                }
                QTRY_VERIFY(!QApplication::activeModalWidget());
            };
            const auto check = [&](unsigned sequence, std::uint64_t target, bool online,
                                   bool success) {
                QTRY_COMPARE(commands.activations.size(), sequence);
                const auto& command = commands.activations.back();
                const auto& requested = std::get<ActivateRoutingProfile>(command.payload);
                QVERIFY(command.sdkInstanceId == instance && requested.profileId == target &&
                        requested.catalogRevision == revision &&
                        requested.runtimeRevision.value == data.versions.runtimeRevision);
                const auto id = command.requestId.value;
                QTRY_VERIFY(session::result(sdk, instance, id).validTerminal());
                const auto result = session::result(sdk, instance, id);
                QVERIFY(result.operationKind == OperationKind::activateRoutingProfile &&
                        result.targetProfileId == target && !result.targetNodeId);
                if (success) {
                    QCOMPARE(result.status, RequestStatus::succeeded);
                    ++data.versions.runtimeRevision;
                    data.activeProfileId = target;
                } else {
                    QVERIFY(result.status == RequestStatus::failed && result.error);
                }
                QTRY_VERIFY(markers(window, english, data.activeProfileId == custom) &&
                            feedback(window) == (success ? QString{} : failed));
                QVERIFY(matches(online));
                if (!online)
                    QVERIFY(runtime.idle() && !runtime.acquisitions.load() &&
                            !runtime.reloadWrites.load());
            };

            open(false, true);
            if (QTest::currentTestFailed())
                return;
            QVERIFY(commands.activations.empty() && matches(false));
            open(true, true);
            if (QTest::currentTestFailed())
                return;
            check(1, custom, false, true);
            if (QTest::currentTestFailed())
                return;
            QVERIFY(capture(window, english, "offline"));
            QVERIFY(choose(window, "default.conf", 0));
            check(2, 1, false, true);
            if (QTest::currentTestFailed())
                return;
            QVERIFY(navigate(home));
            QTRY_VERIFY(button(window, connectName));
            QTest::mouseClick(button(window, connectName), Qt::LeftButton);
            QTRY_VERIFY(button(window, connectName) && button(window, connectName)->isChecked());
            const auto live = session::snapshot(sdk);
            QVERIFY(matches(true) && live.runtimeGeneration && runtime.activeProfileId.load() == 1);
            const auto old = runtime.openRequest();
            const auto bindingBefore = runtime.inspectReload({}).binding;
            const auto stillOnline = [&] {
                return runtime.controlPort.load() == bindingBefore.controlPort &&
                       runtime.httpPort.load() == bindingBefore.httpPort && runtime.held.load() &&
                       runtime.generation.load() == live.runtimeGeneration->value &&
                       old.request() == 2 && runtime.request() == 2 &&
                       runtime.acquisitions.load() == 1 && !runtime.restores.load();
            };
            QVERIFY(stillOnline() && runtime.routeFor(routingProbeDomain) == "PROXY");
            QVERIFY(navigate(config));
            QTRY_VERIFY(markers(window, english, false));
            runtime.failRoutingReadback = true;
            QVERIFY(choose(window, "Studio.conf", 0));
            check(3, custom, true, false);
            if (QTest::currentTestFailed())
                return;
            QVERIFY(stillOnline() && runtime.activeProfileId.load() == 1 &&
                    runtime.routeFor(routingProbeDomain) == "PROXY");
            QCOMPARE(runtime.reloadWrites.load(), 2u);
            QVERIFY(capture(window, english, "failed"));
            runtime.pauseReloadReadback = true;
            open(true, false);
            if (QTest::currentTestFailed())
                return;
            QTRY_VERIFY(runtime.reloadWaiting.load() && feedback(window) == pending &&
                        markers(window, english, false));
            QCOMPARE(commands.activations.size(), 4u);
            const auto waiting = session::snapshot(sdk);
            const auto switching =
                session::result(sdk, instance, commands.activations.back().requestId.value);
            QVERIFY(switching.validPending() && switching.targetProfileId == custom &&
                    waiting.activeRoutingProfileId == 1 &&
                    waiting.runtimeRevision == live.runtimeRevision &&
                    waiting.catalogRevision == revision && reader.readCatalog() == data &&
                    stillOnline());
            // 服务已应用新规则，尚未核实的读回不得移动界面勾选或提前写库。
            QVERIFY(runtime.activeProfileId.load() == custom &&
                    runtime.routeFor(routingProbeDomain) == "DIRECT");
            QVERIFY(capture(window, english, "waiting"));
            runtime.resumeReload();
            check(4, custom, true, true);
            if (QTest::currentTestFailed())
                return;
            QVERIFY(stillOnline() && runtime.activeProfileId.load() == custom &&
                    runtime.routeFor(routingProbeDomain) == "DIRECT" &&
                    runtime.routeFor("sub.guard.invalid") == "REJECT" &&
                    runtime.routeFor("other.invalid") == "PROXY");
            QCOMPARE(runtime.reloadPreflights.load(), 2u);
            QCOMPARE(runtime.reloadWrites.load(), 3u);
            QCOMPARE(runtime.selectionWrites.load(), 0u);
            QVERIFY(capture(window, english, "online"));
            QVERIFY(navigate(home));
            QTRY_VERIFY(button(window, connectName) && button(window, connectName)->isChecked());
            QTest::mouseClick(button(window, connectName), Qt::LeftButton);
            QTRY_VERIFY(runtime.idle() && !old.request() && matches(false));
            QVERIFY(runtime.routeFor(routingProbeDomain).empty());
            QCOMPARE(runtime.stops.load(), 1u);
            QCOMPARE(runtime.restores.load(), 1u);
            qInfo() << "D12.4" << "activations" << commands.activations.size() << "reloads"
                    << runtime.reloadWrites.load() << "catalog_revision"
                    << data.versions.catalogRevision << "runtime_revision"
                    << data.versions.runtimeRevision << "route_before" << "PROXY"
                    << "route_after" << "DIRECT" << "stops" << runtime.stops.load();
            QVERIFY(!window->close());
            QTRY_VERIFY(released && runtime.idle());
        }
    }
};

QTEST_MAIN(DesktopActivateProfileTests)
#include "desktop-activate-profile.e2e-tests.moc"
