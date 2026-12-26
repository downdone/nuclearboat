// D11.1 · E2E-03、E2E-11。subscriptionRefresh 通过组头驱动真实桌面、SDK、临时 SQLite 与 DPAPI。
// 只用受控来源和内存服务。用第二个订阅与本地组核对刷新范围，不能用列表位置代替身份。
#include "../support/controlled-session-runtime.hpp"
#include "../support/desktop-node-editor.hpp"
#include "../support/desktop-screenshot.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "node-authentication.hpp"
#include "sqlite-catalog-store.hpp"

#include <QApplication>
#include <QDateTime>
#include <QFile>
#include <QLabel>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <atomic>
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
class Feed final : public RemoteSourceReader {
public:
    std::atomic_uint calls{};
    std::atomic_bool waiting{}, unexpected{};
    QSemaphore resume;

    RemoteReadResult readRemote(const RemoteSource& source, std::stop_token stop) override {
        const auto attempt = ++calls;
        if (source.url != "https://feed.invalid/list?key=private-test" ||
            source.userAgent != "DesktopTest" || attempt > 5) {
            unexpected = true;
            return RemoteReadFailure::InvalidInput;
        }
        // 只有第一次读取等待测试驱动确认组头。运行线程仍能处理其它查询。
        if (attempt == 1) {
            waiting = true;
            const bool ready = resume.tryAcquire(1, 10000);
            waiting = false;
            if (!ready || stop.stop_requested())
                return RemoteReadFailure::Cancelled;
            return std::string{
                "proxies:\n  - {name: Edge Two, type: socks5, server: two.invalid, port: 1080}\n"};
        }
        if (attempt == 2)
            return std::string{"proxies: []\n"};
        const std::string one = "  - {name: Edge North, type: http, server: one.invalid, port: "
                                "8080, username: demo, password: fixture-new}\n";
        if (attempt == 3)
            return "proxies:\n" + one +
                   "  - {name: Edge Alias, type: http, server: one.invalid, port: 8080, username: "
                   "demo, password: fixture-new}\n";
        if (attempt == 4) {
            // 远端顺序颠倒、名称和口令改变，账户、协议与端点仍匹配。过滤前后各留一条干扰项。
            return "proxies:\n"
                   "  - {name: Excluded, type: http, server: other.invalid, port: 8888}\n"
                   "  - {name: Edge South, type: socks5, server: two.invalid, port: 1080}\n" +
                   one + "  - {name: Edge Extra, type: http, server: extra.invalid, port: 8080}\n";
        }
        return std::string{
            "proxies:\n"
            "  - {name: Edge East, type: http, server: one.invalid, port: 8080, username: demo, "
            "password: fixture-final}\n"
            "  - {name: Edge West, type: socks5, server: two.invalid, port: 1080}\n"};
    }
};

struct ObservedCommands final : contract::DesktopCommands {
    explicit ObservedCommands(contract::DesktopCommands& sink) : delegate(sink) {}
    contract::DesktopCommands& delegate;
    std::vector<contract::RequestId> requests;
    void submitCommand(contract::DesktopCommand command,
                       std::function<void(contract::CommandReceipt)> receive) override {
        if (std::holds_alternative<contract::RefreshNodeSubscription>(command.payload))
            requests.push_back(command.requestId);
        delegate.submitCommand(std::move(command), std::move(receive));
    }
};

QAbstractButton* powerButton(QWidget* window, bool english) {
    for (auto* controls : window->findChildren<QWidget*>("connectionControls"))
        for (auto* button : controls->findChildren<QAbstractButton*>())
            if (button->isVisible() && button->accessibleName() == (english ? "Connect" : "连接"))
                return button;
    return nullptr;
}

QString timeText(const LocalSubscription& group) {
    return QDateTime::fromSecsSinceEpoch(qint64(group.updatedAtUtc))
        .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
}

