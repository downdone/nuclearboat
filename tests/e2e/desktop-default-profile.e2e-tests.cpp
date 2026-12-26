// D12.5 · CONF-03。defaultProfile 通过真实桌面设置默认和确认恢复，区分默认引用与运行引用。
// 临时 SQLite、本地文件授权和受控网址导入。运行、租约和域名匹配均在内存中验证。
#include "../support/controlled-session-runtime.hpp"
#include "../support/desktop-node-editor.hpp"
#include "../support/desktop-screenshot.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "selected-import-files.hpp"
#include "sqlite-catalog-store.hpp"

#include <QApplication>
#include <QDialog>
#include <QFile>
#include <QLabel>
#include <QPointer>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <atomic>
#include <chrono>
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
constexpr auto fileRules = "DOMAIN,profile-probe.invalid,REJECT\nMATCH,PROXY\n";
constexpr auto remoteRules = "DOMAIN,profile-probe.invalid,DIRECT\nMATCH,PROXY\n";
constexpr auto remoteAddress = "https://rules.invalid/profile?key=fixture-private";

struct Remote final : RemoteSourceReader {
    std::atomic_uint reads{};
    RemoteReadResult readRemote(const RemoteSource& source, std::stop_token stop) override {
        if (++reads != 1 || source.url != remoteAddress || !source.userAgent.empty() ||
            stop.stop_requested())
            return RemoteReadFailure::Unavailable;
        return std::string{remoteRules};
    }
};

struct ObservedCommands final : contract::DesktopCommands {
    explicit ObservedCommands(DesktopRequests& sdk) : sdk(sdk) {}
    DesktopRequests& sdk;
    std::vector<contract::DesktopCommand> defaults, restores;
    void submitCommand(contract::DesktopCommand command,
                       std::function<void(contract::CommandReceipt)> receive) override {
        if (std::holds_alternative<contract::SetDefaultRoutingProfile>(command.payload))
            defaults.push_back(command);
        if (std::holds_alternative<contract::ActivateRoutingProfile>(command.payload))
            restores.push_back(command);
        sdk.submitCommand(std::move(command), std::move(receive));
    }
};

QAbstractButton* button(QWidget* root, const QString& name) {
    if (root)
        for (auto* item : root->findChildren<QAbstractButton*>())
            if (item->isVisible() && item->isEnabled() &&
                (item->objectName() == name || item->accessibleName() == name))
                return item;
    return nullptr;
}

QDialog* dialog(const QString& name) {
    auto* active = qobject_cast<QDialog*>(QApplication::activeModalWidget());
    return active && active->objectName() == name ? active : nullptr;
}

QTreeView* list(QWidget* window) {
    for (auto* tree : window->findChildren<QTreeView*>("profileList"))
        if (tree->isVisible())
            return tree;
    return nullptr;
}

QModelIndex row(QWidget* window, const QString& name, int column = 0) {
    auto* tree = list(window);
    if (tree)
        for (int i = 0; i < tree->model()->rowCount(); ++i) {
            const auto item = tree->model()->index(i, 0);
            if (item.data().toString() == name)
                return item.siblingAtColumn(column);
        }
    return {};
}

bool choose(QWidget* window, const QString& name, int column, bool keyboard = false) {
    auto* tree = list(window);
    const auto item = row(window, name, column);
    if (!tree || !item.isValid() || !item.flags().testFlag(Qt::ItemIsEnabled))
        return false;
    if (keyboard) {
        tree->setCurrentIndex(item);
        tree->setFocus();
        QTest::keyClick(tree, Qt::Key_Return);
    } else {
        const auto box = tree->visualRect(item);
        const QPoint body{box.center().x(), box.bottom() - 19};
        if (!box.contains(body) || tree->indexAt(body) != item)
            return false;
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, body);
    }
    return true;
}

bool markers(QWidget* window, bool english, const LocalCatalog& data) {
    if (QApplication::activeModalWidget())
        return false;
    const auto correct = [&](const QString& name, std::uint64_t id) {
        const auto item = row(window, name);
        const auto text = item.data(Qt::AccessibleTextRole).toString();
        return item.isValid() &&
               text.contains(english ? "Default" : "默认") == (id == data.defaultProfileId) &&
               text.contains(english ? "Active" : "已启用") == (id == data.activeProfileId);
    };
    for (const auto& item : data.profiles)
        if (!correct(QString::fromStdString(item.name), item.id))
            return false;
    return correct("default.conf", 1);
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
    const QString folder = QApplication::platformName() == "windows" ? "native-default-profile/"
                                                                     : "offscreen-default-profile/";
    return tests::recordScreenshot(folder + (english ? "en-" : "zh-") + phase + ".png",
                                   target->grab().toImage().convertToFormat(QImage::Format_ARGB32));
}
} // namespace