QModelIndex cell(QWidget* window, int row, int column = 0) {
    auto* tree = window->findChild<QTreeView*>("nodeList");
    if (!tree || !tree->isVisible())
        return {};
    return tree->model()->index(row, column);
}

bool showsCatalog(QWidget* window, const LocalCatalog& catalog, const QString& suffix = {}) {
    const auto local = cell(window, 0);
    const auto pacific = cell(window, 1);
    const auto other = cell(window, 2);
    if (!local.isValid() || !pacific.isValid() || !other.isValid() ||
        local.model()->rowCount() != 3 || local.model()->rowCount(local) != 1 ||
        pacific.model()->rowCount(pacific) != 2 || other.model()->rowCount(other) != 1 ||
        cell(window, 0, 1).flags().testFlag(Qt::ItemIsEnabled) ||
        pacific.data().toString() != "Pacific" || other.data().toString() != "Studio" ||
        pacific.data(Qt::UserRole).toULongLong() != 2 ||
        other.data(Qt::UserRole).toULongLong() != 3 ||
        pacific.data(Qt::UserRole + 1).toString() != timeText(catalog.subscriptions[0]) + suffix ||
        other.data(Qt::UserRole + 1).toString() != timeText(catalog.subscriptions[1]))
        return false;
    for (auto* label : window->findChildren<QLabel*>("catalogFeedback"))
        if (label->isVisible() && !label->text().isEmpty())
            return false;
    for (const auto& item : catalog.nodes) {
        const auto parent = !item.subscriptionId       ? local
                            : item.subscriptionId == 2 ? pacific
                                                       : other;
        const auto index = parent.model()->index(item.id == 3 ? 1 : 0, 0, parent);
        if (index.data(Qt::UserRole).toULongLong() != item.id ||
            index.data().toString() != QString::fromStdString(item.name) ||
            index.data(Qt::UserRole + 2).toBool() != item.favorite ||
            index.data(Qt::CheckStateRole).toInt() !=
                (catalog.selected == item.id ? Qt::Checked : Qt::Unchecked))
            return false;
    }
    return true;
}

bool capture(QWidget* window, bool english, const QString& phase) {
    QCoreApplication::processEvents();
    const QString folder = QApplication::platformName() == "windows"
                               ? "native-subscription-refresh/"
                               : "offscreen-subscription-refresh/";
    return tests::recordScreenshot(folder + (english ? "en-" : "zh-") + phase + ".png",
                                   window->grab().toImage().convertToFormat(QImage::Format_ARGB32));
}
} // namespace

class DesktopSubscriptionRefreshTests final : public QObject {
    Q_OBJECT
private slots:
    void subscriptionRefresh_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void subscriptionRefresh() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto file = directory.filePath("refresh.sqlite");
        const auto path = std::filesystem::path(file.toStdWString());
        sdk::adapters::SqliteCatalogStore reader(path);
        QVERIFY(reader.readCatalog() == LocalCatalog{});
        const auto source = reader.protectSubscriptionSource(
            2, "https://feed.invalid/list?key=private-test", "DesktopTest", "Edge", 2);
        const auto other =
            reader.protectSubscriptionSource(3, "https://other.invalid/list", "", "", 500);
        QVERIFY(source && other);
        LocalCatalog catalog{
            {2, 2},
            {{2, "one.invalid", 8080, "Edge One", true}, {3, "two.invalid", 1080, "Edge Two"}},
            2};
        catalog.nodes[0].subscriptionId = catalog.nodes[1].subscriptionId = 2;
        catalog.nodes[1].passwordProtocol = LocalPasswordProtocol::Socks5;
        const auto auth =
            reader.protectAuthentication(catalog.nodes.front(), "demo", "fixture-old");
        QVERIFY(auth);
        catalog.nodes.front().authentication = *auth;
        catalog.subscriptions.push_back({2, "Pacific", 1700000000, *source});
        QCOMPARE(reader.saveCatalog({"first", {1, 1}, catalog.versions}, catalog),
                 CommitState::Committed);
        catalog.versions.catalogRevision = 3;
        catalog.nodes.push_back({4, "studio.invalid", 8443, "Studio 01"});
        catalog.nodes.back().subscriptionId = 3;
        catalog.subscriptions.push_back({3, "Studio", 1700100000, *other});
        QCOMPARE(reader.saveCatalog({"other", {2, 2}, catalog.versions}, catalog),
                 CommitState::Committed);
        catalog.versions.catalogRevision = 4;
        catalog.nodes.push_back({5, "127.0.0.1", 18182, "Local 01"});
        QCOMPARE(reader.saveCatalog({"local", {3, 2}, catalog.versions}, catalog),
                 CommitState::Committed);