class DesktopDefaultProfileTests final : public QObject {
    Q_OBJECT

    static void importProfiles(DesktopRequests& sdk, sdk::adapters::SelectedImportFiles& files,
                               const std::filesystem::path& path) {
        using namespace contract;
        QTRY_VERIFY(session::snapshot(sdk).catalogAvailable);
        for (bool remote : {false, true}) {
            const auto before = session::snapshot(sdk);
            const auto instance = before.sdkInstanceId;
            const std::uint64_t id = remote ? 802 : 801;
            PreviewImport preview{QueryId{id}, instance};
            if (remote) {
                preview.source = RemoteRoutingProfile{"Cloud", remoteAddress};
            } else {
                const auto token =
                    files.authorize(path, instance.value, ImportFilePurpose::RoutingProfile,
                                    std::chrono::steady_clock::now() + std::chrono::minutes(1));
                QVERIFY(token);
                preview.source = RoutingProfileFile{contract::FileToken{token->value}};
            }
            const auto result = session::read<ImportPreview>(sdk, preview);
            QVERIFY(result.validRoutingProfile() && result.routingProfile->ruleCount == 2);
            QVERIFY(session::submit(
                        sdk, {instance, RequestId{id},
                              CommitImport{result.routingProfile->token, before.catalogRevision,
                                           before.runtimeRevision, false, true}})
                        .accepted());
            QTRY_VERIFY(session::result(sdk, instance, id).status == RequestStatus::succeeded);
            const auto after = session::snapshot(sdk);
            QVERIFY(after.defaultRoutingProfileId == 1 && after.activeRoutingProfileId == 1 &&
                    after.runtimeRevision == before.runtimeRevision &&
                    after.catalogRevision.value == before.catalogRevision.value + 1);
        }
    }

private slots:
    void defaultProfile_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void defaultProfile() {
        using namespace contract;
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto db = std::filesystem::path(directory.filePath("default.sqlite").toStdWString());
        sdk::adapters::SqliteCatalogStore reader(db);
        QVERIFY(reader.readCatalog() == LocalCatalog{});
        LocalCatalog data{{2, 2}, {{2, "one.invalid", 8080, "Pacific"}}, 2};
        QCOMPARE(reader.saveCatalog({"seed", {1, 1}, data.versions}, data), CommitState::Committed);
        QFile file(directory.filePath("Work.conf"));
        const QByteArray bytes(fileRules);
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() &&
                file.flush());
        file.close();
        const auto remote = std::make_shared<Remote>();
        const auto files = std::make_shared<sdk::adapters::SelectedImportFiles>();
        const QString config = english ? "Profiles" : "配置";
        const QString home = english ? "Home" : "首页";
        const QString power = english ? "Connect" : "连接";
        const QString restore = english ? "Restore default profile" : "恢复默认配置";
        const QString failed =
            english ? "Could not activate profile. Try again." : "无法启用配置，请重试";
        SdkInstanceId previous;
        for (bool restart : {false, true}) {
            foundation::DiagnosticBuffer diagnostics(8);
            tests::ControlledSessionRuntime runtime;
            VerifiedSession verified{runtime};
            DesktopRequests sdk(
                [&] { return verified.stop(); },
                std::make_unique<OfflineCatalog>(
                    std::make_unique<sdk::adapters::SqliteCatalogStore>(db), files, nullptr, remote,
                    &runtime, &runtime),
                [&](const SessionStartRequest& request) { return verified.start(request); }, {}, {},
                endpointPreferences(english, ProbeMethod::Tcp), SessionExecution::worker);
            if (!restart) {
                importProfiles(sdk, *files, std::filesystem::path(file.fileName().toStdWString()));
                if (QTest::currentTestFailed())
                    return;
                const auto saved = reader.readCatalog();
                QVERIFY(saved && saved->profiles.size() == 2);
                data.profiles = saved->profiles;
                data.versions.catalogRevision = 4;
                QVERIFY(data == *saved && data.profiles[0].name == "Work.conf" &&
                        data.profiles[0].rules == fileRules &&
                        data.profiles[1].name == "Cloud.conf" &&
                        data.profiles[1].rules == remoteRules);
            }
            const auto work = data.profiles.at(0).id;
            const auto cloud = data.profiles.at(1).id;
            ObservedCommands commands(sdk);
            bool released{};
            DesktopBinding binding(
                {commands, sdk, sdk}, diagnostics,
                [&](DesktopLifecycle::Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
                [&] { released = true; });
            const auto unblock = qScopeGuard([&] { runtime.resumeReload(); });
            binding.show();
            auto* window = binding.window();
            window->resize(996, 662);
            const auto click = [&](const QString& name) {
                auto* item = button(window, name);
                if (item)
                    QTest::mouseClick(item, Qt::LeftButton);
                return item != nullptr;
            };
            QTRY_VERIFY(binding.synchronized() && button(window, config));
            const auto instance = session::snapshot(sdk).sdkInstanceId;
            const auto consistent = [&](bool online) {
                const auto state = session::snapshot(sdk);
                return state.sdkInstanceId == instance && state.catalogAvailable &&
                       state.pendingRequestIds.empty() &&
                       state.activeRoutingProfileId == data.activeProfileId &&
                       state.defaultRoutingProfileId == data.defaultProfileId &&
                       state.catalogRevision.value == data.versions.catalogRevision &&
                       state.runtimeRevision.value == data.versions.runtimeRevision &&
                       state.routingProfiles.size() == 3 && state.selectedNodeId == NodeId{2} &&
                       state.connectionEnabled == online &&
                       state.runtimeGeneration.has_value() == online &&
                       (online ? state.activeNodeId == NodeId{2} : !state.activeNodeId) &&
                       reader.readCatalog() == data && remote->reads.load() == 1;
            };
            const auto canRestore = [&] {
                return row(window, restore).flags().testFlag(Qt::ItemIsEnabled);
            };
            const auto openRestore = [&](bool keyboard) {
                QVERIFY(choose(window, restore, 0, keyboard));
                QTRY_VERIFY(dialog("restoreDefaultProfile"));
                auto* sheet = dialog("restoreDefaultProfile");
                auto* title = sheet->findChild<QLabel*>("detailName");
                QVERIFY(title && title->text() ==
                                     (data.defaultProfileId == work ? "Work.conf" : "Cloud.conf"));
                auto* confirm = button(sheet, "confirmAction");
                QVERIFY(confirm && confirm->accessibleName() == (english ? "Restore" : "恢复") &&
                        button(sheet, "cancelAction"));
            };
            const auto verifyRestore = [&](unsigned count, bool success, bool online) {
                QTRY_COMPARE(commands.restores.size(), count);
                const auto& command = commands.restores.back();
                const auto& request = std::get<ActivateRoutingProfile>(command.payload);
                QVERIFY(command.sdkInstanceId == instance &&
                        request.profileId == data.defaultProfileId && request.requireDefault &&
                        request.catalogRevision.value == data.versions.catalogRevision &&
                        request.runtimeRevision.value == data.versions.runtimeRevision);
                QTRY_VERIFY(
                    session::result(sdk, instance, command.requestId.value).validTerminal());
                const auto result = session::result(sdk, instance, command.requestId.value);
                QVERIFY(result.operationKind == OperationKind::activateRoutingProfile &&
                        result.targetProfileId == request.profileId &&
                        result.status ==
                            (success ? RequestStatus::succeeded : RequestStatus::failed));
                if (success) {
                    data.activeProfileId = data.defaultProfileId;
                    ++data.versions.runtimeRevision;
                }
                QTRY_VERIFY(markers(window, english, data) && canRestore() == !success &&
                            feedback(window) == (success ? QString{} : failed));
                QVERIFY(consistent(online));
            };
            QVERIFY(runtime.idle() && consistent(false));
            if (restart) {
                QVERIFY(instance != previous && click(config));
                QTRY_VERIFY(markers(window, english, data) && canRestore());
                QVERIFY(data.defaultProfileId == work && data.activeProfileId == cloud);
                QVERIFY(capture(window, english, "reopened"));
                openRestore(true);
                if (QTest::currentTestFailed())
                    return;
                QTest::mouseClick(button(dialog("restoreDefaultProfile"), "confirmAction"),
                                  Qt::LeftButton);
                verifyRestore(1, true, false);
                if (QTest::currentTestFailed())
                    return;
                QVERIFY(runtime.idle() && !runtime.acquisitions.load() &&
                        !runtime.reloadWrites.load());
                QVERIFY(capture(window, english, "offline"));
                QVERIFY(!window->close());
                QTRY_VERIFY(released && runtime.idle());
                continue;
            }
            previous = instance;
            QVERIFY(click(power));
            QTRY_VERIFY(button(window, power) && button(window, power)->isChecked() &&
                        consistent(true));
            const auto old = runtime.openRequest();
            const auto generation = runtime.generation.load();
            const auto loaded = runtime.loadedRevision.load();
            QCOMPARE(loaded, data.versions.catalogRevision);
            const auto bindingBefore = runtime.inspectReload({}).binding;
            const auto sameSession = [&] {
                return generation && runtime.generation.load() == generation &&
                       runtime.held.load() && runtime.httpPort.load() == bindingBefore.httpPort &&
                       runtime.controlPort.load() == bindingBefore.controlPort &&
                       !runtime.restores.load() && runtime.acquisitions.load() == 1 &&
                       old.request() == 2 && runtime.request() == 2;
            };
            QVERIFY(click(config));
            QTRY_VERIFY(markers(window, english, data) && !canRestore());
            QVERIFY(sameSession() && runtime.routeFor(routingProbeDomain) == "PROXY");
            const auto setWork = [&](bool online) {
                const auto changes = commands.defaults.size();
                const auto before = runtime.reloadWrites.load();
                QTRY_VERIFY(row(window, "Work.conf", 1).flags().testFlag(Qt::ItemIsEnabled));
                QVERIFY(choose(window, "Work.conf", 1));
                // 窗口创建后再安装次要动作，等待原生按钮可见且可用。
                QTRY_VERIFY(button(dialog("profileDetails"), "setDefaultProfile"));
                auto* sheet = dialog("profileDetails");
                auto* set = button(sheet, "setDefaultProfile");
                QVERIFY(set && set->accessibleName() == (english ? "Set as default" : "设为默认"));
                if (online)
                    QVERIFY(capture(sheet, english, "details"));
                QTest::mouseClick(set, Qt::LeftButton);
                QTRY_COMPARE(commands.defaults.size(), changes + 1);
                const auto& command = commands.defaults.back();
                const auto& request = std::get<SetDefaultRoutingProfile>(command.payload);
                QVERIFY(request.profileId == work &&
                        request.catalogRevision.value == data.versions.catalogRevision &&
                        request.runtimeRevision.value == data.versions.runtimeRevision);
                QTRY_VERIFY(
                    session::result(sdk, instance, command.requestId.value).validTerminal());
                const auto result = session::result(sdk, instance, command.requestId.value);
                QVERIFY(result.status == RequestStatus::succeeded &&
                        result.targetProfileId == work &&
                        result.operationKind == OperationKind::setDefaultRoutingProfile);
                data.defaultProfileId = work;
                ++data.versions.catalogRevision;
                QTRY_VERIFY(markers(window, english, data) && canRestore());
                QVERIFY(consistent(online) && runtime.reloadWrites.load() == before);
            };
            setWork(true);
            if (QTest::currentTestFailed())
                return;
            QVERIFY(!runtime.reloadPreflights.load() && runtime.loadedRevision.load() == loaded &&
                    sameSession() && runtime.routeFor(routingProbeDomain) == "PROXY");
            QVERIFY(capture(window, english, "default"));
            openRestore(false);
            if (QTest::currentTestFailed())
                return;
            QVERIFY(capture(dialog("restoreDefaultProfile"), english, "confirm"));
            QTest::mouseClick(button(dialog("restoreDefaultProfile"), "cancelAction"),
                              Qt::LeftButton);
            QTRY_VERIFY(markers(window, english, data) && canRestore());
            QVERIFY(commands.restores.empty() && consistent(true) && sameSession() &&
                    !runtime.reloadWrites.load());
            QVERIFY(capture(window, english, "cancelled"));

            // 另一调用方在确认框打开期间切换默认。即使用最新双版本，也不能把旧目标当成默认启用。
            openRestore(true);
            if (QTest::currentTestFailed())
                return;
            QPointer<QAbstractButton> oldConfirm =
                button(dialog("restoreDefaultProfile"), "confirmAction");
            const auto before = session::snapshot(sdk);
            QVERIFY(session::submit(sdk, {instance, RequestId{810},
                                          SetDefaultRoutingProfile{cloud, before.catalogRevision,
                                                                   before.runtimeRevision}})
                        .accepted());
            QTRY_VERIFY(session::result(sdk, instance, 810).status == RequestStatus::succeeded);
            data.defaultProfileId = cloud;
            ++data.versions.catalogRevision;
            QTRY_VERIFY(markers(window, english, data) && canRestore());
            if (oldConfirm)
                oldConfirm->click();
            QCoreApplication::processEvents();
            const auto current = session::snapshot(sdk);
            const auto denied =
                session::submit(sdk, {instance, RequestId{811},
                                      ActivateRoutingProfile{work, current.catalogRevision,
                                                             current.runtimeRevision, true}});
            QVERIFY(!denied.accepted() && denied.error && denied.error->code == "STATE.CONFLICT");
            QVERIFY(commands.restores.empty() && consistent(true) && sameSession() &&
                    !runtime.reloadWrites.load());
            QVERIFY(capture(window, english, "changed"));

            runtime.failRouteProbe = true;
            openRestore(false);
            if (QTest::currentTestFailed())
                return;
            QTest::mouseClick(button(dialog("restoreDefaultProfile"), "confirmAction"),
                              Qt::LeftButton);
            verifyRestore(1, false, true);
            if (QTest::currentTestFailed())
                return;
            QVERIFY(sameSession() && runtime.activeProfileId.load() == 1 &&
                    runtime.routeFor(routingProbeDomain) == "PROXY");
            QCOMPARE(runtime.reloadWrites.load(), 2u);
            QCOMPARE(runtime.loadedRevision.load(), loaded);
            QVERIFY(capture(window, english, "failed"));
            runtime.pauseReloadReadback = true;
            openRestore(true);
            if (QTest::currentTestFailed())
                return;
            QTest::mouseClick(button(dialog("restoreDefaultProfile"), "confirmAction"),
                              Qt::LeftButton);
            QTRY_VERIFY(runtime.reloadWaiting.load() && markers(window, english, data) &&
                        feedback(window) == (english ? "Activating profile" : "正在启用配置"));
            const auto waiting = session::snapshot(sdk);
            QVERIFY(sameSession() && runtime.activeProfileId.load() == cloud &&
                    runtime.routeFor(routingProbeDomain) == "DIRECT" &&
                    reader.readCatalog() == data && waiting.activeRoutingProfileId == 1 &&
                    waiting.defaultRoutingProfileId == cloud &&
                    waiting.runtimeRevision.value == data.versions.runtimeRevision);
            QVERIFY(capture(window, english, "waiting"));
            runtime.resumeReload();
            verifyRestore(2, true, true);
            if (QTest::currentTestFailed())
                return;
            QVERIFY(sameSession() && runtime.routeFor(routingProbeDomain) == "DIRECT" &&
                    runtime.activeProfileId.load() == cloud &&
                    data.defaultProfileId == data.activeProfileId);
            QCOMPARE(runtime.reloadWrites.load(), 3u);
            QCOMPARE(runtime.loadedRevision.load(), data.versions.catalogRevision);
            QCOMPARE(runtime.reloadPreflights.load(), 2u);
            QVERIFY(capture(window, english, "restored"));
            QVERIFY(click(home));
            QTRY_VERIFY(button(window, power) && button(window, power)->isChecked());
            QVERIFY(click(power));
            // SDK 已归还时，窗口可能仍在处理断开回执。等待开关熄灯并恢复可用后再切页。
            QTRY_VERIFY(runtime.idle() && consistent(false) && !old.request() &&
                        button(window, power) && !button(window, power)->isChecked());
            QVERIFY(click(config));
            QTRY_VERIFY(markers(window, english, data));
            setWork(false);
            if (QTest::currentTestFailed())
                return;
            QVERIFY(runtime.idle() && commands.defaults.size() == 2 &&
                    commands.restores.size() == 2 && data.activeProfileId == cloud &&
                    data.defaultProfileId == work);
            qInfo() << "D12.5" << "imports" << data.profiles.size() << "remote_reads"
                    << remote->reads.load() << "default_commands" << commands.defaults.size()
                    << "restores" << commands.restores.size() << "reloads"
                    << runtime.reloadWrites.load() << "catalog_revision"
                    << data.versions.catalogRevision << "runtime_revision"
                    << data.versions.runtimeRevision;
            QVERIFY(!window->close());
            QTRY_VERIFY(released && runtime.idle());
        }
        QVERIFY(remote->reads.load() == 1 && data.defaultProfileId == data.activeProfileId &&
                data.versions.runtimeRevision == 4 && reader.readCatalog() == data);
    }
};

QTEST_MAIN(DesktopDefaultProfileTests)
#include "desktop-default-profile.e2e-tests.moc"