        contract::SdkInstanceId previous;
        for (bool restart : {false, true}) {
            foundation::DiagnosticBuffer diagnostics(8);
            tests::ControlledSessionRuntime runtime;
            runtime.initialMembers = {2, 3, 4, 5};
            VerifiedSession verified{runtime};
            auto feed = std::make_shared<Feed>();
            DesktopRequests sdk(
                [&] { return verified.stop(); },
                std::make_unique<OfflineCatalog>(
                    std::make_unique<sdk::adapters::SqliteCatalogStore>(path), nullptr, nullptr,
                    feed, &runtime, &runtime),
                [&](const SessionStartRequest& request) { return verified.start(request); }, {}, {},
                endpointPreferences(english, ProbeMethod::Tcp), SessionExecution::worker);
            ObservedCommands commands(sdk);
            bool released{};
            DesktopBinding binding(
                {commands, sdk, sdk}, diagnostics,
                [&](DesktopLifecycle::Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
                [&] { released = true; });
            const auto unblock = qScopeGuard([&] {
                feed->resume.release();
                runtime.resumeReload();
            });
            binding.show();
            auto* window = binding.window();
            window->resize(996, 662);
            const auto ready = [&](bool on) {
                auto* power = powerButton(window, english);
                return power && power->isEnabled() && power->isChecked() == on;
            };
            QTRY_VERIFY(binding.synchronized() && ready(false) && showsCatalog(window, catalog));
            const auto initial = session::snapshot(sdk);
            const auto instance = initial.sdkInstanceId;
            const contract::NodeId selected{2};
            const contract::SubscriptionId group{2};
            QVERIFY(initial.subscriptionRefreshAvailable && initial.selectedNodeId == selected);
            auto* all = window->findChild<QToolButton*>("refreshAll");
            QVERIFY(all && all->isVisible() && all->isEnabled());
            QCOMPARE(all->accessibleName(), english ? "Refresh all" : "全部更新");
            if (restart) {
                QVERIFY(instance != previous && !initial.connectionEnabled &&
                        !initial.activeNodeId && initial.pendingRequestIds.empty() &&
                        runtime.idle());
                QCOMPARE(feed->calls.load(), 0u);
                QVERIFY(reader.readCatalog() == catalog);
                QVERIFY(capture(window, english, "reopened"));
                QVERIFY(!window->close());
                QTRY_VERIFY(released);
                continue;
            }
            previous = instance;
            QTest::mouseClick(powerButton(window, english), Qt::LeftButton);
            QTRY_VERIFY(ready(true) && cell(window, 1, 1).flags().testFlag(Qt::ItemIsEnabled));
            const auto online = session::snapshot(sdk);
            QVERIFY(online.runtimeGeneration && online.activeNodeId == selected &&
                    online.subscriptionRefreshAvailable);
            const auto old = runtime.openRequest();
            const auto stillA = [&] {
                return runtime.generation.load() == online.runtimeGeneration->value &&
                       old.request() == selected.value && runtime.request() == selected.value &&
                       runtime.acquisitions.load() == 1 && runtime.restores.load() == 0;
            };
            QVERIFY(stillA() && capture(window, english, "connected"));
            const QString failed = english ? " · Update failed" : " · 更新失败";
            const QString updating = english ? " · Updating" : " · 更新中";
            const auto trigger = [&](bool retry, bool keyboard) {
                auto* tree = window->findChild<QTreeView*>("nodeList");
                QVERIFY(tree && tree->isVisible());
                const auto button = cell(window, 1, 1);
                const QString label =
                    retry ? (english ? "Pacific, retry refresh" : "Pacific，重试更新")
                          : (english ? "Pacific, refresh subscription" : "Pacific，更新订阅");
                QCOMPARE(button.data(Qt::AccessibleTextRole).toString(), label);
                QVERIFY(button.flags().testFlag(Qt::ItemIsEnabled));
                if (keyboard) {
                    tree->setCurrentIndex(button);
                    tree->setFocus();
                    QTest::keyClick(tree, Qt::Key_Return);
                } else {
                    const auto box = tree->visualRect(button);
                    QVERIFY(box.isValid() && tree->indexAt(box.center()) == button);
                    QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                                      box.center());
                }
            };
            const auto checkResult = [&](unsigned attempt, bool success) {
                QCOMPARE(commands.requests.size(), attempt);
                QCOMPARE(feed->calls.load(), attempt);
                QVERIFY(!feed->unexpected.load());
                const auto state = session::snapshot(sdk);
                const auto result = session::result(sdk, instance, commands.requests.back().value);
                QVERIFY(result.validTerminal() &&
                        result.operationKind == contract::OperationKind::refreshNodeSubscription &&
                        result.targetSubscriptionId == group && result.refreshResults.size() == 1 &&
                        result.eventSequence == state.eventSequence &&
                        state.pendingRequestIds.empty());
                const auto& fact = result.refreshResults.front();
                QVERIFY(fact.subscriptionId == group && fact.valid() &&
                        state.nodeGroups.size() == 3 && !state.nodeGroups.front().lastRefresh &&
                        !state.nodeGroups.back().lastRefresh &&
                        state.nodeGroups[1].lastRefresh == fact);
                QCOMPARE(result.status, success ? contract::RequestStatus::succeeded
                                                : contract::RequestStatus::failed);
                QCOMPARE(fact.refreshStatus, success ? contract::RefreshStatus::succeeded
                                                     : contract::RefreshStatus::failed);
                QCOMPARE(fact.recoveryAction, success ? contract::RecoveryAction::none
                                                      : contract::RecoveryAction::retry);
                QVERIFY(state.selectedNodeId == selected &&
                        state.runtimeRevision.value == catalog.versions.runtimeRevision &&
                        state.catalogRevision.value == catalog.versions.catalogRevision &&
                        state.nodeGroups[1].updatedAtUtc == catalog.subscriptions[0].updatedAtUtc &&
                        state.nodeGroups[2].updatedAtUtc == catalog.subscriptions[1].updatedAtUtc);
                if (attempt <= 4)
                    QVERIFY(state.activeNodeId == selected &&
                            state.runtimeGeneration == online.runtimeGeneration && stillA());
                else
                    QVERIFY(!state.activeNodeId && !state.connectionEnabled &&
                            !state.runtimeGeneration && runtime.idle());
            };
            const QStringList rejected{"missing", "empty", "ambiguous"};
            for (unsigned attempt = 1; attempt <= 3; ++attempt) {
                trigger(attempt > 1, false);
                if (QTest::currentTestFailed())
                    return;
                if (attempt == 1) {
                    QTRY_VERIFY(feed->waiting.load() && showsCatalog(window, catalog, updating));
                    QVERIFY(!cell(window, 1, 1).flags().testFlag(Qt::ItemIsEnabled));
                    QVERIFY(reader.readCatalog() == catalog && stillA());
                    QVERIFY(capture(window, english, "updating"));
                    feed->resume.release();
                }
                QTRY_VERIFY(feed->calls.load() == attempt && ready(true) &&
                            showsCatalog(window, catalog, failed));
                checkResult(attempt, false);
                if (QTest::currentTestFailed())
                    return;
                const auto result = session::result(sdk, instance, commands.requests.back().value);
                QVERIFY(result.error &&
                        result.error->code == (attempt == 2 ? "INPUT.INVALID" : "STATE.CONFLICT"));
                QCOMPARE(runtime.reloadWrites.load(), 0u);
                QVERIFY(reader.readCatalog() == catalog);
                QVERIFY(capture(window, english, rejected[attempt - 1]));
            }

            for (bool connected : {true, false}) {
                if (connected) {
                    runtime.pauseReloadReadback = true;
                } else {
                    QTest::mouseClick(powerButton(window, english), Qt::LeftButton);
                    QTRY_VERIFY(ready(false) && runtime.idle() && !old.request());
                    // 储存时间以秒为单位，跨过上一秒再比较两次成功的显示时间。
                    QTRY_VERIFY_WITH_TIMEOUT(std::uint64_t(QDateTime::currentSecsSinceEpoch()) >
                                                 catalog.subscriptions.front().updatedAtUtc,
                                             2500);
                }
                trigger(connected, connected);
                if (QTest::currentTestFailed())
                    return;
                if (connected) {
                    QTRY_VERIFY(runtime.reloadWaiting.load() &&
                                showsCatalog(window, catalog, updating));
                    QVERIFY(stillA() && reader.readCatalog() == catalog);
                    runtime.resumeReload();
                }
                const auto revision = catalog.versions.catalogRevision;
                QTRY_VERIFY(ready(connected) &&
                            session::snapshot(sdk).catalogRevision.value == revision + 1);
                const auto saved = reader.readCatalog();
                QVERIFY(saved && saved->nodes.size() == catalog.nodes.size() &&
                        saved->subscriptions.size() == 2 &&
                        saved->subscriptions.front().updatedAtUtc >
                            catalog.subscriptions.front().updatedAtUtc);
                bool credentials{};
                QVERIFY(sdk::adapters::readNodeAuthentication(
                    saved->nodes.front(), [&](auto user, auto password) {
                        credentials = user == "demo" &&
                                      password == (connected ? "fixture-new" : "fixture-final");
                    }));
                QVERIFY(credentials);
                ++catalog.versions.catalogRevision;
                catalog.subscriptions.front().updatedAtUtc =
                    saved->subscriptions.front().updatedAtUtc;
                catalog.nodes[0].name = connected ? "Edge North" : "Edge East";
                catalog.nodes[0].authentication = saved->nodes.front().authentication;
                catalog.nodes[1].name = connected ? "Edge South" : "Edge West";
                QVERIFY(saved == catalog);
                QTRY_VERIFY(showsCatalog(window, catalog));
                checkResult(connected ? 4 : 5, true);
                QCOMPARE(runtime.reloadWrites.load(), 1u);
                QCOMPARE(runtime.acquisitions.load(), 1u);
                QVERIFY(capture(window, english, connected ? "refreshed" : "offline"));
            }
            qInfo() << "D11.1" << "requests" << commands.requests.size() << "reads"
                    << feed->calls.load() << "reloads" << runtime.reloadWrites.load()
                    << "acquisitions" << runtime.acquisitions.load() << "stops"
                    << runtime.stops.load() << "catalog_revision"
                    << catalog.versions.catalogRevision;
            QVERIFY(!window->close());
            QTRY_VERIFY(released && runtime.idle());
        }
        QFile database(file);
        QVERIFY(database.open(QIODevice::ReadOnly));
        const auto bytes = database.readAll();
        QVERIFY(!bytes.isEmpty() && !bytes.contains("feed.invalid") &&
                !bytes.contains("private-test") && !bytes.contains("DesktopTest") &&
                !bytes.contains("fixture-"));
    }
};

QTEST_MAIN(DesktopSubscriptionRefreshTests)
#include "desktop-subscription-refresh.e2e-tests.moc"
